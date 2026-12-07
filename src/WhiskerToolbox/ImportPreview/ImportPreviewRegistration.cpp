/**
 * @file ImportPreviewRegistration.cpp
 * @brief Explicit registration of all built-in and optional format preview panels.
 */

#include "ImportPreviewRegistration.hpp"

#include "ImportPreviewRegistry.hpp"

namespace ImportPreview {

void registerImportPreviewPanels() {
    // Format preview libraries are registered explicitly here as they are migrated:
    // - Step 2.3: CSV (ImportPreview_CSV) & Binary (ImportPreview_Binary)
    // - Step 2.4: NumPy (ImportPreview_Npy) & Directory (ImportPreview_Directory)
    // - Step 2.5: Optional HDF5 (ImportPreview_HDF5, guarded by #ifdef ENABLE_HDF5)
    (void) ImportPreviewRegistry::instance();
}

}// namespace ImportPreview
