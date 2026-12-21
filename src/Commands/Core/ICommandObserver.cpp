/**
 * @file ICommandObserver.cpp
 * @brief Implementation of CommandObserverHub fan-out dispatch.
 */

#include "Commands/Core/ICommandObserver.hpp"

#include <algorithm>

namespace commands {

void CommandObserverHub::addObserver(ICommandObserver * const observer) {
    if (observer == nullptr || observer == this) {
        return;
    }
    if (std::ranges::find(_observers, observer) == _observers.end()) {
        _observers.push_back(observer);
    }
}

void CommandObserverHub::removeObserver(ICommandObserver * const observer) noexcept {
    std::erase(_observers, observer);
}

void CommandObserverHub::clear() noexcept {
    _observers.clear();
}

void CommandObserverHub::beforeExecute(
        CommandDispatchInfo const & info,
        CommandContext const & ctx) {
    auto const snapshot = _observers;
    for (ICommandObserver * const obs: snapshot) {
        obs->beforeExecute(info, ctx);
    }
}

void CommandObserverHub::afterExecute(
        CommandDispatchInfo const & info,
        ICommand const & command,
        CommandResult const & result,
        CommandContext const & ctx) {
    auto const snapshot = _observers;
    for (ICommandObserver * const obs: snapshot) {
        obs->afterExecute(info, command, result, ctx);
    }
}

void CommandObserverHub::beforeUndo(
        CommandDispatchInfo const & info,
        ICommand const & command,
        CommandContext const & ctx) {
    auto const snapshot = _observers;
    for (ICommandObserver * const obs: snapshot) {
        obs->beforeUndo(info, command, ctx);
    }
}

void CommandObserverHub::afterUndo(
        CommandDispatchInfo const & info,
        ICommand const & command,
        CommandResult const & result,
        CommandContext const & ctx) {
    auto const snapshot = _observers;
    for (ICommandObserver * const obs: snapshot) {
        obs->afterUndo(info, command, result, ctx);
    }
}

}// namespace commands
