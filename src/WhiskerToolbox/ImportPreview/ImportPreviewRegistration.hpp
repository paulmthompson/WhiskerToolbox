#ifndef IMPORT_PREVIEW_REGISTRATION_HPP
#define IMPORT_PREVIEW_REGISTRATION_HPP

/**
 * @file ImportPreviewRegistration.hpp
 * @brief Single explicit entry point for registering all built-in and optional import preview panels.
 */

namespace ImportPreview {

/**
 * @brief Register all compiled format preview panels with ImportPreviewRegistry.
 *
 * Replaces static-initializer hacks and per-format `#ifdef` registration calls in main.cpp.
 * Calling this function multiple times is safe and idempotent.
 */
void registerImportPreviewPanels();

}// namespace ImportPreview

#endif// IMPORT_PREVIEW_REGISTRATION_HPP
