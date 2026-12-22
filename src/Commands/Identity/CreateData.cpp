/**
 * @file CreateData.cpp
 * @brief Implementation of the undoable `CreateData` command.
 */

#include "CreateData.hpp"

#include "Commands/MutationGuard.hpp"
#include "Core/CommandContext.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <rfl/json.hpp>

#include <memory>
#include <utility>

namespace commands {

namespace {

[[nodiscard]] DataTypeVariant makeEmptyContainer(
        CreatableDataType data_type,
        std::optional<ImageSize> const & image_size) {
    switch (data_type) {
        case CreatableDataType::Points: {
            auto ptr = std::make_shared<PointData>();
            if (image_size.has_value()) {
                ptr->setImageSize(*image_size);
            }
            return DataTypeVariant{std::move(ptr)};
        }
        case CreatableDataType::Line: {
            auto ptr = std::make_shared<LineData>();
            if (image_size.has_value()) {
                ptr->setImageSize(*image_size);
            }
            return DataTypeVariant{std::move(ptr)};
        }
        case CreatableDataType::Mask: {
            auto ptr = std::make_shared<MaskData>();
            if (image_size.has_value()) {
                ptr->setImageSize(*image_size);
            }
            return DataTypeVariant{std::move(ptr)};
        }
        case CreatableDataType::Analog:
            return DataTypeVariant{std::make_shared<AnalogTimeSeries>()};
        case CreatableDataType::DigitalEvent:
            return DataTypeVariant{std::make_shared<DigitalEventSeries>()};
        case CreatableDataType::DigitalInterval:
            return DataTypeVariant{std::make_shared<DigitalIntervalSeries>()};
        case CreatableDataType::Tensor:
            return DataTypeVariant{std::make_shared<TensorData>()};
    }
    return DataTypeVariant{std::make_shared<PointData>()};
}

}// namespace

CreateData::CreateData(CreateDataParams p)
    : _params(std::move(p)) {}

std::string CreateData::commandName() const { return "CreateData"; }

std::string CreateData::toJson() const { return rfl::json::write(_params); }

bool CreateData::isUndoable() const { return true; }

CommandResult CreateData::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("CreateData requires CommandContext::data_manager");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("CreateData requires a valid EntityRegistry");
    }
    if (_params.data_key.empty()) {
        return CommandResult::error("CreateData requires a non-empty data_key");
    }
    if (_params.time_key.empty()) {
        return CommandResult::error("CreateData requires a non-empty time_key");
    }
    if (!ctx.data_manager->hasTime(TimeKey(_params.time_key))) {
        return CommandResult::error(
                "CreateData: TimeFrame key '" + _params.time_key + "' not found in DataManager");
    }
    if (_params.image_size.has_value() &&
        (_params.image_size->width <= 0 || _params.image_size->height <= 0)) {
        return CommandResult::error(
                "CreateData: image_size dimensions must be positive (got " +
                std::to_string(_params.image_size->width) + "x" +
                std::to_string(_params.image_size->height) + ")");
    }

    EntityId const existing_cid = ctx.data_manager->resolveDataKey(_params.data_key);
    if (existing_cid.isValid() && !_params.overwrite) {
        return CommandResult::error(
                "CreateData: key '" + _params.data_key +
                "' already exists; set overwrite=true to replace");
    }

    _previous_variant.reset();
    _previous_clock_id = EntityId{0};
    _previous_time_key = TimeKey{""};
    _previous_origin = ContainerOrigin::ManualInMemory;
    _previous_file_origin.reset();
    _previous_generator_recipe.reset();
    _replaced_existing = existing_cid.isValid();
    if (_replaced_existing) {
        _previous_variant = ctx.data_manager->getDataVariant(existing_cid);
        _previous_clock_id = ctx.data_manager->getClockId(existing_cid);
        _previous_time_key = ctx.data_manager->getTimeKey(existing_cid);
        _previous_origin =
                reg->containerOrigin(existing_cid).value_or(ContainerOrigin::ManualInMemory);
        _previous_file_origin = reg->fileOrigin(existing_cid);
        _previous_generator_recipe = reg->generatorRecipe(existing_cid);
    }

    DataTypeVariant payload = makeEmptyContainer(_params.data_type, _params.image_size);

    CommandGuard const guard;
    ContainerWriteResult const write_res = ctx.data_manager->writeData(
            _params.data_key,
            std::move(payload),
            TimeKey(_params.time_key),
            ContainerWriteOptions{
                    .mode = _params.overwrite ? ContainerWriteMode::WholesaleReplacement
                                              : ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::ManualInMemory});
    if (!write_res.ok()) {
        _previous_variant.reset();
        _previous_file_origin.reset();
        _previous_generator_recipe.reset();
        _replaced_existing = false;
        return CommandResult::error(
                "CreateData: failed to create container '" + _params.data_key + "'");
    }

    _created_container_id = write_res.container_id;
    _executed = true;
    return CommandResult::ok({_params.data_key});
}

CommandResult CreateData::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("CreateData::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("CreateData::undo requires CommandContext::data_manager");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("CreateData::undo requires a valid EntityRegistry");
    }

    std::string restore_key = _params.data_key;
    CommandGuard const guard;
    if (_created_container_id.isValid() && ctx.data_manager->hasData(_created_container_id)) {
        std::string const cur_name = reg->containerName(_created_container_id);
        if (!cur_name.empty()) {
            restore_key = cur_name;
        }
        ctx.data_manager->deleteData(_created_container_id);
    } else {
        ctx.data_manager->deleteData(restore_key);
    }

    if (_replaced_existing && _previous_variant.has_value()) {
        TimeKey restore_tk{""};
        if (_previous_clock_id.isValid() && ctx.data_manager->hasTime(_previous_clock_id)) {
            restore_tk = TimeKey(reg->containerName(_previous_clock_id));
        }
        if (restore_tk.empty() && !_previous_time_key.empty() &&
            ctx.data_manager->hasTime(_previous_time_key)) {
            restore_tk = _previous_time_key;
        }
        if (!restore_tk.empty()) {
            ContainerWriteResult const res = ctx.data_manager->writeData(
                    restore_key,
                    *_previous_variant,
                    restore_tk,
                    ContainerWriteOptions{
                            .mode = ContainerWriteMode::NewContainer,
                            .origin = _previous_origin});
            if (res.ok()) {
                if (_previous_file_origin.has_value()) {
                    reg->setFileOrigin(res.container_id, std::move(*_previous_file_origin));
                } else if (_previous_generator_recipe.has_value()) {
                    reg->setGeneratorRecipe(
                            res.container_id, std::move(*_previous_generator_recipe));
                }
            }
        }
    }

    _previous_variant.reset();
    _previous_file_origin.reset();
    _previous_generator_recipe.reset();
    _replaced_existing = false;
    _created_container_id = EntityId{0};
    _executed = false;
    return CommandResult::ok({restore_key});
}

}// namespace commands
