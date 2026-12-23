/**
 * @file Tensor_Data_numpy.hpp
 * @brief Numpy (.npy) loading and saving for 2D and N-D TensorData objects
 *
 * Persists `TensorData` buffers as C-order (row-major) float32 `.npy` files preserving
 * the exact N-dimensional tensor shape (`[N, C]` for 2D matrices, `[K, N, C]` for 3D
 * Armadillo cubes, and arbitrary rank for dense N-D tensors). On load, 1D/2D `.npy`
 * arrays construct 2D `TensorData` (honoring an optional `<stem>_rows.npy` sidecar for
 * `TimeFrameIndex`, `Interval`, or `EntityId` rows), while rank >= 3 arrays preserve
 * their full multi-dimensional shape via `TensorData::createND()`.
 *
 * @note Owns only `.npy` binary serialization and companion row-label sidecars; axis
 *       column names, `TimeFrame` clock bindings, and higher-level domain semantics
 *       remain outside this loader.
 */

#ifndef NEURALYZER_TENSOR_DATA_NUMPY_HPP
#define NEURALYZER_TENSOR_DATA_NUMPY_HPP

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
std::shared_ptr<TensorData> load(
        std::string const & filepath,
        NpyTensorLoadFormat const & format = {});

/**
 * @brief Save a TensorData to a .npy file (plus companion `<stem>_rows.npy` sidecar for 1D/2D).
 * @pre tensor must not be null
 * @pre tensor must be at least 1D with all dimensions > 0
 * @perf_role IO::Numpy::TensorData::save
 * @perf_time NlgN
 * @perf_alloc linear_bytes
 * @param filepath Target output .npy file path
 * @param tensor   Pointer to the TensorData to save (non-owning, caller retains ownership)
 * @param format   Path-free format options
 * @return true on success
 */
bool save(
        std::string const & filepath,
        TensorData const * tensor,
        NpyTensorSaveFormat const & format = {});

#endif// NEURALYZER_TENSOR_DATA_NUMPY_HPP
