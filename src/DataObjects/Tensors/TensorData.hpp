#ifndef TENSOR_DATA_V2_HPP
#define TENSOR_DATA_V2_HPP

/**
 * @file TensorData.hpp
 * @brief TensorData — unified N-dimensional tensor with named axes,
 *        multiple storage backends, view/lazy support, and DataTraits.
 
 * It wires together:
 * - DimensionDescriptor (named axes, shape, column names)
 * - RowDescriptor (time-indexed, interval, or ordinal rows)
 * - TensorStorageWrapper (Sean Parent type-erasure over storage backends)
 * - ObserverData (change propagation)
 * - DataTypeTraitsBase (compile-time container traits)
 *
 * ## Design Principles
 *
 * 1. **Float-only.** All elements are `float`.
 * 2. **Non-ragged.** All rows have the same number of columns.
 * 3. **Time is metadata.** The time axis lives in RowDescriptor + TimeFrame,
 *    not in the storage buffer.
 * 4. **Backend is a storage concern.** Armadillo (≤3D) and Dense (>3D) are
 *    always available. LibTorch is behind `#ifdef TENSOR_BACKEND_LIBTORCH`.
 * 5. **Views are immutable.** Mutation requires materialization.
 *
 * @note Owns N-dimensional float storage, named `DimensionDescriptor` axes, `RowDescriptor`,
 *       and `ContainerIdentity`; file I/O formats and cross-container orchestration reside in
 *       upper-tier libraries.
 */

#include "DimensionDescriptor.hpp"
#include "InvalidationWiringFn.hpp"
#include "RowDescriptor.hpp"
#include "storage/LazyColumnTensorStorage.hpp"
#include "storage/TensorStorageWrapper.hpp"

#include "Entity/ContainerIdentity.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace arma {
template<typename eT>
class Mat;
template<typename eT>
class Cube;
using fmat = Mat<float>;
using fcube = Cube<float>;
}// namespace arma

class TimeIndexStorage;
class TimeFrame;


/**
 * @brief Refactored N-dimensional tensor with named axes, multiple storage
 *        backends, and first-class DataManager integration.
 *
 * ## Quick Start
 *
 * @code
 * // 2D time-series matrix (e.g., spectrogram)
 * auto spec = TensorData::createTimeSeries2D(
 *     flat_magnitudes, num_time_bins, num_freq_bins,
 *     time_storage, time_frame,
 *     {"0-10 Hz", "10-20 Hz", "20-30 Hz"});
 *
 * auto band = spec.getColumn("10-20 Hz");
 *
 * // Direct Armadillo access for mlpack
 * arma::fmat const& m = spec.asArmadilloMatrix();
 * @endcode
 *
 * @see tensor_data_refactor_proposal.md for full design rationale
 */
class TensorData : public ObserverData {
public:
    // ========== DataTraits ==========

    /**
     * @brief Traits for generic trait-based dispatch in transforms v2
     */
    struct DataTraits : Neuralyzer::TypeTraits::DataTypeTraitsBase<TensorData, float> {
        static constexpr std::string_view type_name{"TensorData"};
        static constexpr DM_DataType dm_data_type = DM_DataType::Tensor;
        static constexpr bool is_ragged = false;
        static constexpr bool is_temporal = true;
        /// Must stay false: RowType::EntityId rows hold non-owning foreign-key EntityIds
        /// (never registered, rebound, or tombstoned by TensorData).
        static constexpr bool has_entity_ids = false;
        static constexpr bool is_spatial = false;
    };

    // ========== Construction ==========

    /**
     * @brief Default constructor — empty tensor (no storage, ordinal 0 rows)
     */
    TensorData();

    /**
     * @brief Destructor (non-trivial due to shared_ptr members)
     */
    ~TensorData();

    /// Copy
    TensorData(TensorData const & other);
    TensorData & operator=(TensorData const & other);

    /// Move
    TensorData(TensorData && other) noexcept;
    TensorData & operator=(TensorData && other) noexcept;

    // ========== Named Constructors (Factory Methods) ==========

