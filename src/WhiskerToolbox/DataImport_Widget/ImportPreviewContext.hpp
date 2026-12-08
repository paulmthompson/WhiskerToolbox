#ifndef IMPORT_PREVIEW_CONTEXT_HPP
#define IMPORT_PREVIEW_CONTEXT_HPP

/**
 * @file ImportPreviewContext.hpp
 * @brief Lightweight snapshot of the active import configuration forwarded to DataImportViewWidget.
 */

#include "DataTypeEnum/DM_DataType.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

#include <nlohmann/json.hpp>

#include <string>

/**
 * @brief Snapshot of the active file/format/options in GenericDataImport_Widget
 *        passed from the Right-zone properties panel to the Center-zone DataImportViewWidget.
 */
struct ImportPreviewContext {
    std::string filepath;
    DM_DataType data_type{DM_DataType::Unknown};
    std::string format;
    ParameterSchema schema;
    nlohmann::json format_options = nlohmann::json::object();
};

#endif// IMPORT_PREVIEW_CONTEXT_HPP
