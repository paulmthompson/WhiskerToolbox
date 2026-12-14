/**
 * @file register_deeplearning_commands.cpp
 * @brief Registers DeepLearning-owned commands with the CommandRegistry singleton
 */

#include "DeepLearning/register_deeplearning_commands.hpp"

#include "Commands/Core/CommandRegistry.hpp"

namespace dl {

void register_deeplearning_commands() {
    // DeepLearning commands will be registered here via CommandRegistry::instance().
}

}// namespace dl
