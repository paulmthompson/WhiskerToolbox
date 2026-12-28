/**
 * @file LoadData.cpp
 * @brief Implementation of the LoadData command
 */

#include "LoadData.hpp"

#include "Core/CommandContext.hpp"
#include "Core/VariableSubstitution.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>
#include <ranges>
#include <utility>

#include <rfl/json.hpp>

namespace commands {

namespace {

/// Convert a LoadedDataVariant to a DataTypeVariant.
/// Returns std::nullopt if the loaded type cannot be stored in DataManager.
std::optional<DataTypeVariant> toDataTypeVariant(LoadedDataVariant && loaded) {
    return std::visit(
            []<typename T>(std::shared_ptr<T> && ptr) -> std::optional<DataTypeVariant> {
                if constexpr (std::is_same_v<T, TimeFrame>) {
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
    if (!ctx.data_manager) {
        return CommandResult::error("LoadData requires CommandContext::data_manager");
    }
    if (_params.data_key.empty()) {
        return CommandResult::error("LoadData requires a non-empty data_key");
    }
    if (_params.format.empty()) {
        return CommandResult::error("LoadData requires a non-empty format");
    }
    if (_params.filepath.empty()) {
        return CommandResult::error("LoadData requires a non-empty filepath");
    }

    auto const io_type = parseDataTypeName(_params.data_type);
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
    normalizeJsonNumbers(config);
    if (!config.contains("format")) {
        config["format"] = _params.format;
    }

    auto & registry = LoaderRegistry::getInstance();

    // Reset state in case command is re-executed
    _loaded_containers.clear();
    _loaded_time_key.reset();
    _loaded_clock_id = EntityId{0};
    _previous_time_frame.reset();
    _previous_time_origin = ContainerOrigin::ManualInMemory;
    _previous_time_file_origin.reset();
    _data_was_loaded = false;

    auto const resolved_path =
            std::filesystem::absolute(_params.filepath).lexically_normal().string();
    auto const serialized_config = toJson();

    // Special handling for TimeFrame registration via DataManager::setTime()
    if (*io_type == DM_DataType::Time) {
        TimeKey const key(_params.data_key);
        bool const allow_overwrite = _params.overwrite.value_or(true);
        if (ctx.data_manager->hasTime(key) && !allow_overwrite) {
            return CommandResult::error(
                    "TimeFrame key '" + _params.data_key + "' already exists and overwrite is false");
        }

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

        EntityId const prev_clock_id = ctx.data_manager->resolveTimeKey(key);
        _previous_time_frame = ctx.data_manager->getTime(key);
        if (prev_clock_id.isValid() && ctx.data_manager->getEntityRegistry() != nullptr) {
            auto const * entity_reg = ctx.data_manager->getEntityRegistry();
            _previous_time_origin =
                    entity_reg->containerOrigin(prev_clock_id)
                            .value_or(ContainerOrigin::ManualInMemory);
            _previous_time_file_origin = entity_reg->fileOrigin(prev_clock_id);
        }

        if (!ctx.data_manager->setTime(
                    key, std::move(tf), allow_overwrite, ContainerOrigin::LoadedFromFile)) {
            _previous_time_frame.reset();
            _previous_time_file_origin.reset();
            return CommandResult::error(
                    "TimeFrame key '" + _params.data_key + "' already exists and overwrite is false");
        }

        _loaded_time_key = _params.data_key;
        _loaded_clock_id = ctx.data_manager->resolveTimeKey(key);
        if (_loaded_clock_id.isValid() && ctx.data_manager->getEntityRegistry() != nullptr) {
            ctx.data_manager->getEntityRegistry()->setFileOrigin(
                    _loaded_clock_id,
                    Neuralyzer::Entity::Lineage::FileOriginRecord{
                            .filepath = resolved_path,
                            .format = _params.format,
                            .data_type = "TimeFrame",
                            .load_params_json = serialized_config});
        }
        _data_was_loaded = true;
        return CommandResult::ok({_params.data_key});
    }

    if (_params.time_key.has_value() && _params.time_key->empty()) {
        return CommandResult::error("LoadData time_key must not be empty when specified");
    }
    TimeKey const target_time_key(_params.time_key.value_or("time"));
    if (!ctx.data_manager->hasTime(target_time_key)) {
        return CommandResult::error(
                "Target TimeFrame '" + target_time_key.str() + "' not found in DataManager");
    }

    auto recordOrigin = [&](EntityId container_id, std::string const & type_name) {
        if (auto * entity_reg = ctx.data_manager->getEntityRegistry();
            entity_reg != nullptr && container_id.isValid()) {
            entity_reg->setFileOrigin(
                    container_id,
                    Neuralyzer::Entity::Lineage::FileOriginRecord{
                            .filepath = resolved_path,
                            .format = _params.format,
                            .data_type = type_name,
                            .load_params_json = serialized_config});
        }
    };

    auto storeLoadedContainer = [&](std::string const & key,
                                    DataTypeVariant && dm_variant,
                                    std::string const & type_name) -> bool {
        LoadedContainerUndoRecord rec;
        rec.key = key;
        EntityId const prev_cid = ctx.data_manager->resolveDataKey(key);
        if (prev_cid.isValid()) {
            rec.previous_variant = ctx.data_manager->getDataVariant(prev_cid);
            rec.previous_clock_id = ctx.data_manager->getClockId(prev_cid);
            rec.previous_time_key = ctx.data_manager->getTimeKey(prev_cid);
            if (auto const * reg = ctx.data_manager->getEntityRegistry()) {
                rec.previous_origin =
                        reg->containerOrigin(prev_cid).value_or(ContainerOrigin::ManualInMemory);
                rec.previous_file_origin = reg->fileOrigin(prev_cid);
                rec.previous_generator_recipe = reg->generatorRecipe(prev_cid);
            }
        }
        ContainerWriteResult const write_res = ctx.data_manager->writeData(
                key,
                std::move(dm_variant),
                target_time_key,
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::WholesaleReplacement,
                        .origin = ContainerOrigin::LoadedFromFile});
        if (!write_res.ok()) {
            return false;
        }
        rec.loaded_container_id = write_res.container_id;
        recordOrigin(write_res.container_id, type_name);
        _loaded_containers.push_back(std::move(rec));
        return true;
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
                !batch.always_suffix_keys &&
                batch.results.size() == 1 &&
                batch.results[0].name != "__tensor__";

        std::vector<std::string> affected_keys;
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
                key = (_params.tensor_key.has_value() && !_params.tensor_key->empty())
                              ? *_params.tensor_key
                              : (_params.data_key + "_tensor");
            } else if (!item.name.empty()) {
                key = _params.data_key + "_" + item.name;
            } else {
                key = _params.data_key + "_" + std::to_string(i);
            }

            if (storeLoadedContainer(key, std::move(*dm_variant), item_type_name)) {
                affected_keys.push_back(std::move(key));
            }
        }

        if (_loaded_containers.empty()) {
            return CommandResult::error("Loaded batch objects could not be stored in DataManager");
        }

        _data_was_loaded = true;
        return CommandResult::ok(std::move(affected_keys));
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

    if (!storeLoadedContainer(_params.data_key, std::move(*dm_variant), _params.data_type)) {
        return CommandResult::error(
                "Failed to store loaded data for key '" + _params.data_key + "'");
    }

    _data_was_loaded = true;
    return CommandResult::ok({_params.data_key});
}

CommandResult LoadData::undo(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("LoadData::undo requires CommandContext::data_manager");
    }
    if (!_data_was_loaded) {
        return CommandResult::error("LoadData was not executed successfully");
    }

    auto * reg = ctx.data_manager->getEntityRegistry();

    if (_loaded_time_key.has_value()) {
        std::string live_tk = *_loaded_time_key;
        if (_loaded_clock_id.isValid() && ctx.data_manager->hasTime(_loaded_clock_id) &&
            reg != nullptr) {
            std::string const resolved_name = reg->containerName(_loaded_clock_id);
            if (!resolved_name.empty()) {
                live_tk = resolved_name;
            }
        }
        TimeKey const key(live_tk);
        if (_previous_time_frame) {
            ctx.data_manager->setTime(
                    key, std::move(_previous_time_frame), true, _previous_time_origin);
            EntityId const restored_clk = ctx.data_manager->resolveTimeKey(key);
            if (reg != nullptr && restored_clk.isValid() &&
                _previous_time_file_origin.has_value()) {
                reg->setFileOrigin(restored_clk, std::move(*_previous_time_file_origin));
            }
        } else if (_loaded_clock_id.isValid() && ctx.data_manager->hasTime(_loaded_clock_id)) {
            ctx.data_manager->removeTime(_loaded_clock_id);
        } else {
            ctx.data_manager->removeTime(key);
        }
        _loaded_time_key.reset();
        _loaded_clock_id = EntityId{0};
        _previous_time_frame.reset();
        _previous_time_file_origin.reset();
        _data_was_loaded = false;
        return CommandResult::ok({std::move(live_tk)});
    }

    std::vector<std::string> undone_keys;
    undone_keys.reserve(_loaded_containers.size());
    for (auto & rec: std::ranges::reverse_view(_loaded_containers)) {
        std::string live_key = rec.key;
        if (rec.loaded_container_id.isValid() &&
            ctx.data_manager->hasData(rec.loaded_container_id)) {
            if (reg != nullptr) {
                std::string const cur_name = reg->containerName(rec.loaded_container_id);
                if (!cur_name.empty()) {
                    live_key = cur_name;
                }
            }
            ctx.data_manager->deleteData(rec.loaded_container_id);
        } else {
            ctx.data_manager->deleteData(rec.key);
        }

        if (rec.previous_variant.has_value()) {
            TimeKey restore_tk{""};
            if (rec.previous_clock_id.isValid() &&
                ctx.data_manager->hasTime(rec.previous_clock_id) && reg != nullptr) {
                restore_tk = TimeKey(reg->containerName(rec.previous_clock_id));
            }
            if (restore_tk.empty() && !rec.previous_time_key.empty() &&
                ctx.data_manager->hasTime(rec.previous_time_key)) {
                restore_tk = rec.previous_time_key;
            }
            if (!restore_tk.empty()) {
                ContainerWriteResult const restored_res = ctx.data_manager->writeData(
                        live_key,
                        *rec.previous_variant,
                        restore_tk,
                        ContainerWriteOptions{
                                .mode = ContainerWriteMode::NewContainer,
                                .origin = rec.previous_origin});
                if (reg != nullptr && restored_res.ok()) {
                    if (rec.previous_file_origin.has_value()) {
                        reg->setFileOrigin(
                                restored_res.container_id, std::move(*rec.previous_file_origin));
                    } else if (rec.previous_generator_recipe.has_value()) {
                        reg->setGeneratorRecipe(
                                restored_res.container_id,
                                std::move(*rec.previous_generator_recipe));
                    }
                }
            }
        }
        undone_keys.push_back(std::move(live_key));
    }

    _loaded_containers.clear();
    _data_was_loaded = false;

    return CommandResult::ok(std::move(undone_keys));
}

}// namespace commands
