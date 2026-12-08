/**
 * @file ImportPreviewRegistration.cpp
 * @brief Explicit registration of all built-in and optional format preview panels.
 */

#include "ImportPreviewRegistration.hpp"

#include "ImportPreviewRegistry.hpp"

#ifdef ENABLE_HDF5
#include "HDF5/HDF5ImportPreviewPanel.hpp"
#endif

namespace ImportPreview {

void registerImportPreviewPanels() {
    (void) ImportPreviewRegistry::instance();
#ifdef ENABLE_HDF5
    registerHDF5PreviewPanel();
#endif
}

}// namespace ImportPreview
