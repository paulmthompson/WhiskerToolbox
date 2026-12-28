#include "LoaderRegistration.hpp"

#include "LoaderRegistry.hpp"

// Format-centric loaders - the unified approach
// CSVLoader handles: Line, Points, Analog, DigitalEvent, DigitalInterval
// BinaryFormatLoader handles: Analog, DigitalEvent, DigitalInterval
#include "formats/Binary/BinaryFormatLoader.hpp"
#include "formats/CSV/CSVLoader.hpp"
#include "formats/Filename/FilenameTimeFrameLoader.hpp"

// Conditional includes based on compile-time options
#ifdef ENABLE_CAPNPROTO
#include "formats/CapnProto/CapnProtoFormatLoader.hpp"
#endif

#ifdef ENABLE_HDF5
#include "formats/HDF5/HDF5FormatLoader.hpp"
#endif

#ifdef ENABLE_OPENCV
#include "formats/OpenCV/OpenCVFormatLoader.hpp"
#endif

#ifdef ENABLE_FFMPEG
#include "formats/FFmpeg/FFmpegFormatLoader.hpp"
#endif

#ifdef ENABLE_PARQUET
#include "formats/Parquet/ParquetFormatLoader.hpp"
#endif

// Numpy is always available (header-only libnpy)
#include "formats/Numpy/NumpyFormatLoader.hpp"

#include <iostream>
#include <memory>
#include <mutex>

void registerAllLoaders() {
    static std::once_flag registered_flag;
    std::call_once(registered_flag, []() {
        registerInternalLoaders();
        registerExternalLoaders();
    });
}

void registerInternalLoaders() {
    registerInternalLoaders(LoaderRegistry::getInstance());
}

void registerInternalLoaders(LoaderRegistry & registry) {

    // =========================================================================
    // Format-centric loaders - the unified architecture
    // Each loader handles one file format for all applicable data types
    // =========================================================================

    // CSVLoader handles all CSV-based data types:
    // - DM_DataType::Line: Single/multi-file CSV whisker data
    // - DM_DataType::Points: Simple CSV or DLC format (with batch loading for multi-bodypart)
    // - DM_DataType::Analog: Single/two column CSV time series
    // - DM_DataType::DigitalEvent: Event timestamps (with batch loading for multi-series)
    // - DM_DataType::DigitalInterval: Start/end column pairs
    registry.registerLoader(std::make_unique<CSVLoader>());

    // BinaryFormatLoader handles all binary-based data types:
    // - DM_DataType::Analog: Multi-channel binary (int16, float32, etc.) with batch loading
    // - DM_DataType::DigitalEvent: TTL extraction from binary
    // - DM_DataType::DigitalInterval: TTL extraction from binary
    // - DM_DataType::Time: TTL edge timestamps from binary
    registry.registerLoader(std::make_unique<BinaryFormatLoader>());

    // BinaryLengthTimeFrameLoader handles identity TimeFrame from binary word count
    registry.registerLoader(std::make_unique<BinaryLengthTimeFrameLoader>());

    // FilenameTimeFrameLoader handles TimeFrame extraction from directory filenames via regex
    registry.registerLoader(std::make_unique<FilenameTimeFrameLoader>());
}

void registerExternalLoaders() {
    registerExternalLoaders(LoaderRegistry::getInstance());
}

void registerExternalLoaders(LoaderRegistry & registry) {

#ifdef ENABLE_CAPNPROTO
    // Register CapnProto loader if available
    //std::cout << "LoaderRegistration: Registering CapnProto loader..." << std::endl;
    registry.registerLoader(std::make_unique<CapnProtoFormatLoader>());
#else
    std::cerr << "LoaderRegistration: CapnProto loader not available (ENABLE_CAPNPROTO not defined)" << std::endl;
#endif

#ifdef ENABLE_HDF5
    // Register HDF5 loader if available
    //std::cout << "LoaderRegistration: Registering HDF5 loader..." << std::endl;
    registry.registerLoader(std::make_unique<HDF5FormatLoader>());
#else
    std::cerr << "LoaderRegistration: HDF5 loader not available (ENABLE_HDF5 not defined)" << std::endl;
#endif

#ifdef ENABLE_OPENCV
    // Register OpenCV loader if available
    // std::cout << "LoaderRegistration: Registering OpenCV loader..." << std::endl;
    registry.registerLoader(std::make_unique<OpenCVFormatLoader>());
#else
    std::cerr << "LoaderRegistration: OpenCV loader not available (ENABLE_OPENCV not defined)" << std::endl;
#endif

#ifdef ENABLE_FFMPEG
    registry.registerLoader(std::make_unique<FFmpegFormatLoader>());
#else
    std::cerr << "LoaderRegistration: FFmpeg loader not available (ENABLE_FFMPEG not defined)" << std::endl;
#endif

#ifdef ENABLE_PARQUET
    registry.registerLoader(std::make_unique<ParquetFormatLoader>());
#else
    std::cerr << "LoaderRegistration: Parquet loader not available (ENABLE_PARQUET not defined)" << std::endl;
#endif

    // Numpy loader is always available (libnpy is a header-only dependency)
    registry.registerLoader(std::make_unique<NumpyFormatLoader>());

    // Future external loaders can be added here with similar conditional compilation
}
