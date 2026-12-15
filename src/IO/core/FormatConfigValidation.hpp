/**
 * @file FormatConfigValidation.hpp
 * @brief Shared templates for dry-run load and save JSON configuration validation.
 */

#ifndef DATAMANAGER_IO_FORMAT_CONFIG_VALIDATION_HPP
#define DATAMANAGER_IO_FORMAT_CONFIG_VALIDATION_HPP

#include "IFormatLoader.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"

#include <nlohmann/json.hpp>
#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace io {

namespace detail {

struct NoExtraValidation {
    template<typename FormatStruct>
    [[nodiscard]] std::optional<std::string> operator()(FormatStruct const &) const noexcept {
        return std::nullopt;
    }
};

template<typename FormatStruct, typename ExtraValidator>
[[nodiscard]] std::optional<std::string> validateStructConfig(
        IFormatLoader const & loader,
        std::string_view operation,
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config,
        std::string_view label,
        ExtraValidator && extra_validator) {
    if (!loader.supportsFormat(format, dataType)) {
        return loader.getLoaderName() + " does not support " + std::string(operation) +
               " format '" + format + "' for data type " +
               std::to_string(static_cast<int>(dataType));
    }

    try {
        nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
        auto fmt_result = rfl::json::read<FormatStruct, rfl::DefaultIfMissing>(obj.dump());
        if (!fmt_result) {
            return std::string(label) + " parsing failed: " +
                   std::string(fmt_result.error().what());
        }
        if (auto err = parameter_schema::detail::validateFields(fmt_result.value())) {
            return std::string(label) + " validation failed: " + *err;
        }
        return std::forward<ExtraValidator>(extra_validator)(fmt_result.value());
    } catch (std::exception const & e) {
        return std::string(label) + " parsing failed: " + std::string(e.what());
    }
}

}// namespace detail

/**
 * @brief Dry-run validate a load JSON configuration against @tparam FormatStruct.
 *
 * Checks @c loader.supportsFormat(format, dataType), deserializes @p config into
 * @tparam FormatStruct via reflect-cpp, runs @c parameter_schema::detail::validateFields(),
 * and optionally invokes @p extra_validator for cross-field rules without touching disk.
 */
template<typename FormatStruct, typename ExtraValidator = detail::NoExtraValidation>
[[nodiscard]] std::optional<std::string> validateLoadConfig(
        IFormatLoader const & loader,
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config,
        std::string_view label,
        ExtraValidator && extra_validator = {}) {
    return detail::validateStructConfig<FormatStruct>(
            loader, "loading", format, dataType, config, label,
            std::forward<ExtraValidator>(extra_validator));
}

/**
 * @brief Dry-run validate a save JSON configuration against @tparam FormatStruct.
 *
 * Checks @c loader.supportsFormat(format, dataType), deserializes @p config into
 * @tparam FormatStruct via reflect-cpp, runs @c parameter_schema::detail::validateFields(),
 * and optionally invokes @p extra_validator for cross-field rules without touching disk.
 */
template<typename FormatStruct, typename ExtraValidator = detail::NoExtraValidation>
[[nodiscard]] std::optional<std::string> validateSaveConfig(
        IFormatLoader const & loader,
        std::string const & format,
        DM_DataType dataType,
        nlohmann::json const & config,
        std::string_view label,
        ExtraValidator && extra_validator = {}) {
    return detail::validateStructConfig<FormatStruct>(
            loader, "saving", format, dataType, config, label,
            std::forward<ExtraValidator>(extra_validator));
}

}// namespace io

#endif// DATAMANAGER_IO_FORMAT_CONFIG_VALIDATION_HPP
