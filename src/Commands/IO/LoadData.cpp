/**
 * @file LoadData.cpp
 * @brief Implementation of the LoadData command
 */

#include "LoadData.hpp"

#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/Lineage/LineageRecorder.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>

#include <rfl/json.hpp>

namespace commands {

namespace {

/// Map a human-readable data type string to DM_DataType
std::optional<DM_DataType> parseDataType(std::string const & data_type) {
    if (data_type == "PointData") return DM_DataType::Points;
    if (data_type == "LineData") return DM_DataType::Line;
    if (data_type == "MaskData") return DM_DataType::Mask;
    if (data_type == "AnalogTimeSeries") return DM_DataType::Analog;
    if (data_type == "DigitalEventSeries") return DM_DataType::DigitalEvent;
    if (data_type == "DigitalIntervalSeries") return DM_DataType::DigitalInterval;
    if (data_type == "TensorData") return DM_DataType::Tensor;
    if (data_type == "TimeFrame") return DM_DataType::Time;
    return std::nullopt;
}

/// Convert a LoadedDataVariant to a DataTypeVariant.
/// Returns std::nullopt if the loaded type cannot be stored in DataManager.
std::optional<DataTypeVariant> toDataTypeVariant(LoadedDataVariant && loaded) {
    return std::visit(
            []<typename T>(std::shared_ptr<T> && ptr) -> std::optional<DataTypeVariant> {
                if constexpr (std::is_same_v<T, ImageData> || std::is_same_v<T, TimeFrame>) {
                    return std::nullopt;
                } else {
                    return DataTypeVariant{std::move(ptr)};
                }
            },
            std::move(loaded));
}

std::string loadedVariantTypeName(LoadedDataVariant const & loaded, std::string const & fallback) {
    if (std::holds_alternative<std::shared_ptr<TensorData>>(loaded)) {
        return "TensorData";
    }
    return fallback;
}

}// namespace

LoadData::LoadData(LoadDataParams p)
    : _params(std::move(p)) {}

std::string LoadData::commandName() const { return "LoadData"; }

std::string LoadData::toJson() const { return rfl::json::write(_params); }

bool LoadData::isUndoable() const { return true; }

CommandResult LoadData::execute(CommandContext const & ctx) {
    auto const io_type = parseDataType(_params.data_type);
    if (!io_type) {
        return CommandResult::error(
                "Unknown data_type '" + _params.data_type + "'");
    }

    // Build nlohmann::json config from format_options
    nlohmann::json config = nlohmann::json::object();
    if (_params.format_options) {
        auto const json_str = rfl::json::write(*_params.format_options);
        config = nlohmann::json::parse(json_str, nullptr, false);
        if (config.is_discarded()) {
            return CommandResult::error("Failed to parse format_options as JSON");
        }
    }
    if (!config.is_object()) {
        config = nlohmann::json::object();
    }
    if (!config.contains("format")) {
        config["format"] = _params.format;
    }

    auto & registry = LoaderRegistry::getInstance();

    // Reset state in case command is re-executed
    _loaded_keys.clear();
    _loaded_time_key.reset();
    _previous_time_frame.reset();
    _data_was_loaded = false;

    // Special handling for TimeFrame registration via DataManager::setTime()
    if (*io_type == DM_DataType::Time) {
        auto result = registry.tryLoad(_params.format, DM_DataType::Time, _params.filepath, config);
        if (!result.success) {
            return CommandResult::error(result.error_message);
        }
        if (!std::holds_alternative<std::shared_ptr<TimeFrame>>(result.data)) {
            return CommandResult::error("Loader did not return a TimeFrame object");
        }

        auto tf = std::get<std::shared_ptr<TimeFrame>>(std::move(result.data));
        if (!tf) {
            return CommandResult::error("Loaded TimeFrame is null");
        }

        TimeKey const key(_params.data_key);
        _previous_time_frame = ctx.data_manager->getTime(key);

        bool const allow_overwrite = _params.overwrite.value_or(true);
        if (!ctx.data_manager->setTime(key, std::move(tf), allow_overwrite)) {
            _previous_time_frame.reset();
            return CommandResult::error(
                    "TimeFrame key '" + _params.data_key + "' already exists and overwrite is false");
        }

        _loaded_time_key = _params.data_key;
        _data_was_loaded = true;
        return CommandResult::ok({_params.data_key});
    }

    TimeKey const target_time_key(_params.time_key.value_or("time"));
    auto const resolved_path =
            std::filesystem::absolute(_params.filepath).lexically_normal().string();
    auto const serialized_config = toJson();

    auto recordOrigin = [&](std::string const & key, std::string const & type_name) {
        if (auto * lineage = ctx.data_manager->getLineageRegistry()) {
            Neuralyzer::Entity::Lineage::FileOrigin origin{
                    .m_path = resolved_path,
                    .m_format = _params.format,
                    .m_data_type = type_name,
                    .m_source_config_json = serialized_config};
            Neuralyzer::Entity::Lineage::LineageRecorder::recordFileSource(
                    *lineage, key, std::move(origin));
        }
    };

    // Use batch loading when supported by the registered format loader
    if (registry.isBatchLoadingSupported(_params.format, *io_type)) {
        auto batch = registry.tryLoadBatch(_params.format, *io_type, _params.filepath, config);
        if (!batch.success) {
            return CommandResult::error(batch.error_message);
        }
        if (batch.results.empty()) {
            return CommandResult::error("Batch loader returned no data objects");
        }

        bool const single_result =
                batch.results.size() == 1 && batch.results[0].name != "__tensor__";

        for (std::size_t i = 0; i < batch.results.size(); ++i) {
            auto & item = batch.results[i];
            auto const item_type_name = loadedVariantTypeName(item.data, _params.data_type);
            auto dm_variant = toDataTypeVariant(std::move(item.data));
            if (!dm_variant) {
                continue;
            }

            std::string key;
            if (single_result) {
                key = _params.data_key;
            } else if (item.name == "__tensor__") {
                key = _params.data_key + "_tensor";
            } else if (!item.name.empty()) {
                key = _params.data_key + "_" + item.name;
            } else {
                key = _params.data_key + "_" + std::to_string(i);
            }

            ctx.data_manager->setData(key, std::move(*dm_variant), target_time_key);
            recordOrigin(key, item_type_name);
            _loaded_keys.push_back(std::move(key));
        }

        if (_loaded_keys.empty()) {
            return CommandResult::error("Loaded batch objects could not be stored in DataManager");
        }

        _data_was_loaded = true;
        return CommandResult::ok(_loaded_keys);
    }

    // Single-object load path
    auto result = registry.tryLoad(_params.format, *io_type, _params.filepath, config);
    if (!result.success) {
        return CommandResult::error(result.error_message);
    }

    auto dm_variant = toDataTypeVariant(std::move(result.data));
    if (!dm_variant) {
        return CommandResult::error(
                "Loaded data type cannot be stored in DataManager");
    }

    ctx.data_manager->setData(_params.data_key, std::move(*dm_variant), target_time_key);
    recordOrigin(_params.data_key, _params.data_type);

    _loaded_keys.push_back(_params.data_key);
    _data_was_loaded = true;

    return CommandResult::ok(_loaded_keys);
}

CommandResult LoadData::undo(CommandContext const & ctx) {
    if (!_data_was_loaded) {
        return CommandResult::error("LoadData was not executed successfully");
    }

    if (_loaded_time_key.has_value()) {
        TimeKey const key(*_loaded_time_key);
        if (_previous_time_frame) {
            ctx.data_manager->setTime(key, std::move(_previous_time_frame), true);
        } else {
            ctx.data_manager->removeTime(key);
        }
        auto undone_key = std::move(*_loaded_time_key);
        _loaded_time_key.reset();
        _previous_time_frame.reset();
        _data_was_loaded = false;
        return CommandResult::ok({std::move(undone_key)});
    }

    for (auto const & key: _loaded_keys) {
        ctx.data_manager->deleteData(key);
    }

    auto undone_keys = std::move(_loaded_keys);
    _loaded_keys.clear();
    _data_was_loaded = false;

    return CommandResult::ok(std::move(undone_keys));
}

}// namespace commands
