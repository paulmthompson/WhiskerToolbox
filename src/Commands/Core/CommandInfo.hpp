/**
 * @file CommandInfo.hpp
 * @brief Static metadata for a registered command, including its ParameterSchema.
 */

#ifndef COMMAND_INFO_HPP
#define COMMAND_INFO_HPP

#include "Core/CommandContractSpec.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

#include <optional>
#include <string>
#include <vector>

namespace commands {

/**
 * @brief Static metadata describing a registered command.
 *
 * One CommandInfo exists per command type. It provides the information
 * needed for UI command pickers, guided editors, and introspection.
 */
struct CommandInfo {
    /** @brief Command display and registry name (must match ICommand::commandName()). */
    std::string name;

    /** @brief Human-readable description shown in command pickers and editors. */
    std::string description;

    /**
     * @brief Logical grouping for UI organization.
     *
     * Examples: "data_mutation", "meta", "persistence", "navigation".
     */
    std::string category;

    /** @brief True if the command implements undo via ICommand::undo(). */
    bool supports_undo = false;

    /**
     * @brief Data types this command can operate on.
     *
     * Empty when the command is not tied to a specific data object type.
     */
    std::vector<std::string> supported_data_types;

    /**
     * @brief Schema describing the command's JSON parameters.
     *
     * Populated automatically by registerTypedCommand() or set manually
     * when registering via CommandRegistry::registerCommand().
     */
    ParameterSchema parameter_schema;

    /**
     * @brief Optional declarative identity/ownership contract specification.
     *
     * Commands carrying a populated `contract_spec` are automatically discovered and
     * fuzzed by ShadowOracle v2 (`RegistryCommandFuzzer`). Enrolled iteratively across
     * Phase S3 (`Steps S3a-S3d`) up to a 100% CommandRegistry completeness gate.
     */
    std::optional<CommandContractSpec> contract_spec{};
};

}// namespace commands

#endif// COMMAND_INFO_HPP
