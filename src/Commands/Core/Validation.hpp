/**
 * @file Validation.hpp
 * @brief Pre-execution static validation of command sequences and per-command sub-payload hooks.
 *
 * Validates `CommandSequenceDescriptor` trees without mutating `DataManager` (checking command
 * registration, parameter schema constraints, `${variable}` resolution, and optional live-key
 * compatibility) and provides an open per-command sidecar registry through which command-owning
 * libraries can register deep static validators for external file or inline JSON sub-payloads.
 *
 * @note Owns dry-run command sequence checks and per-command static sub-payload validator lookup
 *       only; runtime command execution resides in `SequenceExecution`.
 */

#ifndef COMMAND_VALIDATION_HPP
#define COMMAND_VALIDATION_HPP

#include "DataTypeEnum/DM_DataType.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace commands {

struct CommandContext;
struct CommandSequenceDescriptor;

/**
 * @brief Result of validating a command sequence before execution.
 */
struct ValidationResult {
    /** @brief True if no fatal errors were found. */
    bool valid = true;

    /**
     * @brief Non-fatal issues (e.g., data keys not yet present in DataManager).
     */
    std::vector<std::string> warnings;

    /**
     * @brief Fatal issues that would cause execution failure.
     */
    std::vector<std::string> errors;
};

/**
 * @brief Validate a command sequence without executing it.
 *
 * Performs five checks in order of increasing specificity:
 *   1. Structural: all command_name values map to known commands in the factory
 *   2. Deserialization: parameters deserialize into expected param structs
 *   3. Variable resolution: all ${variable} references resolve
 *   4. Data key existence (optional, requires DataManager): referenced keys exist
 *   5. Type compatibility (optional, requires DataManager): move/copy source and
 *      destination resolve to the same DataTypeVariant alternative
 *
 * Checks 1–3 run without a DataManager. Checks 4–5 only run when
 * ctx.data_manager is non-null.
 *
 * @param seq The command sequence descriptor to validate.
 * @param ctx Runtime context (for variable resolution and optional DataManager).
 * @return ValidationResult with any errors and warnings found.
 */
ValidationResult validateSequence(
        CommandSequenceDescriptor const & seq,
        CommandContext const & ctx);

/**
 * @brief Find all unresolved ${variable} references in a string.
 *
 * Returns the variable names (without the ${} delimiters) for each reference
 * that remains in the string.
 *
 * @param input String potentially containing ${variable} references.
 * @return Variable names for each ${...} pattern found in @p input.
 */
std::vector<std::string> findUnresolvedVariables(std::string const & input);

/**
 * @brief Result of statically validating an external file or inline JSON sub-payload for a command.
 */
struct SubPayloadValidationResult {
    bool valid = false;                    ///< Fail-closed default; true when payload parsed and passed static checks
    std::vector<std::string> errors;       ///< Diagnostic errors reported during sub-payload validation
    std::optional<DM_DataType> output_type;///< Resolved output container data type when determinable
};

/**
 * @brief Discriminates whether a command sub-payload string names a file path or an inline JSON document.
 */
enum class SubPayloadSourceKind : std::uint8_t {
    FilePath,  ///< Payload string is a filesystem path to an external JSON specification
    InlineJson,///< Payload string is a normalized inline JSON document
};

/**
 * @brief Callback validating an external or inline sub-payload for a registered command given an optional input type.
 */
using CommandSubPayloadValidator = std::function<SubPayloadValidationResult(
        SubPayloadSourceKind source_kind,
        std::string const & payload,
        std::optional<DM_DataType> input_type)>;

/**
 * @brief Register, replace, or clear a static sub-payload validator for @p command_name.
 *
 * Pass an empty `CommandSubPayloadValidator` to remove any validator previously registered
 * for @p command_name.
 *
 * @param command_name Registered command name owning the sub-payload contract.
 * @param validator Callback invoked during dry-run validation, or empty to unregister.
 * @note Thread-safety: Expected to be called during single-threaded command registration
 *       at startup before concurrent `findCommandSubPayloadValidator()` queries.
 */
void registerCommandSubPayloadValidator(
        std::string command_name,
        CommandSubPayloadValidator validator);

/**
 * @brief Look up a registered static sub-payload validator for @p command_name.
 *
 * @param command_name Registered command name to query.
 * @return Non-owning pointer to the registered callback, or `nullptr` if none is registered.
 */
[[nodiscard]] CommandSubPayloadValidator const * findCommandSubPayloadValidator(
        std::string const & command_name);

}// namespace commands

#endif// COMMAND_VALIDATION_HPP
