/**
 * @file Mask_Data_CSV.hpp
 * @brief CSV loader/saver for MaskData using Run-Length Encoding (RLE)
 *
 * Provides options structs and free functions for loading and saving MaskData
 * in a CSV format where mask pixels are encoded as RLE triplets (y, x_start, length).
 *
 * CSV format:
 *   Frame,"y,x_start,length,y,x_start,length,..."
 *
 * Each row contains a frame number followed by a quoted string of RLE triplets.
 * Each triplet (y, x_start, length) represents a horizontal run of pixels at row y,
 * starting at column x_start, with the given length.
 */
#ifndef MASK_DATA_CSV_HPP
#define MASK_DATA_CSV_HPP

#include "datamanagerio_export.h"

#include "CoreGeometry/masks.hpp"
#include "ParameterSchema/FieldTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

class MaskData;

/**
 * @brief Path-free format options for loading MaskData from a CSV file using Run-Length Encoding.
 */
struct CSVMaskRLELoadFormat {
    parameter_schema::ColumnDelimiter delimiter{","};    ///< Column delimiter
    parameter_schema::ColumnDelimiter rle_delimiter{","};///< Delimiter within RLE data
    bool has_header = true;                              ///< Whether file has a header row
    std::string header_identifier = "Frame";             ///< String to identify header row
    std::optional<parameter_schema::PositiveInt> height; ///< Optional image height in pixels (>= 1)
    std::optional<parameter_schema::PositiveInt> width;  ///< Optional image width in pixels (>= 1)
};

/**
 * @brief Path-free format options for saving MaskData to a CSV file using Run-Length Encoding.
 */
struct CSVMaskRLESaveFormat {
    parameter_schema::ColumnDelimiter delimiter{","};    ///< Column delimiter
    parameter_schema::ColumnDelimiter rle_delimiter{","};///< Delimiter within RLE data
    bool has_header = true;                              ///< Whether to write a header row
    std::string header = "Frame,RLE";                    ///< Header text
};

/**
 * @brief Load MaskData from a CSV file with RLE encoding using path-free format options.
 * @perf_role{IO::CSV::MaskData::load}
 * @perf_contract{O(N) bytes, <= O(N log N) time}
 */
DATAMANAGERIO_EXPORT std::map<TimeFrameIndex, std::vector<Mask2D>> load(
        std::string const & filepath,
        CSVMaskRLELoadFormat const & format = {});

/**
 * @brief Save MaskData to a CSV file with RLE encoding using path-free format options.
 * @pre mask_data must not be null.
 * @perf_role{IO::CSV::MaskData::save}
 * @perf_contract{O(N) bytes, <= O(N log N) time}
 */
DATAMANAGERIO_EXPORT bool save(std::string const & filepath,
                               MaskData const * mask_data,
                               CSVMaskRLESaveFormat const & format = {});

/**
 * @brief Encode a Mask2D into RLE triplets string
 *
 * Converts a mask into a string of (y, x_start, length) triplets where each
 * triplet represents a contiguous horizontal run of pixels at a given y row.
 * Points are sorted by (y, x) before encoding.
 *
 * @param mask The mask to encode
 * @param rle_delimiter Delimiter between values in the RLE string
 * @return RLE-encoded string
 */
DATAMANAGERIO_EXPORT std::string encode_mask_rle(Mask2D const & mask, std::string const & rle_delimiter = ",");

/**
 * @brief Decode an RLE triplets string into a Mask2D
 *
 * Parses a string of (y, x_start, length) triplets and expands each run
 * into individual mask pixels.
 *
 * @param rle_str The RLE-encoded string
 * @param rle_delimiter Delimiter between values in the RLE string
 * @return Decoded Mask2D
 */
DATAMANAGERIO_EXPORT Mask2D decode_mask_rle(std::string const & rle_str, std::string const & rle_delimiter = ",");

#endif// MASK_DATA_CSV_HPP
