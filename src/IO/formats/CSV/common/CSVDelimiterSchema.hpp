/**
 * @file CSVDelimiterSchema.hpp
 * @brief Shared ParameterFieldDescriptor annotators for CSV column and line delimiters.
 */
#ifndef CSV_DELIMITER_SCHEMA_HPP
#define CSV_DELIMITER_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace csv_schema {

/// Populate allowed_values and human-readable allowed_value_labels for a CSV column delimiter field.
inline void annotateColumnDelimiter(ParameterFieldDescriptor & field) {
    field.allowed_values = {",", "\t", ";", "|", " "};
    field.allowed_value_labels = {"Comma (,)", "Tab (\\t)", "Semicolon (;)", "Pipe (|)", "Space"};
}

/// Populate allowed_values and human-readable allowed_value_labels for a CSV line ending field.
inline void annotateLineDelimiter(ParameterFieldDescriptor & field) {
    field.allowed_values = {"\n", "\r\n", "\r"};
    field.allowed_value_labels = {"LF (\\n)", "CRLF (\\r\\n)", "CR (\\r)"};
}

}// namespace csv_schema

#endif// CSV_DELIMITER_SCHEMA_HPP
