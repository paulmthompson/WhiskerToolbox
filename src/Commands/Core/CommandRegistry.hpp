/**
 * @file CommandRegistry.hpp
 * @brief Singleton registry mapping command names to creator functions and metadata,
 *        plus a convenience helper for registering typed commands with automatic
 *        JSON deserialization and schema extraction.
 */

#ifndef COMMAND_REGISTRY_HPP
#define COMMAND_REGISTRY_HPP

#include "CommandInfo.hpp"
#include "ICommand.hpp"
#include "VariableSubstitution.hpp"

#include "ParameterSchema/ExtractParameterSchema.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <cassert>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace commands {

/**
 * @brief Type-erased command creator.
 *
 * Takes a normalized JSON parameter string and returns an owned command instance.
 *
 * @param params_json Normalized JSON parameter string for the command.
 * @return A new command instance, or nullptr if deserialization fails.
 */
using CommandCreator = std::function<std::unique_ptr<ICommand>(std::string const &)>;

/**
 * @brief Type-erased command parameter validator.
 *
 * Takes a JSON parameter string and returns std::nullopt on success, or a
 * human-readable diagnostic message describing the first deserialization or
 * field-constraint failure.
 */
using CommandParamValidator = std::function<std::optional<std::string>(std::string const &)>;

/**
 * @brief Singleton registry mapping command name strings to creator functions and metadata.
 *
 * Replaces the hardcoded if-else chain in CommandFactory. Libraries register their
 * commands via explicit dispatcher functions (e.g., register_core_commands()) that
 * call registerCommand() on this singleton.
 *
 * @note Thread-safety: Registration is expected to happen once at startup, before
 * any concurrent access. Query methods are safe for concurrent reads after
 * registration is complete.
 */
class CommandRegistry {
public:
    /**
     * @brief Access the singleton CommandRegistry instance.
     *
     * @return Reference to the process-wide CommandRegistry singleton.
     */
    static CommandRegistry & instance();

    /**
     * @brief Register a command with its creator function, metadata, and optional parameter validator.
     *
     * @param name Unique command name string (must not be empty).
     * @param creator Callable that deserializes JSON and constructs the command.
     * @param info Static metadata for the command.
     * @param validator Optional callable that validates JSON parameters and returns an error string on failure.
     * @pre name must not already be registered (asserts in debug builds).
     * @pre name must not be empty (asserts in debug builds).
     */
    void registerCommand(
            std::string name,
            CommandCreator creator,
            CommandInfo info,
            CommandParamValidator validator = {});

    /**
     * @brief Check if a command name has been registered.
     *
     * @param name Command name to query.
     * @return True if @p name is registered, false otherwise.
     */
    [[nodiscard]] bool isKnown(std::string const & name) const;

    /**
     * @brief Create a command instance from its name and a normalized JSON parameter string.
     *
     * @param name Registered command name.
     * @param params_json Normalized JSON parameter string for the command.
     * @return The constructed command, or nullptr if @p name is unknown or @p params_json
     *         fails to parse or validate.
     */
    [[nodiscard]] std::unique_ptr<ICommand> create(
            std::string const & name,
            std::string const & params_json) const;

    /**
     * @brief Create a command instance, preserving detailed deserialization and validation errors.
     *
     * @param name Registered command name.
     * @param params_json JSON parameter string for the command.
     * @return rfl::Result containing the constructed command, or an rfl::Error with field-level diagnostics.
     */
    [[nodiscard]] rfl::Result<std::unique_ptr<ICommand>> createWithResult(
            std::string const & name,
            std::string const & params_json) const;

    /**
     * @brief Validate JSON parameters for a command without executing or constructing it.
     *
     * Runs JSON number normalization, reflect-cpp deserialization (preserving rfl::Error
     * messages including field names, type errors, and rfl::Validator failures), and
     * parameter_schema::detail::validateFields() for FieldTypes constraints.
     *
     * @param name Registered command name.
     * @param params_json JSON parameter string for the command.
     * @return std::nullopt if valid, or a descriptive error message on failure.
     */
    [[nodiscard]] std::optional<std::string> validateParameters(
            std::string const & name,
            std::string const & params_json) const;

