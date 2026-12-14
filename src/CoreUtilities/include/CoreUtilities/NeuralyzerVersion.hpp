/**
 * @file NeuralyzerVersion.hpp
 * @brief Build-time version and git commit metadata for Neuralyzer.
 */

#ifndef NEURALYZER_VERSION_HPP
#define NEURALYZER_VERSION_HPP

#include <string_view>

namespace Neuralyzer {

/**
 * @brief Return the Neuralyzer version string (from CMake PROJECT_VERSION).
 * @return Non-empty semantic version string, e.g. `"0.5.0"`.
 * @post Return value is never empty.
 */
[[nodiscard]] std::string_view version() noexcept;

/**
 * @brief Return the short git commit SHA recorded at build time.
 * @return Short git commit hash (e.g. `"a1b2c3d"`), or `"unknown"` when git
 *         metadata is unavailable.
 * @post Return value is never empty.
 */
[[nodiscard]] std::string_view gitSha() noexcept;

}// namespace Neuralyzer

#endif// NEURALYZER_VERSION_HPP
