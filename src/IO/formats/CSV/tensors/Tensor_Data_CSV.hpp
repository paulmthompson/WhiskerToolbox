/**
 * @file Tensor_Data_CSV.hpp
 * @brief CSV loading and saving for 2D and opt-in long-form 3D TensorData objects
 *
 * Persists 2D `TensorData` matrices as delimited text tables with a leading row-label
 * column (`TimeFrameIndex`, `Interval`, `EntityId`, or `Ordinal`) and one data column
 * per feature. To prevent silent data loss on 3D `[K_slices, N_rows, C_cols]` cubes,
 * `save()` rejects rank != 2 by default unless `CSVTensorSaveFormat::flatten_3d_long_form`
 * is explicitly enabled, in which case all slices are emitted as tidy `slice,row,<cols...>`
 * rows suitable for downstream tabular consumers.
 *
 * @note Owns only delimited text serialization and row-label formatting; `TimeFrame`
 *       clock bindings, axis coordinate scales, and higher-level domain semantics belong
 *       outside this loader.
 */

#ifndef TENSOR_DATA_CSV_HPP
#define TENSOR_DATA_CSV_HPP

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
    bool flatten_3d_long_form = false;///< Emit 3D [K, N, C] cubes as tidy `slice,row,<cols...>` rows
};

/**
 * @brief Load a TensorData from a CSV file using path-free format options.
 * @param filepath Path to the CSV file
 * @param format Format options (delimiter, has_header)
 * @return Shared pointer to the loaded TensorData
 * @throws std::runtime_error on file or parse errors
 * @perf_role IO::CSV::TensorData::load
 * @perf_time NlgN
 * @perf_alloc linear_bytes
 */
std::shared_ptr<TensorData> load(std::string const & filepath,
                                 CSVTensorLoadFormat const & format = {});

/**
 * @brief Save a TensorData to a CSV file using path-free format options.
 * @pre tensor must not be null
 * @pre tensor must be 2D, or 3D when `format.flatten_3d_long_form` is true
 * @param filepath Destination CSV file path
 * @param tensor Pointer to the TensorData to save (non-owning, caller retains ownership)
 * @param format Format options (delimiter, has_header, precision, flatten_3d_long_form)
 * @return true on success, false on invalid rank or I/O failure
 * @perf_role IO::CSV::TensorData::save
 * @perf_time NlgN
 * @perf_alloc linear_bytes
 */
bool save(std::string const & filepath,
          TensorData const * tensor,
          CSVTensorSaveFormat const & format = {});

#endif// TENSOR_DATA_CSV_HPP
