/**
 * @file Tensor_Data_numpy.cpp
 * @brief Numpy (.npy) loading and saving implementation for TensorData objects
 */

#include "Tensor_Data_numpy.hpp"

#include "Tensors/DimensionDescriptor.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/TensorStorageBase.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "npy.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

/**
 * @brief Derive the sidecar row-label path from the data file path
 *
 * For "tensor.npy" → "tensor_rows.npy"
 */
std::filesystem::path rowsSidecarPath(std::filesystem::path const & data_path) {
    auto stem = data_path.stem().string();
    auto parent = data_path.parent_path();
    return parent / (stem + "_rows.npy");
}

/**
 * @brief Convert a Fortran-order (column-major) flat buffer to C-order (row-major).
 */
[[nodiscard]] std::vector<float> convertFortranToRowMajor(
        std::vector<float> const & src,
        std::vector<std::size_t> const & shape) {
    auto const ndim = shape.size();
    std::vector<std::size_t> f_strides(ndim, 1);
    for (std::size_t d = 1; d < ndim; ++d) {
        f_strides[d] = f_strides[d - 1] * shape[d - 1];
    }

    std::vector<float> dst(src.size());
    std::vector<std::size_t> idx(ndim, 0);
    for (float & out_val: dst) {
        std::size_t f_offset = 0;
        for (std::size_t d = 0; d < ndim; ++d) {
            f_offset += idx[d] * f_strides[d];
        }
        out_val = src[f_offset];

        // Advance N-D row-major odometer
        for (std::size_t d = ndim; d-- > 0;) {
            ++idx[d];
            if (idx[d] < shape[d]) {
                break;
            }
            idx[d] = 0;
        }
    }
    return dst;
}

/**
 * @brief Compute product of shape dimensions with overflow detection.
 */
[[nodiscard]] bool computeTotalElements(
        std::vector<std::size_t> const & shape,
        std::size_t & out_total) noexcept {
    if (shape.empty()) {
        return false;
    }
    std::size_t total = 1;
    for (auto const dim: shape) {
        if (dim == 0) {
            return false;
        }
        if (total > std::numeric_limits<std::size_t>::max() / dim) {
            return false;
        }
        total *= dim;
    }
    out_total = total;
    return true;
}

/**
 * @brief Materialize a TensorData into a contiguous C-order (row-major) float buffer.
 *
 * Uses direct Armadillo/Dense fast paths when available to avoid per-element virtual
 * dispatch on large 2D/3D tensors.
 */
[[nodiscard]] std::vector<float> extractRowMajorData(
        TensorData const & tensor,
        std::vector<std::size_t> const & shape,
        std::size_t total_elements) {
    auto const ndim = shape.size();
    auto const storage_type = tensor.storage().getStorageType();

    // Dense storage is already contiguous row-major
    if (storage_type == TensorStorageType::Dense) {
        auto const flat = tensor.flatData();
        return std::vector<float>(flat.begin(), flat.end());
    }

    std::vector<float> flat_data(total_elements);

    if (storage_type == TensorStorageType::Armadillo) {
        auto const col_major = tensor.flatData();
        if (col_major.size() == total_elements) {
            if (ndim == 3) {
                // Armadillo fcube(n_rows, n_cols, n_slices) stores each slice column-major:
                // element (r, c, s) is at s * (n_rows * n_cols) + c * n_rows + r.
                auto const n_slices = shape[0];
                auto const n_rows = shape[1];
                auto const n_cols = shape[2];
                auto const slice_stride = n_rows * n_cols;
                for (std::size_t s = 0; s < n_slices; ++s) {
                    auto const s_base = s * slice_stride;
                    for (std::size_t r = 0; r < n_rows; ++r) {
                        auto const r_base = s_base + r * n_cols;
                        for (std::size_t c = 0; c < n_cols; ++c) {
                            flat_data[r_base + c] = col_major[s_base + c * n_rows + r];
                        }
                    }
                }
                return flat_data;
            }
            if (ndim == 2) {
                // Armadillo fmat(n_rows, n_cols) stores column-major: (r, c) at c * n_rows + r.
                auto const n_rows = shape[0];
                auto const n_cols = shape[1];
                for (std::size_t r = 0; r < n_rows; ++r) {
                    auto const r_base = r * n_cols;
                    for (std::size_t c = 0; c < n_cols; ++c) {
                        flat_data[r_base + c] = col_major[c * n_rows + r];
                    }
                }
                return flat_data;
            }
            if (ndim == 1) {
                std::ranges::copy(col_major, flat_data.begin());
                return flat_data;
            }
        }
    }

    // Generic N-D odometer fallback (Lazy, View, LibTorch, etc.)
    std::vector<std::size_t> indices(ndim, 0);
    for (std::size_t flat_i = 0; flat_i < total_elements; ++flat_i) {
        flat_data[flat_i] = tensor.at(std::span<std::size_t const>{indices});
        for (std::size_t d = ndim; d-- > 0;) {
            ++indices[d];
            if (indices[d] < shape[d]) {
                break;
            }
            indices[d] = 0;
        }
    }
    return flat_data;
}

}// anonymous namespace

