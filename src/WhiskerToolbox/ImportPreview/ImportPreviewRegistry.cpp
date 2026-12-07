/**
 * @file ImportPreviewRegistry.cpp
 * @brief Implementation of ImportPreviewRegistry.
 */

#include "ImportPreviewRegistry.hpp"

#include <cassert>
#include <utility>

namespace ImportPreview {

ImportPreviewRegistry & ImportPreviewRegistry::instance() {
    static ImportPreviewRegistry registry;
    return registry;
}

void ImportPreviewRegistry::registerPanel(std::string const & panel_id,
                                          std::vector<std::string> const & formats,
                                          PreviewPanelFactory factory) {
    assert(!panel_id.empty() && "ImportPreviewRegistry::registerPanel: panel_id must not be empty");
    assert(static_cast<bool>(factory) && "ImportPreviewRegistry::registerPanel: factory must be callable");

    unregisterPanel(panel_id);

    _factories.emplace(panel_id, std::move(factory));
    for (auto const & fmt: formats) {
        if (!fmt.empty()) {
            _format_to_panel[fmt] = panel_id;
        }
    }
}

void ImportPreviewRegistry::unregisterPanel(std::string const & panel_id) {
    _factories.erase(panel_id);
    for (auto it = _format_to_panel.begin(); it != _format_to_panel.end();) {
        if (it->second == panel_id) {
            it = _format_to_panel.erase(it);
        } else {
            ++it;
        }
    }
}

void ImportPreviewRegistry::clear() {
    _factories.clear();
    _format_to_panel.clear();
}

bool ImportPreviewRegistry::hasPreviewFor(std::string const & format) const {
    return _format_to_panel.contains(format);
}

std::optional<std::string> ImportPreviewRegistry::panelIdFor(std::string const & format) const {
    auto const it = _format_to_panel.find(format);
    if (it == _format_to_panel.end()) {
        return std::nullopt;
    }
    return it->second;
}

IImportPreviewPanel * ImportPreviewRegistry::createPreviewFor(
        std::string const & format,
        QWidget * parent) const {
    auto const fmt_it = _format_to_panel.find(format);
    if (fmt_it == _format_to_panel.end()) {
        return nullptr;
    }
    auto const fac_it = _factories.find(fmt_it->second);
    if (fac_it == _factories.end() || !fac_it->second) {
        return nullptr;
    }
    return fac_it->second(parent);
}

std::vector<std::string> ImportPreviewRegistry::registeredFormats() const {
    std::vector<std::string> formats;
    formats.reserve(_format_to_panel.size());
    for (auto const & [fmt, panel_id]: _format_to_panel) {
        (void) panel_id;
        formats.push_back(fmt);
    }
    return formats;
}

}// namespace ImportPreview
