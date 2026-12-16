/**
 * @file Analog_Time_Series_Parquet.cpp
 * @brief Apache Parquet loader and saver implementation for AnalogTimeSeries data.
 */
#include "Analog_Time_Series_Parquet.hpp"

#include "../common/ParquetTableIO.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"

#include <arrow/api.h>

#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

std::shared_ptr<AnalogTimeSeries> load(
        std::string const & filepath,
        ParquetAnalogLoadFormat const & format) {
    if (format.time_column.empty()) {
        throw std::runtime_error("ParquetAnalogLoadFormat: time_column must not be empty");
    }
    if (format.value_column.empty()) {
        throw std::runtime_error("ParquetAnalogLoadFormat: value_column must not be empty");
    }

    auto const table = io::parquet_internal::readParquetTable(
            filepath, {format.time_column, format.value_column});

    auto const time_col = table->GetColumnByName(format.time_column);
    auto const value_col = table->GetColumnByName(format.value_column);
    if (time_col == nullptr || value_col == nullptr) {
        throw std::runtime_error("Parquet AnalogTimeSeries: failed to retrieve required columns");
    }

    auto const raw_times = io::parquet_internal::extractInt64Column(*time_col, format.time_column);
    auto values = io::parquet_internal::extractFloatColumn(*value_col, format.value_column);

    if (raw_times.size() != values.size()) {
        throw std::runtime_error("Parquet AnalogTimeSeries: time and value column length mismatch");
    }

    if (values.empty()) {
        return std::make_shared<AnalogTimeSeries>();
    }

    std::vector<TimeFrameIndex> time_indices;
    time_indices.reserve(raw_times.size());
    for (int64_t const t: raw_times) {
        time_indices.emplace_back(t);
    }

    return std::make_shared<AnalogTimeSeries>(std::move(values), std::move(time_indices));
}

bool save(
        std::string const & filepath,
        AnalogTimeSeries const * analog_data,
        ParquetAnalogSaveFormat const & format,
        std::string * error_out) {
    assert(analog_data != nullptr && "save: analog_data must not be null");

    if (format.time_column.empty() || format.value_column.empty()) {
        if (error_out != nullptr) {
            *error_out = "ParquetAnalogSaveFormat: column names must not be empty";
        }
        return false;
    }
    if (format.time_column == format.value_column) {
        if (error_out != nullptr) {
            *error_out = "ParquetAnalogSaveFormat: time_column and value_column must be distinct";
        }
        return false;
    }

    try {
        std::size_t const n = analog_data->getNumSamples();
        std::vector<int64_t> times;
        std::vector<float> values;
        times.reserve(n);
        values.reserve(n);

        for (auto const & sample: analog_data->getAllSamples()) {
            times.push_back(sample.time_frame_index.getValue());
            values.push_back(sample.value());
        }

        auto time_array = io::parquet_internal::buildInt64Array(times);
        auto value_array = io::parquet_internal::buildFloatArray(values, format.use_float64);

        auto const value_type = format.use_float64 ? ::arrow::float64() : ::arrow::float32();
        auto const schema = ::arrow::schema({
                ::arrow::field(format.time_column, ::arrow::int64(), /*nullable=*/false),
                ::arrow::field(format.value_column, value_type, /*nullable=*/false),
        });

        auto const table = ::arrow::Table::Make(schema, {std::move(time_array), std::move(value_array)});

        return io::parquet_internal::writeParquetTableAtomic(
                filepath, table, format.compression, error_out);
    } catch (std::exception const & e) {
        if (error_out != nullptr) {
            *error_out = "Parquet AnalogTimeSeries save failed: " + std::string(e.what());
        }
        return false;
    }
}
