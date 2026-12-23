/**
 * @file Tensor_Data_Parquet.cpp
 * @brief Apache Parquet loading and atomic saving implementation for 2D and 3D TensorData objects.
 */
#include "Tensor_Data_Parquet.hpp"

#include "../common/ParquetTableIO.hpp"
#include "Tensors/DimensionDescriptor.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/TensorStorageBase.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"

#include <arrow/api.h>
#include <arrow/util/key_value_metadata.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

constexpr char const * kRowTypeMetaKey = "neuralyzer_row_type";
constexpr char const * kNdimMetaKey = "neuralyzer_ndim";
constexpr char const * kIntervalStartCol = "row_start";
constexpr char const * kIntervalEndCol = "row_end";
constexpr char const * kEntityIdCol = "entity_id";

[[nodiscard]] std::optional<std::string> getSchemaMetadata(
        ::arrow::Schema const & schema,
        std::string_view key) {
    auto const & meta = schema.metadata();
    if (meta == nullptr) {
        return std::nullopt;
    }
    int const idx = meta->FindKey(key);
    if (idx < 0) {
        return std::nullopt;
    }
    return meta->value(idx);
}

[[nodiscard]] std::vector<std::string> resolveFeatureColumnNames(
        TensorData const & tensor,
        std::size_t n_cols) {
    auto const & dims = tensor.dimensions();
    if (dims.hasColumnNames() && dims.columnNames().size() == n_cols) {
        return dims.columnNames();
    }
    std::vector<std::string> names;
    names.reserve(n_cols);
    for (std::size_t c = 0; c < n_cols; ++c) {
        names.push_back("col_" + std::to_string(c));
    }
    return names;
}

[[nodiscard]] bool save2D(
        std::string const & filepath,
        TensorData const & tensor,
        ParquetTensorSaveFormat const & format,
        std::string * error_out) {
    auto const shape = tensor.shape();
    auto const n_rows = shape[0];
    auto const n_cols = shape[1];
    auto const feature_names = resolveFeatureColumnNames(tensor, n_cols);

    auto const & rows = tensor.rows();
    std::vector<std::shared_ptr<::arrow::Field>> fields;
    std::vector<std::shared_ptr<::arrow::Array>> arrays;
    fields.reserve(n_cols + 2);
    arrays.reserve(n_cols + 2);

    std::string row_type_tag;
    switch (rows.type()) {
        case RowType::Ordinal: {
            row_type_tag = "ordinal";
            std::vector<int64_t> row_idx(n_rows);
            for (std::size_t r = 0; r < n_rows; ++r) {
                row_idx[r] = static_cast<int64_t>(r);
            }
            fields.push_back(::arrow::field(format.row_column, ::arrow::int64(), /*nullable=*/false));
            arrays.push_back(io::parquet_internal::buildInt64Array(row_idx));
            break;
        }
        case RowType::TimeFrameIndex: {
            row_type_tag = "time_frame_index";
            auto const & storage = rows.timeStorage();
            std::vector<int64_t> times(n_rows);
            for (std::size_t r = 0; r < n_rows; ++r) {
                times[r] = storage.getTimeFrameIndexAt(r).getValue();
            }
            fields.push_back(::arrow::field(format.row_column, ::arrow::int64(), /*nullable=*/false));
            arrays.push_back(io::parquet_internal::buildInt64Array(times));
            break;
        }
        case RowType::Interval: {
            row_type_tag = "interval";
            auto const intervals = rows.intervals();
            std::vector<int64_t> starts(n_rows);
            std::vector<int64_t> ends(n_rows);
            for (std::size_t r = 0; r < n_rows; ++r) {
                starts[r] = intervals[r].start.getValue();
                ends[r] = intervals[r].end.getValue();
            }
            fields.push_back(::arrow::field(kIntervalStartCol, ::arrow::int64(), /*nullable=*/false));
            fields.push_back(::arrow::field(kIntervalEndCol, ::arrow::int64(), /*nullable=*/false));
            arrays.push_back(io::parquet_internal::buildInt64Array(starts));
            arrays.push_back(io::parquet_internal::buildInt64Array(ends));
            break;
        }
        case RowType::EntityId: {
            row_type_tag = "entity_id";
            auto const ids = rows.entityIds();
            std::vector<int64_t> raw_ids(n_rows);
            for (std::size_t r = 0; r < n_rows; ++r) {
                raw_ids[r] = static_cast<int64_t>(ids[r].id);
            }
            fields.push_back(::arrow::field(kEntityIdCol, ::arrow::int64(), /*nullable=*/false));
            arrays.push_back(io::parquet_internal::buildInt64Array(raw_ids));
            break;
        }
    }

    auto const val_type = format.use_float64 ? ::arrow::float64() : ::arrow::float32();
    bool const is_armadillo = tensor.storage().getStorageType() == TensorStorageType::Armadillo;
    auto const col_major = is_armadillo ? tensor.flatData() : std::span<float const>{};
    bool const use_arma_fast_path = is_armadillo && col_major.size() == n_rows * n_cols;

    std::vector<float> col_buf(n_rows);
    for (std::size_t c = 0; c < n_cols; ++c) {
        if (use_arma_fast_path) {
            auto const col_span = col_major.subspan(c * n_rows, n_rows);
            std::ranges::copy(col_span, col_buf.begin());
        } else {
            for (std::size_t r = 0; r < n_rows; ++r) {
                col_buf[r] = tensor.at(std::array<std::size_t, 2>{r, c});
            }
        }
        fields.push_back(::arrow::field(feature_names[c], val_type, /*nullable=*/true));
        arrays.push_back(io::parquet_internal::buildFloatArray(col_buf, format.use_float64));
    }

    auto meta = ::arrow::KeyValueMetadata::Make(
            {kRowTypeMetaKey, kNdimMetaKey},
            {row_type_tag, "2"});
    auto schema = ::arrow::schema(fields, std::move(meta));
    auto table = ::arrow::Table::Make(std::move(schema), arrays);
    return io::parquet_internal::writeParquetTableAtomic(
            filepath, table, format.compression, error_out);
}

