/**
 * @file Line_Data_Binary.hpp
 * @brief CapnProto binary loading and saving options for LineData.
 */
#ifndef LINE_DATA_BINARY_HPP
#define LINE_DATA_BINARY_HPP

#include "datamanagerio_capnproto_export.h"

#include <memory>// For std::shared_ptr
#include <string>

class LineData;

/**
 * @brief Path-free format options for loading and saving CapnProto binary LineData (no extra options).
 */
struct CapnProtoLineFormat {};

/**
 * @brief Load LineData from a CapnProto binary file using path-free format options.
 * @param filepath Path to the CapnProto file
 * @param format   Empty format options struct
 * @return Shared pointer to loaded LineData, or nullptr on error
 */
DATAMANAGERIO_CAPNPROTO_EXPORT std::shared_ptr<LineData> load(
        std::string const & filepath,
        CapnProtoLineFormat const & format = {});

/**
 * @brief Save LineData to a CapnProto binary file using path-free format options.
 * @param filepath Destination file path (parent directories created if needed)
 * @param data     LineData to serialize
 * @param format   Empty format options struct
 * @return true on success, false on error
 */
DATAMANAGERIO_CAPNPROTO_EXPORT bool save(
        std::string const & filepath,
        LineData const & data,
        CapnProtoLineFormat const & format = {});

/**
 * @brief Legacy loader options struct (bundles file_path).
 */
struct BinaryLineLoaderOptions {
    std::string file_path;
};

DATAMANAGERIO_CAPNPROTO_EXPORT std::shared_ptr<LineData> load(BinaryLineLoaderOptions & opts);

/**
 * @brief Legacy saver options struct (bundles filename/parent_dir).
 */
struct BinaryLineSaverOptions {
    std::string filename;
    std::string parent_dir = ".";
};

DATAMANAGERIO_CAPNPROTO_EXPORT bool save(LineData const & data, BinaryLineSaverOptions const & opts);

#endif// LINE_DATA_BINARY_HPP
