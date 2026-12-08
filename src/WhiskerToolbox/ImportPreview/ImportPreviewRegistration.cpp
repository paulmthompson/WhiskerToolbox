/**
 * @file ImportPreviewRegistration.cpp
 * @brief Explicit registration of all built-in and optional format preview panels.
 */

#include "ImportPreviewRegistration.hpp"

#include "CSV/CsvImportPreviewPanel.hpp"

namespace ImportPreview {

void registerImportPreviewPanels() {
    registerCsvPreviewPanel();
    // Future modular discovery registrations:
    // - Step 2.4: Directory (ImportPreview_Directory) & optional HDF5 (ImportPreview_HDF5, #ifdef ENABLE_HDF5)
}

}// namespace ImportPreview
