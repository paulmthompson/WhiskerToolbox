/**
 * @file Point_Data_Parquet.cpp
 * @brief Apache Parquet loader and saver implementation for PointData.
 */
#include "Point_Data_Parquet.hpp"

#include "../common/ParquetTableIO.hpp"
#include "Points/Point_Data.hpp"

#include <arrow/api.h>

#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

std::shared_ptr<PointData> load(
        std::string const & filepath,
        ParquetPointLoadFormat const & format) {
    if (format.time_column.empty()) {
        throw std::runtime_error("ParquetPointLoadFormat: time_column must not be empty");
    }
    if (format.x_column.empty()) {
        throw std::runtime_error("ParquetPointLoadFormat: x_column must not be empty");
    }
    if (format.y_column.empty()) {
        throw std::runtime_error("ParquetPointLoadFormat: y_column must not be empty");
    }

    bool const has_entity_id =
            format.entity_id_column.has_value() && !format.entity_id_column->empty();

    std::vector<std::string> required_cols = {
            format.time_column,
            format.x_column,
            format.y_column,
    };
    if (has_entity_id) {
        required_cols.push_back(*format.entity_id_column);
    }

    auto const table = io::parquet_internal::readParquetTable(filepath, required_cols);

    auto const time_col = table->GetColumnByName(format.time_column);
    auto const x_col = table->GetColumnByName(format.x_column);
    auto const y_col = table->GetColumnByName(format.y_column);
    if (time_col == nullptr || x_col == nullptr || y_col == nullptr) {
        throw std::runtime_error("Parquet PointData: failed to retrieve required columns");
    }

    auto const raw_times = io::parquet_internal::extractInt64Column(*time_col, format.time_column);
    auto const xs = io::parquet_internal::extractFloatColumn(*x_col, format.x_column);
    auto const ys = io::parquet_internal::extractFloatColumn(*y_col, format.y_column);

    if (raw_times.size() != xs.size() || raw_times.size() != ys.size()) {
        throw std::runtime_error("Parquet PointData: column length mismatch");
    }

    std::vector<int64_t> entity_ids;
    if (has_entity_id) {
        auto const eid_col = table->GetColumnByName(*format.entity_id_column);
        if (eid_col == nullptr) {
            throw std::runtime_error("Parquet PointData: failed to retrieve entity_id column");
        }
        entity_ids = io::parquet_internal::extractInt64Column(*eid_col, *format.entity_id_column);
        if (entity_ids.size() != raw_times.size()) {
            throw std::runtime_error("Parquet PointData: entity_id column length mismatch");
        }
    }

    auto builder = PointData::builder();
    builder.reserve(raw_times.size());
    for (std::size_t i = 0; i < raw_times.size(); ++i) {
        TimeFrameIndex const t(raw_times[i]);
        Point2D<float> const pt{xs[i], ys[i]};
        if (has_entity_id) {
            if (entity_ids[i] < 0) {
                throw std::runtime_error(
                        "Parquet PointData: negative EntityId value in column '" +
                        *format.entity_id_column + "'");
            }
            builder.appendWithEntityId(
                    t, pt, EntityId(static_cast<uint64_t>(entity_ids[i])));
        } else {
            builder.append(t, pt);
        }
    }

    return std::move(builder).build();
}

bool save(
        std::string const & filepath,
        PointData const * point_data,
        ParquetPointSaveFormat const & format,
        std::string * error_out) {
    assert(point_data != nullptr && "save: point_data must not be null");

    if (format.time_column.empty() || format.x_column.empty() || format.y_column.empty()) {
        if (error_out != nullptr) {
            *error_out = "ParquetPointSaveFormat: time_column, x_column, and y_column must not be empty";
        }
        return false;
    }
    if (format.include_entity_id && format.entity_id_column.empty()) {
        if (error_out != nullptr) {
            *error_out = "ParquetPointSaveFormat: entity_id_column must not be empty when include_entity_id is true";
        }
        return false;
    }

    {
        std::unordered_set<std::string> col_names{
                format.time_column, format.x_column, format.y_column};
        std::size_t expected_count = 3;
        if (format.include_entity_id) {
            col_names.insert(format.entity_id_column);
            expected_count = 4;
        }
        if (col_names.size() != expected_count) {
            if (error_out != nullptr) {
                *error_out = "ParquetPointSaveFormat: output column names must be distinct";
            }
            return false;
        }
    }

    try {
        std::vector<int64_t> times;
        std::vector<float> xs;
        std::vector<float> ys;
        std::vector<int64_t> entity_ids;

        for (auto const & [time, entity_id, point]: point_data->flattened_data()) {
            times.push_back(time.getValue());
            xs.push_back(point.x);
            ys.push_back(point.y);
            if (format.include_entity_id) {
                entity_ids.push_back(static_cast<int64_t>(entity_id.id));
            }
        }

        auto const coord_type = format.use_float64 ? ::arrow::float64() : ::arrow::float32();
        std::vector<std::shared_ptr<::arrow::Field>> fields = {
                ::arrow::field(format.time_column, ::arrow::int64(), /*nullable=*/false),
                ::arrow::field(format.x_column, coord_type, /*nullable=*/false),
                ::arrow::field(format.y_column, coord_type, /*nullable=*/false),
        };
        std::vector<std::shared_ptr<::arrow::Array>> arrays = {
                io::parquet_internal::buildInt64Array(times),
                io::parquet_internal::buildFloatArray(xs, format.use_float64),
                io::parquet_internal::buildFloatArray(ys, format.use_float64),
        };

        if (format.include_entity_id) {
            fields.push_back(::arrow::field(
                    format.entity_id_column, ::arrow::int64(), /*nullable=*/false));
            arrays.push_back(io::parquet_internal::buildInt64Array(entity_ids));
        }

        auto const schema = ::arrow::schema(std::move(fields));
        auto const table = ::arrow::Table::Make(schema, arrays);

        return io::parquet_internal::writeParquetTableAtomic(
                filepath, table, format.compression, error_out);
    } catch (std::exception const & e) {
        if (error_out != nullptr) {
            *error_out = "Parquet PointData save failed: " + std::string(e.what());
        }
        return false;
    }
}
