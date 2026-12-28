/**
 * @file CreateLinearTimeFrame.cpp
 * @brief Implementation of the CreateLinearTimeFrame command.
 */

#include "CreateLinearTimeFrame.hpp"

#include "Core/CommandContext.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/utils/DerivedTimeFrame.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <rfl/json.hpp>
#include <utility>

namespace commands {

CreateLinearTimeFrame::CreateLinearTimeFrame(CreateLinearTimeFrameParams p)
    : _params(std::move(p)) {}

std::string CreateLinearTimeFrame::commandName() const {
    return "CreateLinearTimeFrame";
}

std::string CreateLinearTimeFrame::toJson() const {
    return rfl::json::write(_params);
}

CommandResult CreateLinearTimeFrame::execute(CommandContext const & ctx) {
    _executed = false;
    _output_clock_id = EntityId{0};
    _previous_tf.reset();
    _previous_origin = ContainerOrigin::ManualInMemory;
    _previous_file_origin.reset();

    if (!ctx.data_manager) {
        return CommandResult::error("CreateLinearTimeFrame requires CommandContext::data_manager");
    }
    if (_params.output_time_key.empty()) {
        return CommandResult::error("CreateLinearTimeFrame requires a non-empty output_time_key");
    }

    TimeKey const key(_params.output_time_key);
    bool const allow_overwrite = _params.overwrite.value_or(true);
    if (ctx.data_manager->hasTime(key) && !allow_overwrite) {
        return CommandResult::error(
                "CreateLinearTimeFrame: TimeFrame '" + _params.output_time_key +
                "' already exists and overwrite is false");
    }

    LinearTimeFrameOptions opts;
    opts.count = _params.count;
    opts.start_tick = _params.start_tick.value_or(0);
    opts.step_ticks = _params.step_ticks.value_or(1);

    auto tf = createLinearTimeFrame(opts);
    if (!tf) {
        return CommandResult::error(
                "CreateLinearTimeFrame: invalid parameters (require 0 < count <= 10000000, "
                "step_ticks > 0, and no int64_t overflow)");
    }

    EntityId const prev_clk_id = ctx.data_manager->resolveTimeKey(key);
    _previous_tf = ctx.data_manager->getTime(key);
    if (prev_clk_id.isValid() && ctx.data_manager->getEntityRegistry() != nullptr) {
        auto const * reg = ctx.data_manager->getEntityRegistry();
        _previous_origin =
                reg->containerOrigin(prev_clk_id).value_or(ContainerOrigin::ManualInMemory);
        _previous_file_origin = reg->fileOrigin(prev_clk_id);
    }

    if (!ctx.data_manager->setTime(
                key, std::move(tf), allow_overwrite, ContainerOrigin::Derived)) {
        _previous_tf.reset();
        _previous_file_origin.reset();
        return CommandResult::error(
                "CreateLinearTimeFrame: failed to register TimeFrame '" +
                _params.output_time_key + "'");
    }

    _output_clock_id = ctx.data_manager->resolveTimeKey(key);
    _executed = true;
    return CommandResult::ok({_params.output_time_key});
}

CommandResult CreateLinearTimeFrame::undo(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error(
                "CreateLinearTimeFrame::undo requires CommandContext::data_manager");
    }
    if (!_executed) {
        return CommandResult::error("CreateLinearTimeFrame was not executed successfully");
    }

    auto * reg = ctx.data_manager->getEntityRegistry();
    std::string live_tk = _params.output_time_key;
    if (_output_clock_id.isValid() && ctx.data_manager->hasTime(_output_clock_id) &&
        reg != nullptr) {
        std::string const resolved_name = reg->containerName(_output_clock_id);
        if (!resolved_name.empty()) {
            live_tk = resolved_name;
        }
    }

    TimeKey const key(live_tk);
    if (_previous_tf) {
        ctx.data_manager->setTime(
                key, std::move(_previous_tf), /*overwrite=*/true, _previous_origin);
        EntityId const restored_clk = ctx.data_manager->resolveTimeKey(key);
        if (reg != nullptr && restored_clk.isValid() && _previous_file_origin.has_value()) {
            reg->setFileOrigin(restored_clk, std::move(*_previous_file_origin));
        }
    } else if (_output_clock_id.isValid() && ctx.data_manager->hasTime(_output_clock_id)) {
        ctx.data_manager->removeTime(_output_clock_id);
    } else {
        ctx.data_manager->removeTime(key);
    }

    _output_clock_id = EntityId{0};
    _previous_tf.reset();
    _previous_file_origin.reset();
    _executed = false;
    return CommandResult::ok({std::move(live_tk)});
}

}// namespace commands