    /**
     * @brief Create a 2D time-series tensor (rows = time, columns = features)
     *
     * Uses ArmadilloTensorStorage internally. Axes named "time" and "channel".
     *
     * @param data Flat row-major data (size must == num_rows * num_cols)
     * @param num_rows Number of rows (time points)
     * @param num_cols Number of columns (features / frequency bins / channels)
     * @param time_storage TimeIndexStorage mapping row indices to TimeFrameIndex
     * @param time_frame Shared TimeFrame for absolute time reference (may be nullptr;
     *        DataManager assigns the correct TimeFrame when registered)
     * @param column_names Optional column labels (size must match num_cols if provided)
     *
     * @pre time_storage != nullptr (enforcement: exception)
     * @pre time_storage->size() == num_rows (enforcement: exception)
     * @pre data.size() == num_rows * num_cols (enforcement: exception)
     * @pre column_names.empty() || column_names.size() == num_cols (enforcement: exception)
     * @pre num_rows * num_cols does not overflow std::size_t (enforcement: none) [LOW]
     *
     * @throws std::invalid_argument on size mismatches or null time_storage
     */
    [[nodiscard]] static TensorData createTimeSeries2D(
            std::vector<float> const & data,
            std::size_t num_rows,
            std::size_t num_cols,
            std::shared_ptr<TimeIndexStorage> time_storage,
            std::shared_ptr<TimeFrame> time_frame,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D time-series tensor from a pre-built Armadillo matrix
     *
     * Zero-copy variant: the matrix is moved directly into ArmadilloTensorStorage,
     * avoiding row-major → column-major conversion overhead.
     * Axes named "time" and "channel".
     *
     * @param matrix Armadillo float matrix (moved into storage)
     * @param time_storage TimeIndexStorage mapping row indices to TimeFrameIndex
     * @param time_frame Shared TimeFrame for absolute time reference (may be nullptr)
     * @param column_names Optional column labels
     *
     * @pre time_storage != nullptr (enforcement: exception)
     * @pre time_storage->size() == matrix.n_rows (enforcement: exception)
     * @pre matrix.n_rows > 0 && matrix.n_cols > 0 (enforcement: exception)
     * @pre column_names.empty() || column_names.size() == matrix.n_cols (enforcement: exception)
     */
    [[nodiscard]] static TensorData createTimeSeries2D(
            arma::fmat matrix,
            std::shared_ptr<TimeIndexStorage> time_storage,
            std::shared_ptr<TimeFrame> time_frame,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D time-series tensor from a custom storage backend.
     *
     * Enables non-Armadillo backends (e.g., MmapTensorStorage) to be used
     * as TensorData with time-indexed rows.
     *
     * @param storage Type-erased storage wrapper (must report 2D shape).
     * @param time_storage Dense time index storage (size must match storage rows).
     * @param time_frame Shared TimeFrame for time reference (may be nullptr;
     *        DataManager assigns the correct TimeFrame when registered).
     * @param column_names Optional column labels.
     *
     * @pre time_storage != nullptr (enforcement: exception)
     * @pre time_storage->size() == storage.shape()[0] (enforcement: exception)
     * @pre storage.shape().size() == 2 (enforcement: exception)
     */
    [[nodiscard]] static TensorData createTimeSeries2DFromStorage(
            TensorStorageWrapper storage,
            std::shared_ptr<TimeIndexStorage> time_storage,
            std::shared_ptr<TimeFrame> time_frame,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with interval-based rows
     *
     * Each row corresponds to an interval (e.g., trial). Uses ArmadilloTensorStorage.
     *
     * @param data Flat row-major data (size must == num_rows * num_cols)
     * @param num_rows Number of rows (intervals)
     * @param num_cols Number of columns
     * @param intervals One TimeFrameInterval per row
     * @param time_frame Shared TimeFrame for time reference (may be nullptr;
     *        DataManager assigns the correct TimeFrame when registered)
     * @param column_names Optional column labels
     *
     * @pre intervals.size() == num_rows (enforcement: exception)
     * @pre data.size() == num_rows * num_cols (enforcement: exception)
     * @pre column_names.empty() || column_names.size() == num_cols (enforcement: exception)
     * @pre num_rows * num_cols does not overflow std::size_t (enforcement: none) [LOW]
     *
     * @throws std::invalid_argument on size mismatches
     */
    [[nodiscard]] static TensorData createFromIntervals(
            std::vector<float> const & data,
            std::size_t num_rows,
            std::size_t num_cols,
            std::vector<TimeFrameInterval> intervals,
            std::shared_ptr<TimeFrame> time_frame,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with interval-based rows from an Armadillo matrix
     *
     * Zero-copy variant: the matrix is moved directly into ArmadilloTensorStorage,
     * avoiding row-major to column-major conversion overhead.
     *
     * @param matrix Armadillo float matrix (moved into storage)
     * @param intervals One TimeFrameInterval per row
     * @param time_frame Shared TimeFrame for time reference (may be nullptr)
     * @param column_names Optional column labels
     *
     * @pre intervals.size() == matrix.n_rows (enforcement: exception)
     * @pre matrix.n_rows > 0 && matrix.n_cols > 0 (enforcement: exception)
     * @pre column_names.empty() || column_names.size() == matrix.n_cols (enforcement: exception)
     *
     * @throws std::invalid_argument on size mismatches
     */
    [[nodiscard]] static TensorData createFromIntervals(
            arma::fmat matrix,
            std::vector<TimeFrameInterval> intervals,
            std::shared_ptr<TimeFrame> time_frame,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with interval-based rows from a custom storage backend
     *
     * Enables non-Armadillo backends (for example LibTorchTensorStorage) to be
     * used while preserving interval row semantics.
     *
     * @param storage Type-erased storage wrapper (must report 2D shape).
     * @param intervals One TimeFrameInterval per row.
     * @param time_frame Shared TimeFrame for time reference (may be nullptr).
     * @param column_names Optional column labels.
     *
     * @pre storage.shape().size() == 2 (enforcement: exception)
     * @pre intervals.size() == storage.shape()[0] (enforcement: exception)
     */
    [[nodiscard]] static TensorData createFromIntervalsFromStorage(
            TensorStorageWrapper storage,
            std::vector<TimeFrameInterval> intervals,
            std::shared_ptr<TimeFrame> time_frame,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with non-owning foreign-key EntityId rows (shared storage)
     *
     * Each row references a foreign-key `EntityId` (discrete element or `ContainerEntity`)
     * without transferring ownership. Uses ArmadilloTensorStorage.
     *
     * @param data Flat row-major data (size must == num_rows * num_cols)
     * @param num_rows Number of rows
     * @param num_cols Number of columns
     * @param entity_ids Shared immutable vector of EntityIds (size must == num_rows)
     * @param time_frame Optional TimeFrame metadata (may be nullptr)
     * @param column_names Optional column labels
     *
     * @pre entity_ids != nullptr && entity_ids->size() == num_rows (enforcement: exception)
     * @pre data.size() == num_rows * num_cols (enforcement: exception)
     */
    [[nodiscard]] static TensorData createFromEntityIds(
            std::vector<float> const & data,
            std::size_t num_rows,
            std::size_t num_cols,
            std::shared_ptr<std::vector<EntityId> const> entity_ids,
            std::shared_ptr<TimeFrame> time_frame = nullptr,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with non-owning foreign-key EntityId rows (owned vector)
     */
    [[nodiscard]] static TensorData createFromEntityIds(
            std::vector<float> const & data,
            std::size_t num_rows,
            std::size_t num_cols,
            std::vector<EntityId> entity_ids,
            std::shared_ptr<TimeFrame> time_frame = nullptr,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with non-owning foreign-key EntityId rows from an Armadillo matrix (zero-copy)
     */
    [[nodiscard]] static TensorData createFromEntityIds(
            arma::fmat matrix,
            std::shared_ptr<std::vector<EntityId> const> entity_ids,
            std::shared_ptr<TimeFrame> time_frame = nullptr,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with non-owning foreign-key EntityId rows from an Armadillo matrix
     */
    [[nodiscard]] static TensorData createFromEntityIds(
            arma::fmat matrix,
            std::vector<EntityId> entity_ids,
            std::shared_ptr<TimeFrame> time_frame = nullptr,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with non-owning foreign-key EntityId rows from a custom storage backend
     */
    [[nodiscard]] static TensorData createFromEntityIdsFromStorage(
            TensorStorageWrapper storage,
            std::shared_ptr<std::vector<EntityId> const> entity_ids,
            std::shared_ptr<TimeFrame> time_frame = nullptr,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor preserving an arbitrary RowDescriptor (`TimeFrameIndex`, `Interval`, `Ordinal`, `EntityId`)
     *
     * Eliminates per-transform `switch (row_desc.type())` boilerplate while preserving
     * O(1) zero-copy `timeStoragePtr()` and `entityIdsPtr()` sharing.
     *
     * @pre rows.count() == num_rows (enforcement: exception)
     */
    [[nodiscard]] static TensorData create2D(
            std::vector<float> const & data,
            std::size_t num_rows,
            std::size_t num_cols,
            RowDescriptor rows,
            std::vector<std::string> column_names = {},
            std::shared_ptr<TimeFrame> fallback_time_frame = nullptr);

    /**
     * @brief Create a 2D tensor from an Armadillo matrix preserving an arbitrary RowDescriptor (zero-copy)
     *
     * @pre rows.count() == matrix.n_rows (enforcement: exception)
     */
    [[nodiscard]] static TensorData create2D(
            arma::fmat matrix,
            RowDescriptor rows,
            std::vector<std::string> column_names = {},
            std::shared_ptr<TimeFrame> fallback_time_frame = nullptr);

    /**
     * @brief Create a 2D tensor from a custom storage backend preserving an arbitrary RowDescriptor
     *
     * @pre storage.shape().size() == 2 && rows.count() == storage.shape()[0] (enforcement: exception)
     */
    [[nodiscard]] static TensorData create2DFromStorage(
            TensorStorageWrapper storage,
            RowDescriptor rows,
            std::vector<std::string> column_names = {},
            std::shared_ptr<TimeFrame> fallback_time_frame = nullptr);

    /**
     * @brief Create an N-dimensional tensor from flat data and axis descriptors
     *
     * Uses ArmadilloTensorStorage for ≤3D, DenseTensorStorage for >3D.
     * Row descriptor is Ordinal (no time semantics).
     *
     * @param data Flat row-major data
     * @param axes Ordered axis descriptors (outermost first)
     *
     * @pre !axes.empty() (enforcement: exception)
     * @pre data.size() == product of all ax.size in axes (enforcement: exception)
     * @pre product of all ax.size does not overflow std::size_t (enforcement: none) [LOW]
     *
     * @throws std::invalid_argument if data size doesn't match total elements
     */
    [[nodiscard]] static TensorData createND(
            std::vector<float> const & data,
            std::vector<AxisDescriptor> const & axes);

    /**
     * @brief Create a 2D tensor from an Armadillo matrix (zero-copy)
     *
     * Column names are optional. Row descriptor is Ordinal.
     *
     * @param matrix Armadillo float matrix (moved into storage)
     * @param column_names Optional column labels
     *
     * @pre matrix.n_rows > 0 && matrix.n_cols > 0 (enforcement: exception)
     * @pre column_names.empty() || column_names.size() == matrix.n_cols (enforcement: exception)
     */
    [[nodiscard]] static TensorData createFromArmadillo(
            arma::fmat matrix,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 3D tensor from an Armadillo cube (zero-copy)
     *
     * @param cube Armadillo float cube (moved into storage)
     * @param axes Optional axis descriptors; if empty, defaults to
     *        {"dim0", nslices}, {"dim1", nrows}, {"dim2", ncols}
     *
     * @pre cube.n_slices > 0 && cube.n_rows > 0 && cube.n_cols > 0 (enforcement: exception)
     * @pre axes.empty() || axes.size() == 3 (enforcement: none) [IMPORTANT]
     * @pre If !axes.empty(): axes[0].size == cube.n_slices, axes[1].size == cube.n_rows,
     *      axes[2].size == cube.n_cols — mismatched sizes will make dims.shape() lie
     *      silently (enforcement: none) [IMPORTANT]
     * @pre No zero-size axes and no duplicate axis names in provided axes
     *      (enforcement: exception)
     */
    [[nodiscard]] static TensorData createFromArmadillo(
            arma::fcube cube,
            std::vector<AxisDescriptor> axes = {});

    /**
     * @brief Create a 2D ordinal tensor from flat data
     *
     * Convenience for matrices without time semantics.
     * Uses ArmadilloTensorStorage.
     *
     * @param data Flat row-major data
     * @param num_rows Number of rows
     * @param num_cols Number of columns
     * @param column_names Optional column labels
     */
    [[nodiscard]] static TensorData createOrdinal2D(
            std::vector<float> const & data,
            std::size_t num_rows,
            std::size_t num_cols,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D ordinal tensor from a custom storage backend
     *
     * Enables non-Armadillo backends (for example LibTorchTensorStorage) to be
     * wrapped as ordinal TensorData without materializing to Armadillo first.
     *
     * @param storage Type-erased storage wrapper (must report 2D shape).
     * @param time_frame Optional TimeFrame metadata to preserve.
     * @param column_names Optional column labels.
     *
     * @pre storage.shape().size() == 2 (enforcement: exception)
     */
    [[nodiscard]] static TensorData createOrdinal2DFromStorage(
            TensorStorageWrapper storage,
            std::shared_ptr<TimeFrame> time_frame = nullptr,
            std::vector<std::string> column_names = {});

    /**
     * @brief Create a 2D tensor with lazily-computed columns
     *
     * Each column is backed by a type-erased provider function that computes
     * the column data on demand. Results are cached per-column and can be
     * invalidated to trigger recomputation.
     *
     * Column names are taken from the ColumnSource::name fields.
     * Row semantics are specified by the RowDescriptor.
     *
     * @param num_rows Number of rows (each provider must return this many floats)
     * @param columns Column sources (name + provider); must not be empty
     * @param rows Row descriptor (ordinal, time-indexed, or interval)
     * @param wiring Optional callback for observer invalidation wiring;
     *               called once after construction with references to the
     *               LazyColumnTensorStorage and TensorData
     * @throws std::invalid_argument if num_rows == 0 or columns is empty
     */
    [[nodiscard]] static TensorData createFromLazyColumns(
            std::size_t num_rows,
            std::vector<ColumnSource> columns,
            RowDescriptor rows,
            InvalidationWiringFn const & wiring = {});

    /**
     * @brief Obtain (creating if needed) the move- and destruction-safe observer relay
     *        for a lazy-column `TensorData`.
     *
     * Returns `nullptr` if this tensor is not currently backed by `LazyColumnTensorStorage`.
     */
    [[nodiscard]] std::shared_ptr<LazyInvalidationRelay> ensureLazyInvalidationRelay();

    // ========== Dimension Queries ==========

    /**
     * @brief Get the full dimension descriptor
     */
    [[nodiscard]] DimensionDescriptor const & dimensions() const noexcept;

    /**
     * @brief Number of dimensions (axes)
     */
    [[nodiscard]] std::size_t ndim() const noexcept;

    /**
     * @brief Shape as a vector of sizes (one per axis)
     */
    [[nodiscard]] std::vector<std::size_t> shape() const;

    // ========== Row Queries ==========

    /**
     * @brief Get the row descriptor
     */
    [[nodiscard]] RowDescriptor const & rows() const noexcept;

    /**
     * @brief Get the row type (TimeFrameIndex, Interval, or Ordinal)
     */
    [[nodiscard]] RowType rowType() const noexcept;

    /**
     * @brief Number of rows (axis 0 size, or RowDescriptor::count() for ordinal)
     */
    [[nodiscard]] std::size_t numRows() const noexcept;

    // ========== Column/Channel Access ==========

    /**
     * @brief Whether this tensor has named columns
     */
    [[nodiscard]] bool hasNamedColumns() const noexcept;

    /**
     * @brief Get the column names (empty if not set)
     */
    [[nodiscard]] std::vector<std::string> const & columnNames() const noexcept;

    /**
     * @brief Number of columns (last axis size for ≥2D, 1 for 1D, 0 for scalar)
     */
    [[nodiscard]] std::size_t numColumns() const noexcept;

    /**
     * @brief Get column data by index
     *
     * Returns a vector of float values for all rows at the given column.
     *
     * @param index Column index (0-based)
     * @throws std::out_of_range if index >= numColumns()
     * @perf_role TensorData::steady_query
     * @perf_time N
     * @perf_alloc linear_bytes
     */
    [[nodiscard]] std::vector<float> getColumn(std::size_t index) const;

    /**
     * @brief Get column data by name
     *
     * @param name Column name (must match one set via setColumnNames / factory)
     * @throws std::invalid_argument if name not found or no named columns
     */
    [[nodiscard]] std::vector<float> getColumn(std::string_view name) const;

    // ========== Element Access ==========

    /**
     * @brief Get a single element by multi-dimensional index
     *
     * @param indices One index per dimension
     * @throws std::out_of_range / std::invalid_argument on index errors
     */
    [[nodiscard]] float at(std::span<std::size_t const> indices) const;

    /**
     * @brief Get an entire row as a flat vector (all columns for that row)
     *
     * For a 2D tensor with shape [R, C], returns C floats.
     * For a 3D tensor with shape [D0, D1, D2], returns D1*D2 floats.
     *
     * @param index Row index (axis 0)
     * @throws std::out_of_range if index >= axis(0).size
     */
    [[nodiscard]] std::vector<float> row(std::size_t index) const;

    /**
     * @brief Fast-path flat data access (contiguous storage only)
     *
     * @throws std::runtime_error if storage is not contiguous
     * @note Layout depends on the backend — Armadillo is column-major,
     *       Dense is row-major. For guaranteed row-major, use materializeFlat().
     */
    [[nodiscard]] std::span<float const> flatData() const;

    /**
     * @brief Materialize all data as a row-major flat vector (always works)
     *
     * If storage is already contiguous and row-major, returns a copy of flatData().
     * Otherwise, reconstructs row-major order from element access.
     */
    [[nodiscard]] std::vector<float> materializeFlat() const;

    // ========== Backend Conversion ==========

    /**
     * @brief Materialize the tensor into owned storage
     *
     * If the tensor is already backed by owned storage (Armadillo or Dense),
     * returns a copy. If backed by a View or Lazy storage, computes and
     * returns a new TensorData with materialized data.
     *
     * Uses ArmadilloTensorStorage for ≤3D, DenseTensorStorage for >3D.
     */
    [[nodiscard]] TensorData materialize() const;

    /**
     * @brief Convert to Armadillo-backed tensor (must be ≤3D)
     *
     * If already Armadillo-backed, returns a shallow copy (shared storage).
     * Otherwise, materializes into a new ArmadilloTensorStorage.
     *
     * @throws std::logic_error if ndim() > 3
     */
    [[nodiscard]] TensorData toArmadillo() const;

    /**
     * @brief Direct access to the underlying Armadillo matrix (2D only)
     *
     * @throws std::logic_error if not 2D or not Armadillo-backed
     */
    [[nodiscard]] arma::fmat const & asArmadilloMatrix() const;

    /**
     * @brief Direct access to the underlying Armadillo cube (3D only)
     *
     * @throws std::logic_error if not 3D or not Armadillo-backed
     */
    [[nodiscard]] arma::fcube const & asArmadilloCube() const;

#ifdef TENSOR_BACKEND_LIBTORCH
    /**
     * @brief Convert to LibTorch-backed tensor
     *
     * If already LibTorch-backed, returns a shallow copy.
     * Otherwise, materializes flat data and wraps in at::Tensor.
     */
    [[nodiscard]] TensorData toLibTorch() const;

    /**
     * @brief Convert to LibTorch-backed tensor without making contiguous.
     *
     * For Armadillo 2D storage, returns a non-contiguous tensor with
     * column-major strides that shares the Armadillo buffer (the returned
     * TensorData keeps the source alive via its storage).  Callers that
     * will immediately upload to GPU should prefer this over toLibTorch()
     * because `.to(device).contiguous()` performs the transpose on GPU
     * memory bandwidth instead of CPU.
     *
     * Falls back to toLibTorch() for 1D, 3D, or non-Armadillo storage.
     *
     * @pre storage is valid
     */
    [[nodiscard]] TensorData toLibTorchStrided() const;

#endif// TENSOR_BACKEND_LIBTORCH


    // ========== Mutation ==========

    /**
     * @brief Replace all data with new flat data and shape
     *
     * Creates new owned storage (Armadillo ≤3D, Dense >3D).
     * Notifies observers.
     *
     * @param data New flat row-major data
     * @param new_shape New shape
     * @throws std::invalid_argument on size mismatch
     */
    void setData(std::vector<float> const & data,
                 std::vector<std::size_t> const & new_shape);

    /**
     * @brief Replace all data with new flat data and shape (move overload)
     */
    void setData(std::vector<float> && data,
                 std::vector<std::size_t> const & new_shape);

    // ========== Column Mutation (LazyColumnTensorStorage only) ==========

    /**
     * @brief Append a new lazy column
     *
     * Adds a column to the end of the tensor. Only valid when the underlying
     * storage is `LazyColumnTensorStorage`. Updates the dimension descriptor
     * (axis size + column names) and notifies observers.
     *
     * @param name Column name
     * @param provider Provider function that returns `numRows()` floats
     * @return The index of the newly appended column
     * @throws std::logic_error if the storage is not LazyColumnTensorStorage
     * @throws std::invalid_argument if provider is null
     */
    std::size_t appendColumn(std::string name, ColumnProviderFn provider);

    /**
     * @brief Remove a column by index
     *
     * Removes the column at the given index. Only valid when the underlying
     * storage is `LazyColumnTensorStorage`. The tensor must have more than
     * one column. Updates the dimension descriptor and notifies observers.
     *
     * @param col Column index to remove
     * @throws std::logic_error if the storage is not LazyColumnTensorStorage
     * @throws std::out_of_range if col >= numColumns()
     * @throws std::logic_error if removing the column would leave zero columns
     */
    void removeColumn(std::size_t col);

    // ========== Row Mutation ==========

    /**
     * @brief Append a row to the end of the tensor
     *
     * Works for 2D tensors backed by ArmadilloTensorStorage or DenseTensorStorage
     * with Ordinal or Interval row semantics.
     *
     * For Ordinal rows, the ordinal count is incremented.
     * For Interval rows, the provided interval is appended to the row descriptor.
     * TimeFrameIndex rows are not supported (time index storage is immutable).
     *
     * Updates the dimension descriptor (axis 0 size) and notifies observers.
     *
     * @note Copy-on-Write: if storage is shared with any live view (e.g.,
     *       TensorColumnAnalogStorage or a shallow copy from toArmadillo()), storage
     *       detaches into an exclusive copy before mutating so live views remain
     *       immutable snapshots.
     *
     * @param row_data Values for the new row (size must equal numColumns())
     * @throws std::logic_error if the tensor is not 2D, is backed by an
     *         unsupported storage type, or has TimeFrameIndex rows
     * @throws std::invalid_argument if row_data.size() != numColumns()
     */
    void appendRow(std::span<float const> row_data);

    /**
     * @brief Append a row with an associated interval
     *
     * Convenience overload for tensors with Interval row semantics.
     *
     * @param row_data Values for the new row
     * @param interval Time interval for the new row
     * @throws std::logic_error if rowType() != RowType::Interval, or
     *         storage is unsupported
     * @throws std::invalid_argument if row_data.size() != numColumns()
     */
    void appendRow(std::span<float const> row_data, TimeFrameInterval interval);

    /**
     * @brief Append a row with an associated foreign-key EntityId
     *
     * Convenience overload for tensors with EntityId row semantics (Copy-on-Write).
     *
     * @param row_data Values for the new row
     * @param entity_id Non-owning foreign-key EntityId for the new row
     * @throws std::logic_error if rowType() != RowType::EntityId, or storage is unsupported
     * @throws std::invalid_argument if row_data.size() != numColumns()
     */
    void appendRow(std::span<float const> row_data, EntityId entity_id);

    /**
     * @brief Insert a row at a specific position
     *
     * Same storage and row-type constraints as appendRow(). Existing rows
     * at and after the insertion point are shifted down.
     *
     * @param index Position to insert before (0-based; numRows() appends)
     * @param row_data Values for the new row
     * @throws std::logic_error if unsupported storage or TimeFrameIndex rows
     * @throws std::out_of_range if index > numRows()
     * @throws std::invalid_argument if row_data.size() != numColumns()
     */
    void insertRow(std::size_t index, std::span<float const> row_data);

    /**
     * @brief Insert a row with an associated interval
     *
     * Convenience overload for tensors with Interval row semantics.
     *
     * @param index Position to insert before
     * @param row_data Values for the new row
     * @param interval Time interval for the new row
     * @throws std::logic_error if rowType() != RowType::Interval, or
     *         storage is unsupported
     * @throws std::out_of_range if index > numRows()
     * @throws std::invalid_argument if row_data.size() != numColumns()
     */
    void insertRow(std::size_t index, std::span<float const> row_data,
                   TimeFrameInterval interval);

    /**
     * @brief Insert a row with an associated foreign-key EntityId
     *
     * Convenience overload for tensors with EntityId row semantics (Copy-on-Write).
     *
     * @param index Position to insert before
     * @param row_data Values for the new row
     * @param entity_id Non-owning foreign-key EntityId for the new row
     * @throws std::logic_error if rowType() != RowType::EntityId, or storage is unsupported
     * @throws std::out_of_range if index > numRows()
     * @throws std::invalid_argument if row_data.size() != numColumns()
     */
    void insertRow(std::size_t index, std::span<float const> row_data,
                   EntityId entity_id);

    /**
     * @brief Overwrite an existing row's data in-place
     *
     * Works for 2D tensors backed by ArmadilloTensorStorage or DenseTensorStorage.
     * The row must already exist. Row descriptor and dimension metadata are unchanged.
     * Notifies observers.
     *
     * @note Copy-on-Write: if storage is shared with any live view (e.g.,
     *       TensorColumnAnalogStorage or a shallow copy from toArmadillo()), storage
     *       clones once into an exclusive copy so live views stay immutable snapshots;
     *       subsequent setRow() calls mutate in place with zero allocations.
     *
     * @param index Row index to overwrite (0-based)
     * @param row_data New values for the row (size must equal numColumns())
     * @throws std::logic_error if the tensor is not 2D or has unsupported storage
     * @throws std::out_of_range if index >= numRows()
     * @throws std::invalid_argument if row_data.size() != numColumns()
     */
    void setRow(std::size_t index, std::span<float const> row_data);

    /**
     * @brief Upsert rows keyed by TimeFrameIndex
     *
     * Merges the given frame→row-data pairs into this tensor. For each pair:
     * - If a row for that frame already exists, its data is overwritten.
     * - If no row exists for that frame, a new row is inserted in sorted order.
     *
     * After the operation, the tensor's rows are sorted by TimeFrameIndex and
     * backed by a fresh TimeIndexStorage. The tensor must be 2D and backed by
     * ArmadilloTensorStorage or DenseTensorStorage. If the tensor is empty
     * (no storage), it is initialized from the provided rows.
     *
     * @param frame_rows Pairs of (frame_index, row_data); row_data sizes must
     *        all equal numColumns() (or each other for empty tensors)
     * @param time_frame Shared TimeFrame for the resulting time-indexed rows
     * @pre All row_data vectors must have the same size
     * @throws std::invalid_argument if frame_rows is empty, row sizes are
     *         inconsistent, or time_frame is null
     * @throws std::logic_error if the tensor is non-empty and not 2D, or has
     *         unsupported storage
     * @perf_role TensorData::monotonic_append
     * @perf_time N
     * @perf_alloc linear_bytes
     */
    void upsertRows(std::vector<std::pair<int, std::vector<float>>> const & frame_rows,
                    std::shared_ptr<TimeFrame> time_frame);

    // ========== Storage Access ==========

    /**
     * @brief Get the underlying storage wrapper (for advanced backend access)
     */
    [[nodiscard]] TensorStorageWrapper const & storage() const noexcept;

    /**
     * @brief Whether the underlying storage is contiguous in memory
     */
    [[nodiscard]] bool isContiguous() const noexcept;

    /**
     * @brief Whether this tensor has valid (non-empty) storage
     */
    [[nodiscard]] bool isEmpty() const noexcept;

    /**
     * @brief Whether the underlying storage is currently shared with any view or shallow copy
     */
    [[nodiscard]] bool isStorageShared() const noexcept { return _storage.isShared(); }

    /**
     * @brief Monotonically increasing 1-based mutation version counter
     *
     * Increments on every data/structure mutation (`setData`, `appendColumn`, `removeColumn`,
     * `appendRow`, `insertRow`, `setRow`, `upsertRows`, `setColumnNames`). Starts at 1 for newly
     * constructed tensors (`0` is reserved for invalid/uninitialized version slots). Consumers
     * holding views or derived caches can compare `cached_version != version()` in O(1) to detect
     * whether a refresh is needed.
     */
    [[nodiscard]] std::uint32_t version() const noexcept { return _identity.edit_version; }

    /**
     * @brief Return the `ContainerEntity` ID assigned to this tensor (`EntityId{0}` if unbound).
     */
    [[nodiscard]] EntityId containerId() const noexcept { return _identity.container_id; }

    /**
     * @brief Access the embedded `ContainerIdentity` for this tensor.
     */
    [[nodiscard]] ContainerIdentity const & containerIdentity() const noexcept { return _identity; }

    /**
     * @brief Bind this tensor to a `ContainerEntity` slot in `EntityRegistry`.
     */
    void bindContainerIdentity(std::shared_ptr<EntityRegistry> const & registry,
                               EntityId container_id,
                               std::uint32_t synced_version = 0U) noexcept;

    /**
     * @brief Allocate or reuse a single unbound preview `ContainerEntity` (`key == ""`)
     *        for interactive widget previews, automatically cleaned up on destruction if unsaved.
     */
    [[nodiscard]] EntityId bindDetachedPreview(
            std::shared_ptr<EntityRegistry> const & registry,
            EntityId clock_entity_id = EntityId{0});

    // ========== TimeFrame ==========

    /**
     * @brief Set the time frame for this tensor
     *
     * This is set automatically by factory methods that take a TimeFrame.
     * Can also be set manually for ordinal tensors that later gain time semantics.
     * When `rowType()` is `TimeFrameIndex` or `Interval` and `rows().timeFrame()` is
     * currently null, the row descriptor's time frame is populated with @p tf as well;
     * an existing non-null row-axis time frame is preserved.
     */
    void setTimeFrame(std::shared_ptr<TimeFrame> tf);

    /**
     * @brief Replace `rows().timeFrame()` when it currently points to @p expected_old
     *
     * Repoints a non-ordinal row descriptor's `TimeFrame` reference when an existing
     * `TimeFrame` object is replaced or rebound, while preserving distinct row-axis
     * clocks that do not match @p expected_old. Invalidates any cached lazy columns
     * when the row-axis `TimeFrame` pointer changes.
     *
     * @param expected_old Existing `TimeFrame` pointer to match against `rows().timeFrame()`
     * @param new_tf Replacement `TimeFrame` pointer
     * @return true if `rows().timeFrame()` matched @p expected_old and was updated to a different pointer
     */
    bool replaceRowTimeFrame(
            std::shared_ptr<TimeFrame> const & expected_old,
            std::shared_ptr<TimeFrame> new_tf);

    /**
     * @brief Get the time frame (may be nullptr for ordinal tensors)
     */
    [[nodiscard]] std::shared_ptr<TimeFrame> getTimeFrame() const noexcept;

    /**
     * @brief Return the inclusive `[min, max]` storage `TimeFrameIndex` bounds from `rows()`,
     *        or `std::nullopt` when empty or when `rowType()` is `Ordinal` or `EntityId`.
     */
    [[nodiscard]] std::optional<TimeFrameInterval> storageTimeBounds() const;

    // ========== Column Names Mutation ==========

    /**
     * @brief Set or replace column names
     *
     * @param names Column names; must match the last axis size
     * @throws std::invalid_argument on size mismatch
     */
    void setColumnNames(std::vector<std::string> names);

private:
    // ========== Private Construction Helpers ==========

    /**
     * @brief Fully specified internal constructor
     */
    TensorData(DimensionDescriptor dimensions,
               RowDescriptor rows,
               TensorStorageWrapper storage,
               std::shared_ptr<TimeFrame> time_frame);

    // ========== Members ==========
    DimensionDescriptor _dimensions;                     ///< Named axes + shape
    RowDescriptor _rows;                                 ///< Row type (time/interval/ordinal/entity)
    TensorStorageWrapper _storage;                       ///< Type-erased storage backend
    std::shared_ptr<TimeFrame> _time_frame;              ///< Absolute time reference (nullable)
    ContainerIdentity _identity{};                       ///< Intrinsic container identity & 1-based revision counter
    std::shared_ptr<LazyInvalidationRelay> _lazy_relay{};///< Move-safe observer relay for lazy columns (null otherwise)
};


#endif// TENSOR_DATA_V2_HPP
