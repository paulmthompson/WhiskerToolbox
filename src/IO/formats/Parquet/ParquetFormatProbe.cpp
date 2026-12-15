/**
 * @file ParquetFormatProbe.cpp
 * @brief Minimal Arrow/Parquet linkage probe implementation for Step 4.1.
 */

#include "ParquetFormatProbe.hpp"

#include <arrow/api.h>
#include <arrow/util/config.h>
#include <parquet/properties.h>

#include <string>

namespace io::parquet_support {

std::string linkedArrowVersion() {
    auto const props = parquet::WriterProperties::Builder()
                               .compression(parquet::Compression::SNAPPY)
                               ->build();
    (void) props;
    auto const schema = arrow::schema({arrow::field("Time", arrow::int64()), arrow::field("Data", arrow::float32())});
    (void) schema;
    return ARROW_VERSION_STRING;
}

}// namespace io::parquet_support
