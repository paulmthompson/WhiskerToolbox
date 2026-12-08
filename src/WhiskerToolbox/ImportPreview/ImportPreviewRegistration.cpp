/**
 * @file ImportPreviewRegistration.cpp
 * @brief Explicit registration of all built-in and optional format preview panels.
 */

#include "ImportPreviewRegistration.hpp"

#include "ImportPreviewRegistry.hpp"

namespace ImportPreview {

void registerImportPreviewPanels() {
    // Container discovery plugins are registered explicitly here:
    // - Step 2.4: Optional HDF5 tree browser (ImportPreview_HDF5, guarded by #ifdef ENABLE_HDF5)
    (void) ImportPreviewRegistry::instance();
}

}// namespace ImportPreview
