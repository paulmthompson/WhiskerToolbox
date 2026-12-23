/**
 * @file ParquetTableIO.cpp
 * @brief Implementation of shared Apache Arrow / Parquet table I/O helpers.
 */
#include "ParquetTableIO.hpp"

#include "IO/core/AtomicWrite.hpp"

#include <arrow/api.h>
#include <arrow/io/api.h>
#include <parquet/arrow/reader.h>
#include <parquet/arrow/writer.h>

#include <cassert>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace io::parquet_internal {

namespace {

constexpr int64_t kDefaultRowGroupRows = 1'048'576;

std::string formatAvailableColumns(::arrow::Schema const & schema) {
    std::string out;
    for (int i = 0; i < schema.num_fields(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += "'" + schema.field(i)->name() + "'";
    }
    return out;
}

template<typename ArrowArrayT>
void appendIntegerChunk(
        ArrowArrayT const & arr,
        std::string_view column_name,
        std::vector<int64_t> & out) {
    if (arr.null_count() > 0) {
        throw std::runtime_error(
                "Parquet column '" + std::string(column_name) +
                "' contains null values, which are not permitted for integer index columns");
    }
    for (int64_t i = 0; i < arr.length(); ++i) {
        auto const v = arr.Value(i);
        if constexpr (std::is_same_v<ArrowArrayT, ::arrow::UInt64Array>) {
            if (v > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
                throw std::runtime_error(
                        "Parquet column '" + std::string(column_name) +
                        "' contains uint64 value exceeding int64 range");
            }
        }
        out.push_back(static_cast<int64_t>(v));
    }
}

template<typename ArrowArrayT>
void appendFloatChunk(
        ArrowArrayT const & arr,
        std::vector<float> & out) {
    constexpr float kQuietNaN = std::numeric_limits<float>::quiet_NaN();
    for (int64_t i = 0; i < arr.length(); ++i) {
        if (arr.IsNull(i)) {
            out.push_back(kQuietNaN);
        } else {
            out.push_back(static_cast<float>(arr.Value(i)));
        }
    }
}

}// namespace

::parquet::Compression::type toArrowCompression(ParquetCompression compression) noexcept {
    switch (compression) {
        case ParquetCompression::Snappy:
            return ::parquet::Compression::SNAPPY;
        case ParquetCompression::Zstd:
            return ::parquet::Compression::ZSTD;
        case ParquetCompression::Uncompressed:
            return ::parquet::Compression::UNCOMPRESSED;
    }
    return ::parquet::Compression::SNAPPY;
}

bool writeParquetTableAtomic(
        std::string const & filepath,
        std::shared_ptr<::arrow::Table> const & table,
        ParquetCompression compression,
        std::string * error_out) {
    assert(table != nullptr && "writeParquetTableAtomic: table must not be null");

    std::string local_error;
    std::filesystem::path const target_path(filepath);

    bool const ok = atomicWritePath(target_path, [&](std::filesystem::path const & tmp_path) {
        auto outfile_result = ::arrow::io::FileOutputStream::Open(tmp_path.string());
        if (!outfile_result.ok()) {
            local_error = "Failed to open temporary Parquet file '" + tmp_path.string() +
                          "': " + outfile_result.status().ToString();
            return false;
        }
        std::shared_ptr<::arrow::io::FileOutputStream> const outfile = std::move(*outfile_result);

        auto writer_props = ::parquet::WriterProperties::Builder()
                                    .compression(toArrowCompression(compression))
                                    ->build();

        auto write_status = ::parquet::arrow::WriteTable(
                *table,
                ::arrow::default_memory_pool(),
                outfile,
                kDefaultRowGroupRows,
                writer_props);
        if (!write_status.ok()) {
            (void) outfile->Close();
            local_error = "Failed to write Parquet table to '" + filepath +
                          "': " + write_status.ToString();
            return false;
        }

        auto close_status = outfile->Close();
        if (!close_status.ok()) {
            local_error = "Failed to finalize Parquet file '" + filepath +
                          "': " + close_status.ToString();
            return false;
        }

        return true;
    });

    if (!ok) {
        if (local_error.empty()) {
            local_error = "Atomic write/rename failed for Parquet file '" + filepath + "'";
        }
        if (error_out != nullptr) {
            *error_out = std::move(local_error);
        }
    }

    return ok;
}

std::shared_ptr<::arrow::Table> readParquetTable(
        std::string const & filepath,
        std::vector<std::string> const & required_columns) {
    auto infile_result = ::arrow::io::ReadableFile::Open(filepath);
    if (!infile_result.ok()) {
        throw std::runtime_error(
                "Failed to open Parquet file '" + filepath +
                "': " + infile_result.status().ToString());
    }

    auto reader_result = ::parquet::arrow::OpenFile(
            *infile_result, ::arrow::default_memory_pool());
    if (!reader_result.ok()) {
        throw std::runtime_error(
                "Failed to parse Parquet file '" + filepath +
                "': " + reader_result.status().ToString());
    }
    auto reader = std::move(*reader_result);

    std::shared_ptr<::arrow::Schema> schema;
    auto schema_status = reader->GetSchema(&schema);
    if (!schema_status.ok() || schema == nullptr) {
        throw std::runtime_error(
                "Failed to read Parquet schema from '" + filepath +
                "': " + schema_status.ToString());
    }

    std::vector<int> column_indices;
    column_indices.reserve(required_columns.size());
    std::unordered_set<int> seen_indices;

    for (auto const & col_name: required_columns) {
        int const idx = schema->GetFieldIndex(col_name);
        if (idx < 0) {
            std::string msg = "Parquet file '";
            msg += filepath;
            msg += "' is missing required column '";
            msg += col_name;
            msg += "' (available columns: [";
            msg += formatAvailableColumns(*schema);
            msg += "])";
            throw std::runtime_error(msg);
        }
        if (seen_indices.insert(idx).second) {
            column_indices.push_back(idx);
        }
    }

    std::shared_ptr<::arrow::Table> table;
    auto read_status = reader->ReadTable(column_indices, &table);
    if (!read_status.ok() || table == nullptr) {
        throw std::runtime_error(
                "Failed to read Parquet data from '" + filepath +
                "': " + read_status.ToString());
    }

    return table;
}

std::expected<std::shared_ptr<::arrow::Table>, std::string> readParquetTableAll(
        std::string const & filepath) {
    auto infile_result = ::arrow::io::ReadableFile::Open(filepath);
    if (!infile_result.ok()) {
        return std::unexpected(
                "Failed to open Parquet file '" + filepath +
                "': " + infile_result.status().ToString());
    }

    auto reader_result = ::parquet::arrow::OpenFile(
            *infile_result, ::arrow::default_memory_pool());
    if (!reader_result.ok()) {
        return std::unexpected(
                "Failed to parse Parquet file '" + filepath +
                "': " + reader_result.status().ToString());
    }
    auto reader = std::move(*reader_result);

    std::shared_ptr<::arrow::Table> table;
    auto read_status = reader->ReadTable(&table);
    if (!read_status.ok() || table == nullptr) {
        return std::unexpected(
                "Failed to read Parquet data from '" + filepath +
                "': " + read_status.ToString());
    }

    return table;
}

std::vector<int64_t> extractInt64Column(
        ::arrow::ChunkedArray const & column,
        std::string_view column_name) {
    std::vector<int64_t> values;
    values.reserve(static_cast<size_t>(column.length()));

    for (int chunk_idx = 0; chunk_idx < column.num_chunks(); ++chunk_idx) {
        auto const & chunk = column.chunk(chunk_idx);
        switch (chunk->type_id()) {
            case ::arrow::Type::INT64:
                appendIntegerChunk(
                        dynamic_cast<::arrow::Int64Array const &>(*chunk), column_name, values);
                break;
            case ::arrow::Type::INT32:
                appendIntegerChunk(
                        dynamic_cast<::arrow::Int32Array const &>(*chunk), column_name, values);
                break;
            case ::arrow::Type::UINT32:
                appendIntegerChunk(
                        dynamic_cast<::arrow::UInt32Array const &>(*chunk), column_name, values);
                break;
            case ::arrow::Type::UINT64:
                appendIntegerChunk(
                        dynamic_cast<::arrow::UInt64Array const &>(*chunk), column_name, values);
                break;
            default:
                throw std::runtime_error(
                        "Parquet column '" + std::string(column_name) +
                        "' has unsupported type '" + chunk->type()->ToString() +
                        "' (expected int32, int64, uint32, or uint64)");
        }
    }

    return values;
}

std::vector<float> extractFloatColumn(
        ::arrow::ChunkedArray const & column,
        std::string_view column_name) {
    std::vector<float> values;
    values.reserve(static_cast<size_t>(column.length()));

    for (int chunk_idx = 0; chunk_idx < column.num_chunks(); ++chunk_idx) {
        auto const & chunk = column.chunk(chunk_idx);
        switch (chunk->type_id()) {
            case ::arrow::Type::FLOAT:
                appendFloatChunk(dynamic_cast<::arrow::FloatArray const &>(*chunk), values);
                break;
            case ::arrow::Type::DOUBLE:
                appendFloatChunk(dynamic_cast<::arrow::DoubleArray const &>(*chunk), values);
                break;
            default:
                throw std::runtime_error(
                        "Parquet column '" + std::string(column_name) +
                        "' has unsupported type '" + chunk->type()->ToString() +
                        "' (expected float or double)");
        }
    }

    return values;
}

std::shared_ptr<::arrow::Array> buildInt64Array(std::vector<int64_t> const & values) {
    ::arrow::Int64Builder builder;
    if (!values.empty()) {
        auto st = builder.Reserve(static_cast<int64_t>(values.size()));
        if (!st.ok()) {
            throw std::runtime_error("Arrow Int64Builder::Reserve failed: " + st.ToString());
        }
        st = builder.AppendValues(values);
        if (!st.ok()) {
            throw std::runtime_error("Arrow Int64Builder::AppendValues failed: " + st.ToString());
        }
    }
    auto finish_result = builder.Finish();
    if (!finish_result.ok()) {
        throw std::runtime_error(
                "Arrow Int64Builder::Finish failed: " + finish_result.status().ToString());
    }
    return std::move(*finish_result);
}

std::shared_ptr<::arrow::Array> buildFloatArray(
        std::vector<float> const & values,
        bool use_float64) {
    if (use_float64) {
        ::arrow::DoubleBuilder builder;
        if (!values.empty()) {
            auto st = builder.Reserve(static_cast<int64_t>(values.size()));
            if (!st.ok()) {
                throw std::runtime_error("Arrow DoubleBuilder::Reserve failed: " + st.ToString());
            }
            for (float const v: values) {
                builder.UnsafeAppend(static_cast<double>(v));
            }
        }
        auto finish_result = builder.Finish();
        if (!finish_result.ok()) {
            throw std::runtime_error(
                    "Arrow DoubleBuilder::Finish failed: " + finish_result.status().ToString());
        }
        return std::move(*finish_result);
    }

    ::arrow::FloatBuilder builder;
    if (!values.empty()) {
        auto st = builder.Reserve(static_cast<int64_t>(values.size()));
        if (!st.ok()) {
            throw std::runtime_error("Arrow FloatBuilder::Reserve failed: " + st.ToString());
        }
        st = builder.AppendValues(values);
        if (!st.ok()) {
            throw std::runtime_error("Arrow FloatBuilder::AppendValues failed: " + st.ToString());
        }
    }
    auto finish_result = builder.Finish();
    if (!finish_result.ok()) {
        throw std::runtime_error(
                "Arrow FloatBuilder::Finish failed: " + finish_result.status().ToString());
    }
    return std::move(*finish_result);
}

}// namespace io::parquet_internal
