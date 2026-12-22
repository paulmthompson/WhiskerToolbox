/**
 * @file MutationGuard.cpp
 * @brief Implementation of debug-only MutationGuard infrastructure
 */

#include "MutationGuard.hpp"

#ifndef NDEBUG

#include <cassert>
#include <iostream>

namespace commands {

namespace {
thread_local CommandMutationScope g_mutation_scope = CommandMutationScope::OutsideCommand;
}// namespace

CommandMutationScope commandMutationScope() {
    return g_mutation_scope;
}

bool isInsideCommand() {
    return g_mutation_scope == CommandMutationScope::InsideMutatingCommand;
}

CommandGuard::CommandGuard(bool const allow_mutations)
    : _previous(g_mutation_scope) {
    g_mutation_scope = allow_mutations
                               ? CommandMutationScope::InsideMutatingCommand
                               : CommandMutationScope::InsideReadOnlyCommand;
}

CommandGuard::~CommandGuard() {
    g_mutation_scope = _previous;
}

void warnIfOutsideCommand(char const * method_name) {
    if (g_mutation_scope == CommandMutationScope::InsideReadOnlyCommand) {
        std::cerr << "[MutationGuard] DataManager::" << method_name
                  << "() called inside a declared read-only command (isMutating() == false)."
                  << std::endl;
        assert(false && "Read-only command mutated DataManager");
        return;
    }
    if (g_mutation_scope == CommandMutationScope::OutsideCommand) {
        std::cerr << "[MutationGuard] DataManager::" << method_name
                  << "() called outside a command scope. "
                  << "Consider routing this mutation through a command."
                  << std::endl;
    }
}

}// namespace commands

#endif// NDEBUG
