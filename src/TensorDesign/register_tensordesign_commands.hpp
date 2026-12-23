/**
 * @file register_tensordesign_commands.hpp
 * @brief Registration function for TensorDesign-owned commands.
 *
 * Registers headless `TensorDesign` commands (such as `BuildTensorDesign`) into
 * `commands::CommandRegistry` without introducing an upward dependency from `Commands`
 * onto `TensorDesign`.
 *
 * @note Safe to call multiple times; subsequent calls are no-ops once commands are registered.
 */
#ifndef NEURALYZER_TENSORDESIGN_REGISTER_TENSORDESIGN_COMMANDS_HPP
#define NEURALYZER_TENSORDESIGN_REGISTER_TENSORDESIGN_COMMANDS_HPP

namespace Neuralyzer::TensorDesign {

/**
 * @brief Register TensorDesign commands with the CommandRegistry singleton.
 */
void register_tensordesign_commands();

}// namespace Neuralyzer::TensorDesign

#endif// NEURALYZER_TENSORDESIGN_REGISTER_TENSORDESIGN_COMMANDS_HPP