std::shared_ptr<TensorData> load(std::string const & filepath,
                                 NpyTensorLoadFormat const & format) {
    if (!std::filesystem::exists(filepath)) {
        throw std::runtime_error("Could not open .npy file: " + filepath);
    }

    auto npy_data = npy::read_npy<float>(filepath);

    // Convert shape to size_t vector
    std::vector<std::size_t> full_shape;
    full_shape.reserve(npy_data.shape.size());
    for (auto const dim: npy_data.shape) {
        full_shape.push_back(static_cast<std::size_t>(dim));
    }

    if (full_shape.empty()) {
        throw std::runtime_error("Empty tensor shape in .npy file: " + filepath);
    }

    if (npy_data.fortran_order && full_shape.size() >= 2) {
        npy_data.data = convertFortranToRowMajor(npy_data.data, full_shape);
    }

    // Rank >= 3 tensors preserve their exact multi-dimensional shape via TensorData::createND
    // (Armadillo cube for 3D, DenseTensorStorage for >3D).
    if (full_shape.size() >= 3) {
        std::vector<AxisDescriptor> axes;
        axes.reserve(full_shape.size());
        for (std::size_t d = 0; d < full_shape.size(); ++d) {
            axes.push_back(AxisDescriptor{.name = "dim" + std::to_string(d), .size = full_shape[d]});
        }
        auto tensor = TensorData::createND(npy_data.data, axes);
        return std::make_shared<TensorData>(std::move(tensor));
    }

    // 1D/2D tensors: first dimension is rows, optional second dimension is columns
    auto const num_rows = full_shape[0];
    std::size_t const num_cols = (full_shape.size() == 2) ? full_shape[1] : 1;

    // Check for a rows sidecar file
    auto const sidecar = rowsSidecarPath(filepath);
    if (std::filesystem::exists(sidecar)) {
        auto rows_npy = npy::read_npy<int64_t>(sidecar.string());

        if (rows_npy.shape.size() == 2 && rows_npy.shape[1] == 2) {
            // Interval: Nx2 array of [start, end]
            std::vector<TimeFrameInterval> intervals;
            intervals.reserve(num_rows);
            for (std::size_t r = 0; r < num_rows; ++r) {
                auto const start = rows_npy.data[r * 2];
                auto const end = rows_npy.data[r * 2 + 1];
                intervals.push_back({TimeFrameIndex{start}, TimeFrameIndex{end}});
            }
            auto tensor = TensorData::createFromIntervals(
                    npy_data.data, num_rows, num_cols,
                    std::move(intervals), nullptr, {});
            return std::make_shared<TensorData>(std::move(tensor));
        }

        if (rows_npy.shape.size() == 2 && rows_npy.shape[1] == 1) {
            // EntityId: Nx1 array of uint64/int64 EntityIds
            std::vector<EntityId> entity_ids;
            entity_ids.reserve(num_rows);
            for (std::size_t r = 0; r < num_rows && r < rows_npy.data.size(); ++r) {
                entity_ids.emplace_back(static_cast<std::uint64_t>(rows_npy.data[r]));
            }
            auto tensor = TensorData::createFromEntityIds(
                    npy_data.data, num_rows, num_cols,
                    std::move(entity_ids), nullptr, {});
            return std::make_shared<TensorData>(std::move(tensor));
        }

        // 1D array: TimeFrameIndex values
        if (rows_npy.shape.size() == 1) {
            // Check if it's just sequential 0..N-1 (ordinal)
            bool is_ordinal = true;
            for (std::size_t i = 0; i < num_rows && i < rows_npy.data.size(); ++i) {
                if (std::cmp_not_equal(rows_npy.data[i], i)) {
                    is_ordinal = false;
                    break;
                }
            }

            if (!is_ordinal) {
                // Non-trivial time indices
                std::vector<TimeFrameIndex> time_indices;
                time_indices.reserve(num_rows);
                for (std::size_t i = 0; i < num_rows && i < rows_npy.data.size(); ++i) {
                    time_indices.emplace_back(rows_npy.data[i]);
                }
                auto time_storage = TimeIndexStorageFactory::createFromTimeIndices(time_indices);
                auto tensor = TensorData::createTimeSeries2D(
                        npy_data.data, num_rows, num_cols,
                        std::move(time_storage), nullptr, {});
                return std::make_shared<TensorData>(std::move(tensor));
            }
        }
    }

    // Fallback when no sidecar (or ordinal sidecar): honor format.row_type
    switch (format.row_type) {
        case NpyRowType::time: {
            auto time_storage = TimeIndexStorageFactory::createDenseFromZero(num_rows);
            auto tensor = TensorData::createTimeSeries2D(
                    npy_data.data, num_rows, num_cols,
                    std::move(time_storage), nullptr, {});
            return std::make_shared<TensorData>(std::move(tensor));
        }
        case NpyRowType::ordinal: {
            auto tensor = TensorData::createOrdinal2D(
                    npy_data.data,
                    num_rows,
                    num_cols,
                    {});
            return std::make_shared<TensorData>(std::move(tensor));
        }
    }

    throw std::runtime_error("Unsupported NpyRowType in .npy loader: " + filepath);
}

