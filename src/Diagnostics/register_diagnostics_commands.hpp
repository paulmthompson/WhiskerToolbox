/**
 * @file register_diagnostics_commands.hpp
 * @brief Entry point registering Diagnostics-owned commands into CommandRegistry.
 *
 * Keeps command registration explicit and idempotent so headless hosts and tests can opt into
 * `Diagnostics` commands without relying on static initialization order across translation units.
 *
 * @note Owns only idempotent `CommandRegistry` registration for `Diagnostics` commands.
 */

#ifndef NEURALYZER_DIAGNOSTICS_REGISTER_DIAGNOSTICS_COMMANDS_HPP
#define NEURALYZER_DIAGNOSTICS_REGISTER_DIAGNOSTICS_COMMANDS_HPP

namespace Neuralyzer::Diagnostics {

/**
 * @brief Idempotently register all Diagnostics-owned commands (`PropagateUncertainty`) into `CommandRegistry`.
 */
void register_diagnostics_commands();

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_REGISTER_DIAGNOSTICS_COMMANDS_HPP