[[nodiscard]] bool save3D(
        std::string const & filepath,
        TensorData const & tensor,
        ParquetTensorSaveFormat const & format,
        std::string * error_out) {
    auto const shape = tensor.shape();
    auto const n_slices = shape[0];
    auto const n_rows = shape[1];
    auto const n_cols = shape[2];
    auto const total_rows = n_slices * n_rows;
    auto const feature_names = resolveFeatureColumnNames(tensor, n_cols);

    std::vector<int64_t> slice_col(total_rows);
    std::vector<int64_t> row_col(total_rows);
    for (std::size_t s = 0; s < n_slices; ++s) {
        auto const base = s * n_rows;
        for (std::size_t r = 0; r < n_rows; ++r) {
            slice_col[base + r] = static_cast<int64_t>(s);
            row_col[base + r] = static_cast<int64_t>(r);
        }
    }

    std::vector<std::shared_ptr<::arrow::Field>> fields;
    std::vector<std::shared_ptr<::arrow::Array>> arrays;
    fields.reserve(n_cols + 2);
    arrays.reserve(n_cols + 2);

    fields.push_back(::arrow::field(format.slice_column, ::arrow::int64(), /*nullable=*/false));
    fields.push_back(::arrow::field(format.row_column, ::arrow::int64(), /*nullable=*/false));
    arrays.push_back(io::parquet_internal::buildInt64Array(slice_col));
    arrays.push_back(io::parquet_internal::buildInt64Array(row_col));

    auto const val_type = format.use_float64 ? ::arrow::float64() : ::arrow::float32();
    bool const is_armadillo = tensor.storage().getStorageType() == TensorStorageType::Armadillo;
    auto const col_major = is_armadillo ? tensor.flatData() : std::span<float const>{};
    bool const use_arma_fast_path =
            is_armadillo && col_major.size() == n_slices * n_rows * n_cols;
    auto const slice_stride = n_rows * n_cols;

    std::vector<float> col_buf(total_rows);
    for (std::size_t c = 0; c < n_cols; ++c) {
        for (std::size_t s = 0; s < n_slices; ++s) {
            auto const dst_base = s * n_rows;
            if (use_arma_fast_path) {
                auto const src_span = col_major.subspan(s * slice_stride + c * n_rows, n_rows);
                std::ranges::copy(src_span, col_buf.begin() + static_cast<std::ptrdiff_t>(dst_base));
            } else {
                for (std::size_t r = 0; r < n_rows; ++r) {
                    col_buf[dst_base + r] = tensor.at(std::array<std::size_t, 3>{s, r, c});
                }
            }
        }
        fields.push_back(::arrow::field(feature_names[c], val_type, /*nullable=*/true));
        arrays.push_back(io::parquet_internal::buildFloatArray(col_buf, format.use_float64));
    }

    auto meta = ::arrow::KeyValueMetadata::Make(
            {kRowTypeMetaKey, kNdimMetaKey},
            {"ordinal", "3"});
    auto schema = ::arrow::schema(fields, std::move(meta));
    auto table = ::arrow::Table::Make(std::move(schema), arrays);
    return io::parquet_internal::writeParquetTableAtomic(
            filepath, table, format.compression, error_out);
}

