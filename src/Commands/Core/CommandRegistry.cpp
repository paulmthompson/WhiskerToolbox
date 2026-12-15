/**
 * @file CommandRegistry.cpp
 * @brief Implementation of the CommandRegistry singleton
 */

#include "CommandRegistry.hpp"

#include <cassert>

namespace commands {

CommandRegistry & CommandRegistry::instance() {
    static CommandRegistry registry;
    return registry;
}

void CommandRegistry::registerCommand(
        std::string name,
        CommandCreator creator,
        CommandInfo info,
        CommandParamValidator validator) {
    assert(!name.empty() && "CommandRegistry: name must not be empty");
    assert(_commands.find(name) == _commands.end() &&
           "CommandRegistry: duplicate command registration");

    _commands.emplace(
            std::move(name),
            Entry{.creator = std::move(creator), .info = std::move(info), .validator = std::move(validator)});
}

bool CommandRegistry::isKnown(std::string const & name) const {
    return _commands.contains(name);
}

std::unique_ptr<ICommand> CommandRegistry::create(
        std::string const & name,
        std::string const & params_json) const {
    auto const it = _commands.find(name);
    if (it == _commands.end()) {
        return nullptr;
    }
    return it->second.creator(params_json);
}

rfl::Result<std::unique_ptr<ICommand>> CommandRegistry::createWithResult(
        std::string const & name,
        std::string const & params_json) const {
    auto const it = _commands.find(name);
    if (it == _commands.end()) {
        return rfl::error("Unknown command '" + name + "'");
    }

    auto cmd = it->second.creator(params_json);
    if (cmd) {
        return cmd;
    }

    if (it->second.validator) {
        if (auto err = it->second.validator(params_json); err.has_value()) {
            return rfl::error(*err);
        }
    }
    return rfl::error("Failed to deserialize parameters for command '" + name + "'");
}

std::optional<std::string> CommandRegistry::validateParameters(
        std::string const & name,
        std::string const & params_json) const {
    auto const it = _commands.find(name);
    if (it == _commands.end()) {
        return "Unknown command '" + name + "'";
    }

    if (it->second.validator) {
        return it->second.validator(params_json);
    }

    // Fallback for manually registered commands without an explicit validator
    if (!it->second.creator(params_json)) {
        return "Parameters failed to deserialize for command '" + name + "'";
    }
    return std::nullopt;
}

std::vector<CommandInfo> CommandRegistry::availableCommands() const {
    std::vector<CommandInfo> result;
    result.reserve(_commands.size());
    for (auto const & [key, entry]: _commands) {
        result.push_back(entry.info);
    }
    return result;
}

std::optional<CommandInfo> CommandRegistry::commandInfo(std::string const & name) const {
    auto const it = _commands.find(name);
    if (it == _commands.end()) {
        return std::nullopt;
    }
    return it->second.info;
}

std::size_t CommandRegistry::size() const {
    return _commands.size();
}

void CommandRegistry::unregisterCommand(std::string const & name) {
    _commands.erase(name);
}

void CommandRegistry::clear() {
    _commands.clear();
}

}// namespace commands
