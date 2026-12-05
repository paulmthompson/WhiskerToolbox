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

struct BinaryLineLoaderOptions {
    std::string file_path;
};

DATAMANAGERIO_CAPNPROTO_EXPORT std::shared_ptr<LineData> load(BinaryLineLoaderOptions & opts);

struct BinaryLineSaverOptions {
    std::string filename;
    std::string parent_dir = ".";
};

DATAMANAGERIO_CAPNPROTO_EXPORT bool save(LineData const & data, BinaryLineSaverOptions const & opts);

#endif// LINE_DATA_BINARY_HPP