[[nodiscard]] std::expected<std::shared_ptr<TensorData>, std::string> load3D(
        std::string const & filepath,
        ::arrow::Table const & table,
        ParquetTensorLoadFormat const & format) {
    auto const & schema = *table.schema();
    int const slice_idx = schema.GetFieldIndex(format.slice_column);
    int const row_idx = schema.GetFieldIndex(format.row_column);
    if (slice_idx < 0 || row_idx < 0) {
        return std::unexpected(
                "Parquet 3D tensor '" + filepath + "' requires both '" + format.slice_column +
                "' and '" + format.row_column + "' columns");
    }

    auto const slices = io::parquet_internal::extractInt64Column(
            *table.column(slice_idx), format.slice_column);
    auto const rows = io::parquet_internal::extractInt64Column(
            *table.column(row_idx), format.row_column);

    std::size_t const total_entries = slices.size();
    if (total_entries == 0 || rows.size() != total_entries) {
        return std::unexpected(
                "Parquet 3D tensor '" + filepath + "' has empty or mismatched slice/row columns");
    }

    int64_t max_slice = -1;
    int64_t max_row = -1;
    for (std::size_t i = 0; i < total_entries; ++i) {
        if (slices[i] < 0 || rows[i] < 0) {
            return std::unexpected(
                    "Parquet 3D tensor '" + filepath + "' contains negative slice or row index");
        }
        max_slice = std::max(max_slice, slices[i]);
        max_row = std::max(max_row, rows[i]);
    }

    auto const n_slices = static_cast<std::size_t>(max_slice + 1);
    auto const n_rows = static_cast<std::size_t>(max_row + 1);
    if (n_slices * n_rows != total_entries) {
        return std::unexpected(
                "Parquet 3D tensor '" + filepath + "' row count (" +
                std::to_string(total_entries) + ") does not form a dense grid (" +
                std::to_string(n_slices) + " x " + std::to_string(n_rows) + ")");
    }

    std::vector<int> feature_indices;
    std::vector<std::string> feature_names;
    for (int col_i = 0; col_i < schema.num_fields(); ++col_i) {
        if (col_i == slice_idx || col_i == row_idx) {
            continue;
        }
        feature_indices.push_back(col_i);
        feature_names.push_back(schema.field(col_i)->name());
    }
    if (feature_indices.empty()) {
        return std::unexpected(
                "Parquet 3D tensor '" + filepath + "' contains no feature columns");
    }

    auto const n_cols = feature_indices.size();
    std::vector<std::vector<float>> extracted_cols;
    extracted_cols.reserve(n_cols);
    for (std::size_t c = 0; c < n_cols; ++c) {
        extracted_cols.push_back(io::parquet_internal::extractFloatColumn(
                *table.column(feature_indices[c]), feature_names[c]));
    }

    std::vector<float> flat(n_slices * n_rows * n_cols, 0.0f);
    std::vector<std::uint8_t> seen(total_entries, 0U);
    auto const slice_stride = n_rows * n_cols;
    for (std::size_t i = 0; i < total_entries; ++i) {
        auto const s = static_cast<std::size_t>(slices[i]);
        auto const r = static_cast<std::size_t>(rows[i]);
        auto const grid_pos = s * n_rows + r;
        if (seen[grid_pos] != 0U) {
            return std::unexpected(
                    "Parquet 3D tensor '" + filepath + "' contains duplicate (slice, row) entry");
        }
        seen[grid_pos] = 1U;
        auto const dst_base = s * slice_stride + r * n_cols;
        for (std::size_t c = 0; c < n_cols; ++c) {
            flat[dst_base + c] = extracted_cols[c][i];
        }
    }

    std::vector<AxisDescriptor> const axes{
            AxisDescriptor{.name = format.slice_column, .size = n_slices},
            AxisDescriptor{.name = format.row_column, .size = n_rows},
            AxisDescriptor{.name = "feature", .size = n_cols}};
    auto tensor = TensorData::createND(flat, axes);
    return std::make_shared<TensorData>(std::move(tensor));
}