bool save(std::string const & filepath,
          TensorData const * tensor,
          NpyTensorSaveFormat const & /*format*/) {
    assert(tensor && "save: tensor must not be null");
    if (tensor == nullptr) {
        return false;
    }

    auto const shape = tensor->shape();
    std::size_t total_elements = 0;
    if (!computeTotalElements(shape, total_elements)) {
        std::cerr << "Failed to save tensor to " << filepath
                  << ": empty, zero-sized, or overflowing shape" << std::endl;
        return false;
    }

    std::filesystem::path const target_path(filepath);

    auto flat_data = extractRowMajorData(*tensor, shape, total_elements);

    npy::npy_data<float> npy_out;
    npy_out.data = std::move(flat_data);
    npy_out.shape.reserve(shape.size());
    for (auto const dim: shape) {
        npy_out.shape.push_back(static_cast<unsigned long>(dim));
    }
    npy_out.fortran_order = false;

    try {
        npy::write_npy(target_path.string(), npy_out);
    } catch (std::exception const & e) {
        std::cerr << "Failed to save tensor to " << target_path << ": " << e.what() << std::endl;
        return false;
    }

    // Write companion rows sidecar for 1D/2D tensors (and non-ordinal higher-rank tensors if any).
    // Rank >= 3 ordinal cubes carry all shape information in the .npy header alone.
    auto const & rows = tensor->rows();
    if (shape.size() >= 3 && rows.type() == RowType::Ordinal) {
        std::cout << "Successfully saved " << shape.size() << "D tensor data to "
                  << target_path << std::endl;
        return true;
    }

    auto const num_rows = shape[0];
    auto const sidecar = rowsSidecarPath(target_path);

    try {
        switch (rows.type()) {
            case RowType::Ordinal: {
                // 1D int64 array: [0, 1, ..., N-1]
                std::vector<int64_t> row_labels(num_rows);
                for (std::size_t i = 0; i < num_rows; ++i) {
                    row_labels[i] = static_cast<int64_t>(i);
                }
                npy::npy_data<int64_t> rows_out;
                rows_out.data = std::move(row_labels);
                rows_out.shape = {static_cast<unsigned long>(num_rows)};
                rows_out.fortran_order = false;
                npy::write_npy(sidecar.string(), rows_out);
                break;
            }
            case RowType::TimeFrameIndex: {
                // 1D int64 array of TimeFrameIndex values
                auto const & storage = rows.timeStorage();
                std::vector<int64_t> row_labels(num_rows);
                for (std::size_t i = 0; i < num_rows; ++i) {
                    row_labels[i] = storage.getTimeFrameIndexAt(i).getValue();
                }
                npy::npy_data<int64_t> rows_out;
                rows_out.data = std::move(row_labels);
                rows_out.shape = {static_cast<unsigned long>(num_rows)};
                rows_out.fortran_order = false;
                npy::write_npy(sidecar.string(), rows_out);
                break;
            }
            case RowType::Interval: {
                // 2D int64 array (N, 2) with [start, end] per row
                if (num_rows > std::numeric_limits<std::size_t>::max() / 2) {
                    throw std::overflow_error("Interval row count overflows allocation size");
                }
                auto intervals = rows.intervals();
                std::vector<int64_t> row_labels(num_rows * 2);
                for (std::size_t i = 0; i < num_rows; ++i) {
                    row_labels[i * 2] = intervals[i].start.getValue();
                    row_labels[i * 2 + 1] = intervals[i].end.getValue();
                }
                npy::npy_data<int64_t> rows_out;
                rows_out.data = std::move(row_labels);
                rows_out.shape = {static_cast<unsigned long>(num_rows), 2UL};
                rows_out.fortran_order = false;
                npy::write_npy(sidecar.string(), rows_out);
                break;
            }
            case RowType::EntityId: {
                // 2D int64 array (N, 1) storing raw 64-bit EntityIds
                auto const entity_ids = rows.entityIds();
                std::vector<int64_t> row_labels(num_rows);
                for (std::size_t i = 0; i < num_rows; ++i) {
                    row_labels[i] = static_cast<int64_t>(entity_ids[i].id);
                }
                npy::npy_data<int64_t> rows_out;
                rows_out.data = std::move(row_labels);
                rows_out.shape = {static_cast<unsigned long>(num_rows), 1UL};
                rows_out.fortran_order = false;
                npy::write_npy(sidecar.string(), rows_out);
                break;
            }
        }
    } catch (std::exception const & e) {
        std::cerr << "Failed to save rows sidecar to " << sidecar << ": " << e.what() << std::endl;
        // Data file was written successfully; sidecar failure is non-fatal
    }

    std::cout << "Successfully saved tensor data to " << target_path << std::endl;
    return true;
}
