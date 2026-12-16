/**
 * @file ParquetCompression.hpp
 * @brief Lossless compression codec enum shared across Parquet saver format structs.
 */
#ifndef DATAMANAGER_IO_PARQUET_COMPRESSION_HPP
#define DATAMANAGER_IO_PARQUET_COMPRESSION_HPP

/**
 * @enum ParquetCompression
 * @brief Lossless page compression codec used when writing Apache Parquet files.
 */
enum class ParquetCompression {
    Snappy,     ///< Fast lossless compression (default, universal Parquet ecosystem support)
    Zstd,       ///< Higher-ratio lossless compression with fast decompression
    Uncompressed///< Store raw encoded Parquet pages without compression
};

#endif// DATAMANAGER_IO_PARQUET_COMPRESSION_HPP