[[nodiscard]] std::expected<std::shared_ptr<TensorData>, std::string> load2D(
        std::string const & filepath,
        ::arrow::Table const & table,
        ParquetTensorLoadFormat const & format) {
    auto const & schema = *table.schema();
    auto const n_rows = static_cast<std::size_t>(table.num_rows());
    if (n_rows == 0) {
        return std::unexpected("Parquet tensor '" + filepath + "' has 0 rows");
    }

    auto const row_type_meta = getSchemaMetadata(schema, kRowTypeMetaKey);

    int const row_col_idx = schema.GetFieldIndex(format.row_column);
    int const start_col_idx = schema.GetFieldIndex(kIntervalStartCol);
    int const end_col_idx = schema.GetFieldIndex(kIntervalEndCol);
    int const eid_col_idx = schema.GetFieldIndex(kEntityIdCol);

    std::unordered_set<int> meta_col_indices;
    enum class DetectedRowKind { Ordinal,
                                 TimeFrameIndex,
                                 Interval,
                                 EntityId };
    DetectedRowKind kind = DetectedRowKind::Ordinal;

    if (row_type_meta == "interval" || (!row_type_meta && start_col_idx >= 0 && end_col_idx >= 0)) {
        if (start_col_idx < 0 || end_col_idx < 0) {
            return std::unexpected(
                    "Parquet Interval tensor '" + filepath + "' is missing row_start/row_end");
        }
        kind = DetectedRowKind::Interval;
        meta_col_indices.insert(start_col_idx);
        meta_col_indices.insert(end_col_idx);
    } else if (row_type_meta == "entity_id" || (!row_type_meta && eid_col_idx >= 0)) {
        if (eid_col_idx < 0) {
            return std::unexpected(
                    "Parquet EntityId tensor '" + filepath + "' is missing entity_id column");
        }
        kind = DetectedRowKind::EntityId;
        meta_col_indices.insert(eid_col_idx);
    } else if (row_type_meta == "time_frame_index") {
        if (row_col_idx < 0) {
            return std::unexpected(
                    "Parquet TimeFrameIndex tensor '" + filepath + "' is missing '" +
                    format.row_column + "' column");
        }
        kind = DetectedRowKind::TimeFrameIndex;
        meta_col_indices.insert(row_col_idx);
    } else if (row_type_meta == "ordinal") {
        kind = DetectedRowKind::Ordinal;
        if (row_col_idx >= 0) {
            meta_col_indices.insert(row_col_idx);
        }
    } else if (row_col_idx >= 0) {
        meta_col_indices.insert(row_col_idx);
        auto const row_vals = io::parquet_internal::extractInt64Column(
                *table.column(row_col_idx), format.row_column);
        bool is_seq = true;
        for (std::size_t r = 0; r < n_rows; ++r) {
            if (std::cmp_not_equal(row_vals[r], r)) {
                is_seq = false;
                break;
            }
        }
        kind = is_seq ? DetectedRowKind::Ordinal : DetectedRowKind::TimeFrameIndex;
    }

    std::vector<int> feature_indices;
    std::vector<std::string> feature_names;
    for (int col_i = 0; col_i < schema.num_fields(); ++col_i) {
        if (meta_col_indices.contains(col_i)) {
            continue;
        }
        feature_indices.push_back(col_i);
        feature_names.push_back(schema.field(col_i)->name());
    }
    if (feature_indices.empty()) {
        return std::unexpected("Parquet tensor '" + filepath + "' contains no feature columns");
    }

    auto const n_cols = feature_indices.size();
    std::vector<std::vector<float>> extracted_cols;
    extracted_cols.reserve(n_cols);
    for (std::size_t c = 0; c < n_cols; ++c) {
        extracted_cols.push_back(io::parquet_internal::extractFloatColumn(
                *table.column(feature_indices[c]), feature_names[c]));
    }

    std::vector<float> flat(n_rows * n_cols);
    for (std::size_t r = 0; r < n_rows; ++r) {
        auto const r_base = r * n_cols;
        for (std::size_t c = 0; c < n_cols; ++c) {
            flat[r_base + c] = extracted_cols[c][r];
        }
    }

    switch (kind) {
        case DetectedRowKind::Ordinal:
            return std::make_shared<TensorData>(
                    TensorData::createOrdinal2D(flat, n_rows, n_cols, feature_names));
        case DetectedRowKind::TimeFrameIndex: {
            auto const raw_times = io::parquet_internal::extractInt64Column(
                    *table.column(row_col_idx), format.row_column);
            std::vector<TimeFrameIndex> times;
            times.reserve(n_rows);
            for (auto const t: raw_times) {
                times.emplace_back(t);
            }
            auto ts = TimeIndexStorageFactory::createFromTimeIndices(times);
            return std::make_shared<TensorData>(
                    TensorData::createTimeSeries2D(flat, n_rows, n_cols, std::move(ts), nullptr, feature_names));
        }
        case DetectedRowKind::Interval: {
            auto const starts = io::parquet_internal::extractInt64Column(
                    *table.column(start_col_idx), kIntervalStartCol);
            auto const ends = io::parquet_internal::extractInt64Column(
                    *table.column(end_col_idx), kIntervalEndCol);
            std::vector<TimeFrameInterval> intervals;
            intervals.reserve(n_rows);
            for (std::size_t r = 0; r < n_rows; ++r) {
                intervals.push_back({TimeFrameIndex{starts[r]}, TimeFrameIndex{ends[r]}});
            }
            return std::make_shared<TensorData>(
                    TensorData::createFromIntervals(flat, n_rows, n_cols, std::move(intervals), nullptr, feature_names));
        }
        case DetectedRowKind::EntityId: {
            auto const raw_ids = io::parquet_internal::extractInt64Column(
                    *table.column(eid_col_idx), kEntityIdCol);
            std::vector<EntityId> ids;
            ids.reserve(n_rows);
            for (auto const id: raw_ids) {
                ids.emplace_back(static_cast<std::uint64_t>(id));
            }
            return std::make_shared<TensorData>(
                    TensorData::createFromEntityIds(flat, n_rows, n_cols, std::move(ids), nullptr, feature_names));
        }
    }

    return std::unexpected("Unreachable row kind in Parquet tensor loader");
}

}// namespace