    /**
     * @brief Return metadata for all registered commands.
     *
     * @return Vector of CommandInfo for every registered command.
     */
    [[nodiscard]] std::vector<CommandInfo> availableCommands() const;

    /**
     * @brief Return metadata for a single command by name.
     *
     * @param name Registered command name to look up.
     * @return The CommandInfo for @p name, or std::nullopt if the name is not registered.
     */
    [[nodiscard]] std::optional<CommandInfo> commandInfo(std::string const & name) const;

    /**
     * @brief Return the number of registered commands.
     *
     * @return Count of registered command entries.
     */
    [[nodiscard]] std::size_t size() const;

    /**
     * @brief Remove a single registered command by name.
     *
     * Intended for RAII test isolation only — not for production use.
     *
     * @param name Command name to remove (no-op if not registered).
     */
    void unregisterCommand(std::string const & name);

    /**
     * @brief Remove all registered commands.
     *
     * Intended for test isolation only — not for production use.
     */
    void clear();

    // Non-copyable, non-movable
    CommandRegistry(CommandRegistry const &) = delete;
    CommandRegistry & operator=(CommandRegistry const &) = delete;
    CommandRegistry(CommandRegistry &&) = delete;
    CommandRegistry & operator=(CommandRegistry &&) = delete;

private:
    CommandRegistry() = default;

    struct Entry {
        CommandCreator creator;
        CommandInfo info;
        CommandParamValidator validator;
    };

    std::unordered_map<std::string, Entry> _commands;
};

/**
 * @brief Convenience helper to register a command with automatic JSON deserialization
 *        and ParameterSchema extraction.
 *
 * The creator function deserializes the JSON string into @p Params via
 * `rfl::json::read<Params, rfl::DefaultIfMissing>`, applying C++ default member
 * initializers for omitted JSON fields (same pattern as TransformsV2 and DataSynthesizer).
 * The parameter_schema field of @p info is populated via
 * `parameter_schema::detail::extractParameterSchema<Params>()`, applying @p annotate_schema
 * when provided or `NoUIHints` otherwise.
 *
 * @tparam CommandT Concrete ICommand subclass (must accept Params in its constructor).
 * @tparam Params reflect-cpp–annotated parameter struct.
 * @param reg The registry to register into.
 * @param name Command name string (must match CommandT::commandName()).
 * @param info Metadata — parameter_schema will be overwritten.
 * @param annotate_schema Optional UI-hint annotator applied to the extracted schema.
 */
template<typename CommandT, typename Params>
void registerTypedCommand(
        CommandRegistry & reg,
        std::string name,
        CommandInfo info,
        std::function<void(ParameterSchema &)> annotate_schema = {}) {
    if (annotate_schema) {
        info.parameter_schema =
                parameter_schema::detail::extractParameterSchema<Params>(annotate_schema);
    } else {
        info.parameter_schema = parameter_schema::detail::extractParameterSchema<Params>(
                parameter_schema::detail::NoUIHints);
    }
    reg.registerCommand(
            std::move(name),
            [](std::string const & params_json) -> std::unique_ptr<ICommand> {
                auto const json = normalizeJsonNumbers(params_json);
                auto p = rfl::json::read<Params, rfl::DefaultIfMissing>(json);
                if (!p) {
                    return nullptr;
                }
                if (parameter_schema::detail::validateFields(*p).has_value()) {
                    return nullptr;
                }
                return std::make_unique<CommandT>(std::move(*p));
            },
            std::move(info),
            [](std::string const & params_json) -> std::optional<std::string> {
                auto const json = normalizeJsonNumbers(params_json);
                auto p = rfl::json::read<Params, rfl::DefaultIfMissing>(json);
                if (!p) {
                    return std::string(p.error().what());
                }
                if (auto err = parameter_schema::detail::validateFields(*p)) {
                    return err;
                }
                return std::nullopt;
            });
}

}// namespace commands

#endif// COMMAND_REGISTRY_HPP
