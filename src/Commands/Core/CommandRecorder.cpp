/**
 * @file CommandRecorder.cpp
 * @brief Implementation of CommandRecorder for capturing command execution traces
 */

#include "CommandRecorder.hpp"

#include "Commands/Core/CommandResult.hpp"

#include <rfl/json.hpp>

#include <utility>

namespace commands {

void CommandRecorder::afterExecute(
        CommandDispatchInfo const & info,
        ICommand const & /*command*/,
        CommandResult const & result,
        CommandContext const & /*ctx*/) {
    if (!result.success || info.nesting_depth != 0U) {
        return;
    }

    CommandDescriptor resolved_desc;
    resolved_desc.command_name = std::string(info.command_name);
    if (info.description.has_value()) {
        resolved_desc.description = std::string(*info.description);
    }

    if (!info.effective_params_json.empty()) {
        // Parse the resolved JSON to rfl::Generic for storage in the descriptor.
        // This may convert integers to doubles, but createCommandFromJson()
        // applies normalizeJsonNumbers() on replay, so the round-trip is safe.
        auto parsed_for_record = rfl::json::read<rfl::Generic>(
                std::string(info.effective_params_json));
        if (parsed_for_record) {
            resolved_desc.parameters = std::move(parsed_for_record.value());
        }
    }

    record(std::move(resolved_desc));
}

void CommandRecorder::record(CommandDescriptor desc) {
    _trace.push_back(std::move(desc));
    _observers.notifyObservers();
}

CommandSequenceDescriptor CommandRecorder::toSequence(std::string name) const {
    CommandSequenceDescriptor seq;
    if (!name.empty()) {
        seq.name = std::move(name);
    }
    seq.commands = _trace;
    return seq;
}

void CommandRecorder::clear() {
    _trace.clear();
    _observers.notifyObservers();
}

ObserverData::CallbackID CommandRecorder::addObserver(
        ObserverData::ObserverCallback callback,
        std::string name) {
    return _observers.addObserver(std::move(callback), std::move(name));
}

void CommandRecorder::removeObserver(ObserverData::CallbackID const id) {
    _observers.removeObserver(id);
}

}// namespace commands
