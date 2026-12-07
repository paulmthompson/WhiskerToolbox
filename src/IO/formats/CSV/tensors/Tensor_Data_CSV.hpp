/**
 * @file Tensor_Data_CSV.hpp
 * @brief CSV loading and saving for TensorData objects
 *
 * Supports 2D tensors with three row types: TimeFrameIndex, Interval, and Ordinal.
 * The CSV format uses a header row with column names and one data row per tensor row.
 *
 * Row label column format:
 * - TimeFrameIndex: integer time index
 * - Interval: "start-end" (e.g. "100-200")
 * - Ordinal: row index integer
 */

#ifndef TENSOR_DATA_CSV_HPP
#define TENSOR_DATA_CSV_HPP

#include "datamanagerio_export.h"

#include "ParameterSchema/FieldTypes.hpp"

#include <memory>
#include <string>

class TensorData;

/**
 * @brief Path-free format options for loading TensorData from CSV.
 *
 * The CSV file is expected to have:
 * - A header row with column names (first column is the row label)
 * - One data row per tensor row, with the row label in the first column
 *
 * Row types are auto-detected from the first data row:
 * - If the first cell contains a '-' character, it is parsed as an interval
 * - If it is a plain integer, it is parsed as a TimeFrameIndex
 * - Otherwise it is treated as ordinal
 */
struct CSVTensorLoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};
    bool has_header = true;
};

/**
 * @brief Path-free format options for saving TensorData to CSV.
 */
struct CSVTensorSaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};
    bool has_header = true;
    parameter_schema::BoundedInt<0, 15> precision{6};
};

/**
 * @brief Load a TensorData from a CSV file using path-free format options.
 * @param filepath Path to the CSV file
 * @param format Format options (delimiter, has_header)
 * @return Shared pointer to the loaded TensorData
 * @throws std::runtime_error on file or parse errors
 * @perf_role{IO::CSV::TensorData::load}
 * @perf_contract{O(N) bytes and <= O(N log N) time}
 */
DATAMANAGERIO_EXPORT std::shared_ptr<TensorData> load(std::string const & filepath,
                                                      CSVTensorLoadFormat const & format = {});

/**
 * @brief Save a TensorData to a CSV file using path-free format options.
 * @pre tensor must not be null
 * @pre tensor must be at least 2D
 * @param filepath Destination CSV file path
 * @param tensor Pointer to the TensorData to save (non-owning, caller retains ownership)
 * @param format Format options (delimiter, has_header, precision)
 * @return true on success
 * @perf_role{IO::CSV::TensorData::save}
 * @perf_contract{O(N) bytes and <= O(N log N) time}
 */
DATAMANAGERIO_EXPORT bool save(std::string const & filepath,
                               TensorData const * tensor,
                               CSVTensorSaveFormat const & format = {});

#endif// TENSOR_DATA_CSV_HPP
