#ifndef IMPORT_PREVIEW_REGISTRY_HPP
#define IMPORT_PREVIEW_REGISTRY_HPP

/**
 * @file ImportPreviewRegistry.hpp
 * @brief Singleton registry mapping LoaderRegistry format identifiers to IImportPreviewPanel factories.
 */

#include "IImportPreviewPanel.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

class QWidget;

namespace ImportPreview {

/**
 * @brief Factory function that constructs an IImportPreviewPanel owned by @p parent.
 */
using PreviewPanelFactory = std::function<IImportPreviewPanel *(QWidget * parent)>;

/**
 * @brief Registry mapping IO format strings (e.g. "csv", "binary", "hdf5") to preview panel factories.
 *
 * Multiple format aliases (such as "csv", "dlc_csv", "csv_binary_state") can share one logical
 * `panel_id`, allowing host widgets like GenericDataImport_Widget to cache and reuse one panel
 * instance across related formats.
 *
 * Not thread-safe — intended for use on the Qt GUI thread.
 */
class ImportPreviewRegistry {
public:
    /**
     * @brief Access the process-wide singleton registry.
     */
    [[nodiscard]] static ImportPreviewRegistry & instance();

    /**
     * @brief Register a preview panel factory for one or more format identifiers.
     *
     * Idempotent: if @p panel_id was already registered, its previous format bindings and
     * factory are replaced cleanly.
     *
     * @param panel_id Unique logical panel identifier (e.g. "csv", "binary", "hdf5").
     * @param formats  LoaderRegistry format strings handled by this panel.
     * @param factory  Callable creating a new panel instance (must not be empty).
     */
    void registerPanel(std::string const & panel_id,
                       std::vector<std::string> const & formats,
                       PreviewPanelFactory factory);

    /**
     * @brief Unregister a panel and remove all format bindings associated with it.
     */
    void unregisterPanel(std::string const & panel_id);

    /**
     * @brief Remove all registered panels and format bindings.
     */
    void clear();

    /**
     * @brief Return true if a preview panel is registered for @p format.
     */
    [[nodiscard]] bool hasPreviewFor(std::string const & format) const;

    /**
     * @brief Return the logical panel_id registered for @p format, or std::nullopt if none.
     */
    [[nodiscard]] std::optional<std::string> panelIdFor(std::string const & format) const;

    /**
     * @brief Instantiate the preview panel registered for @p format.
     *
     * @param format LoaderRegistry format string.
     * @param parent Optional Qt parent widget taking ownership of the created panel.
     * @return Newly created panel owned by @p parent, or nullptr if no panel is registered.
     */
    [[nodiscard]] IImportPreviewPanel * createPreviewFor(
            std::string const & format,
            QWidget * parent = nullptr) const;

    /**
     * @brief Return a sorted list of all format identifiers that have a registered preview panel.
     */
    [[nodiscard]] std::vector<std::string> registeredFormats() const;

private:
    ImportPreviewRegistry() = default;

    std::map<std::string, PreviewPanelFactory> _factories;
    std::map<std::string, std::string> _format_to_panel;
};

}// namespace ImportPreview

#endif// IMPORT_PREVIEW_REGISTRY_HPP