std::expected<std::shared_ptr<TensorData>, std::string> load(
        std::string const & filepath,
        ParquetTensorLoadFormat const & format) {
    auto table_result = io::parquet_internal::readParquetTableAll(filepath);
    if (!table_result) {
        return std::unexpected(std::move(table_result.error()));
    }

    auto const & table = *table_result.value();
    auto const & schema = *table.schema();

    try {
        if (!format.slice_column.empty() && schema.GetFieldIndex(format.slice_column) >= 0) {
            return load3D(filepath, table, format);
        }
        return load2D(filepath, table, format);
    } catch (std::exception const & e) {
        return std::unexpected(e.what());
    }
}

bool save(
        std::string const & filepath,
        TensorData const * tensor,
        ParquetTensorSaveFormat const & format,
        std::string * error_out) {
    assert(tensor != nullptr && "save: tensor must not be null");
    if (tensor == nullptr) {
        if (error_out != nullptr) {
            *error_out = "Parquet TensorData save failed: tensor pointer is null";
        }
        return false;
    }

    auto const shape = tensor->shape();
    if (shape.size() == 2) {
        return save2D(filepath, *tensor, format, error_out);
    }
    if (shape.size() == 3) {
        return save3D(filepath, *tensor, format, error_out);
    }

    if (error_out != nullptr) {
        *error_out = "Parquet TensorData save supports 2D and 3D tensors, got rank " +
                     std::to_string(shape.size());
    }
    return false;
}
