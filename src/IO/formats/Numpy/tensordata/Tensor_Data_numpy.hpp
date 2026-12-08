/**
 * @file Tensor_Data_numpy.hpp
 * @brief Numpy (.npy) loading and saving for TensorData objects
 *
 * Supports 2D tensors stored as .npy files. The first dimension is treated as
 * the row axis; remaining dimensions are flattened into features/columns.
 *
 * A companion sidecar file `<stem>_rows.npy` stores row labels:
 * - Ordinal / TimeFrameIndex rows: 1D int64 array of row labels
 * - Interval rows: 2D int64 array (N, 2) with [start, end] per row
 *
 * On load, if the sidecar is absent the tensor defaults to ordinal rows.
 */

#ifndef NEURALYZER_TENSOR_DATA_NUMPY_HPP
#define NEURALYZER_TENSOR_DATA_NUMPY_HPP

#include "datamanagerio_numpy_export.h"

#include <memory>
#include <string>

class TensorData;

/**
 * @brief Row interpretation mode when loading a .npy tensor without a `_rows.npy` sidecar.
 */
enum class NpyRowType {
    ordinal,///< Rows are plain indices 0..N-1 (default)
    time,   ///< Rows correspond to dense sequential TimeFrameIndex values [0, N)
};

/**
 * @brief Path-free format options for loading TensorData from a .npy file.
 *
 * The row_type field controls how rows are interpreted when no `_rows.npy` sidecar exists.
 */
struct NpyTensorLoadFormat {
    NpyRowType row_type = NpyRowType::ordinal;
};

/**
 * @brief Path-free format options for saving TensorData to a .npy file (no extra options).
 */
struct NpyTensorSaveFormat {};

/**
 * @brief Load a TensorData from a .npy file.
 * @param filepath Path to the input .npy file
 * @param format   Path-free format options
 * @return Shared pointer to the loaded TensorData
 * @throws std::runtime_error on file or parse errors
 * @perf_role IO::Numpy::TensorData::load
 * @perf_time NlgN
 * @perf_alloc linear_bytes
 */
DATAMANAGERIO_NUMPY_EXPORT std::shared_ptr<TensorData> load(
        std::string const & filepath,
        NpyTensorLoadFormat const & format = {});

/**
 * @brief Save a TensorData to a .npy file (plus companion `<stem>_rows.npy` sidecar).
 * @pre tensor must not be null
 * @perf_role IO::Numpy::TensorData::save
 * @perf_time NlgN
 * @perf_alloc linear_bytes
 * @pre tensor must be at least 2D
 * @param filepath Target output .npy file path
 * @param tensor   Pointer to the TensorData to save (non-owning, caller retains ownership)
 * @param format   Path-free format options
 * @return true on success
 */
DATAMANAGERIO_NUMPY_EXPORT bool save(
        std::string const & filepath,
        TensorData const * tensor,
        NpyTensorSaveFormat const & format = {});

#endif// NEURALYZER_TENSOR_DATA_NUMPY_HPP
