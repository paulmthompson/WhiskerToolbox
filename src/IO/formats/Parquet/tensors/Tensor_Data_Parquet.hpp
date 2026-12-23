/**
 * @file Tensor_Data_Parquet.hpp
 * @brief Apache Parquet loader and saver options and functions for 2D and 3D TensorData objects
 *
 * Persists `TensorData` objects as columnar Apache Parquet files via Arrow:
 * - **2D tensors (`[N_rows, C_cols]`):** Leading row-label column(s) (`row` for
 *   `Ordinal`/`TimeFrameIndex`, `row_start` + `row_end` for `Interval`, or `entity_id` for
 *   `EntityId`) followed by one float32/float64 column per named feature, with Arrow schema
 *   key-value metadata recording `neuralyzer_row_type` for lossless round-trip.
 * - **3D tensors (`[K_slices, N_rows, C_cols]`):** Tidy columnar table with `slice` and `row`
 *   int64 index columns followed by one float32/float64 column per feature across all `K * N`
 *   entries, directly readable by Python (`pyarrow`/`pandas`/`polars`) and R (`arrow`).
 *
 * @note Owns only Parquet columnar serialization and Arrow schema metadata; `TimeFrame`
 *       clock bindings, axis coordinate scales, and higher-level domain semantics remain
 *       outside this loader.
 */
#ifndef TENSOR_DATA_PARQUET_HPP
#define TENSOR_DATA_PARQUET_HPP

#include "../ParquetCompression.hpp"

#include <expected>
#include <memory>
#include <string>

class TensorData;

/**
 * @brief Path-free format options for loading TensorData from Parquet files.
 */
struct ParquetTensorLoadFormat {
    std::string row_column = "row";    ///< Name of the integer row-label column (2D & 3D)
    std::string slice_column = "slice";///< Name of the 3D slice index column (when present, loads 3D [K, N, C])
};

/**
 * @brief Path-free format options for saving TensorData to Parquet files.
 */
struct ParquetTensorSaveFormat {
    std::string row_column = "row";                             ///< Output int64 row-label column name
    std::string slice_column = "slice";                         ///< Output int64 slice-index column name (3D tensors)
    ParquetCompression compression = ParquetCompression::Snappy;///< Lossless Parquet page compression codec
    bool use_float64 = false;                                   ///< Store feature values as float64 instead of float32
};

/**
 * @brief Load a 2D or 3D TensorData from an Apache Parquet file.
 *
 * When `format.slice_column` is present in the Parquet schema, reconstructs a 3D `[K, N, C]`
 * `TensorData` from tidy `(slice, row, <features...>)` columns. Otherwise loads a 2D `[N, C]`
 * `TensorData`, honoring `neuralyzer_row_type` schema metadata or inferring `Interval`
 * (`row_start`/`row_end`), `EntityId` (`entity_id`), `TimeFrameIndex`, or `Ordinal` rows.
 *
 * @param filepath Path to the source Parquet file.
 * @param format   Column name options.
 * @return Loaded TensorData on success, or an error diagnostic string on I/O/schema/type failure.
 */
[[nodiscard]] std::expected<std::shared_ptr<TensorData>, std::string> load(
        std::string const & filepath,
        ParquetTensorLoadFormat const & format = {});

/**
 * @brief Atomically save a 2D or 3D TensorData to an Apache Parquet file.
 *
 * Uses `writeParquetTableAtomic()` so partial writes never corrupt the destination file.
 * Rejects tensors whose rank is not 2 or 3.
 *
 * @param filepath  Destination Parquet file path.
 * @param tensor    Non-null pointer to the TensorData to save (non-owning).
 * @param format    Column name, compression, and precision options.
 * @param error_out Optional output string populated with diagnostic details on failure.
 * @return true on success, false on invalid rank, I/O, or Arrow error.
 *
 * @pre tensor must not be null.
 */
[[nodiscard]] bool save(
        std::string const & filepath,
        TensorData const * tensor,
        ParquetTensorSaveFormat const & format = {},
        std::string * error_out = nullptr);

#endif// TENSOR_DATA_PARQUET_HPP
