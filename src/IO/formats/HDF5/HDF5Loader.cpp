#include "HDF5Loader.hpp"
#include "../../core/FormatConfigValidation.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "HDF5_Load_Formats.hpp"
#include "IO/formats/Binary/common/binary_loaders.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Media/storage/HDF5MediaStorage.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "common/hdf5_utilities.hpp"
#include "hdf5_loaders.hpp"
#include "maskdata/Mask_Data_HDF5.hpp"

#include <numeric>
#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>
#include <numeric>
#include <optional>

std::string HDF5Loader::getFormatId() const {
    return "hdf5";
}

namespace {

template<typename Format>
std::optional<std::string> parseAndValidateFormat(
        nlohmann::json const & config,
        Format & out,
        char const * loader_name) {
    nlohmann::json const obj = config.is_object() ? config : nlohmann::json::object();
    auto res = rfl::json::read<Format, rfl::DefaultIfMissing>(obj.dump());
    if (!res) {
        return std::string(loader_name) + " parsing failed: " +
               std::string(res.error().what());
    }
    if (auto err = parameter_schema::detail::validateFields(res.value())) {
        return std::string(loader_name) + " validation failed: " + *err;
    }
    out = std::move(res.value());
    return std::nullopt;
}

nlohmann::json normalizeImageSizeConfig(nlohmann::json const & config) {
    nlohmann::json obj = config.is_object() ? config : nlohmann::json::object();
    if (!obj.contains("width") && obj.contains("image_width")) {
        obj["width"] = obj["image_width"];
    }
    if (!obj.contains("height") && obj.contains("image_height")) {
        obj["height"] = obj["image_height"];
    }
    return obj;
}

hdf5::HDF5FlatUnsignedOptions makeFlatUnsignedOptions(
        std::string const & file_path,
        std::string const & data_key,
        int sweep_row) {
    return hdf5::HDF5FlatUnsignedOptions{
            .filepath = file_path,
            .key = data_key,
            .sweep_row = sweep_row};
}

}// namespace

bool HDF5Loader::supportsDataType(DM_DataType data_type) const {
    using enum DM_DataType;
    switch (data_type) {
        case Mask:
        case Line:
        case DigitalEvent:
        case DigitalInterval:
        case Analog:
        case Time:
        case Media:
            return true;
        default:
            return false;
    }
}

LoadResult HDF5Loader::loadData(
        std::string const & file_path,
        DM_DataType data_type,
        nlohmann::json const & config) const {
    try {
        using enum DM_DataType;
        if (data_type == Mask) {
            return loadMaskData(file_path, config);
        }
        if (data_type == Line) {
            return loadLineData(file_path, config);
        }
        if (data_type == DigitalEvent) {
            return loadDigitalEventData(file_path, config);
        }
        if (data_type == DigitalInterval) {
            return loadDigitalIntervalData(file_path, config);
        }
        if (data_type == Analog) {
            return loadAnalogData(file_path, config);
        }
        if (data_type == Time) {
            return loadIdentityTimeFrameData(file_path, config);
        }
        if (data_type == Media) {
            return loadMediaData(file_path, config);
        }
        return LoadResult("Unsupported data type for HDF5 loader");
    } catch (std::exception const & e) {
        return LoadResult("HDF5 loading error: " + std::string(e.what()));
    }
}

std::optional<std::string> HDF5Loader::validateLoadConfig(
        IFormatLoader const & loader,
        std::string const & format,
        DM_DataType data_type,
        nlohmann::json const & config) {
    using enum DM_DataType;
    switch (data_type) {
        case Mask:
            return io::validateLoadConfig<HDF5MaskLoadFormat>(
                    loader, format, data_type, normalizeImageSizeConfig(config), "HDF5MaskLoader");
        case Line:
            return io::validateLoadConfig<HDF5LineLoadFormat>(
                    loader, format, data_type, normalizeImageSizeConfig(config), "HDF5LineLoader");
        case DigitalEvent:
            return io::validateLoadConfig<HDF5DigitalEventLoadFormat>(
                    loader, format, data_type, config, "HDF5DigitalEventLoader",
                    [](HDF5DigitalEventLoadFormat const & fmt) -> std::optional<std::string> {
                        bool const has_bitpacked = !fmt.data_key.empty();
                        bool const has_parallel = !fmt.time_key.empty() || !fmt.event_key.empty();
                        if (has_bitpacked && has_parallel) {
                            return "HDF5 DigitalEvent loader: specify either 'data_key' (bit-packed) or "
                                   "'time_key'/'event_key' (parallel arrays), not both";
                        }
                        if (has_bitpacked) {
                            return std::nullopt;
                        }
                        if (fmt.time_key.empty()) {
                            return "HDF5 DigitalEvent loader requires 'time_key' (or 'data_key') in config";
                        }
                        if (fmt.event_key.empty()) {
                            return "HDF5 DigitalEvent loader requires 'event_key' in config";
                        }
                        if (fmt.scale_divide && fmt.scale == 0.0) {
                            return "HDF5 DigitalEvent loader: 'scale' must be non-zero when scale_divide is true";
                        }
                        return std::nullopt;
                    });
        case DigitalInterval:
            return io::validateLoadConfig<HDF5DigitalIntervalLoadFormat>(
                    loader, format, data_type, config, "HDF5DigitalIntervalLoader",
                    [](HDF5DigitalIntervalLoadFormat const & fmt) -> std::optional<std::string> {
                        if (fmt.data_key.empty()) {
                            return "HDF5 bit-packed DigitalInterval loader requires 'data_key' in config";
                        }
                        return std::nullopt;
                    });
        case Time:
            return io::validateLoadConfig<HDF5TimeFrameLoadFormat>(
                    loader, format, data_type, config, "HDF5TimeFrameLoader",
                    [](HDF5TimeFrameLoadFormat const & fmt) -> std::optional<std::string> {
                        if (fmt.data_key.empty()) {
                            return "HDF5 identity TimeFrame loader requires 'data_key' in config";
                        }
                        return std::nullopt;
                    });
        case Analog:
            return io::validateLoadConfig<HDF5AnalogLoadFormat>(
                    loader, format, data_type, config, "HDF5AnalogLoader",
                    [](HDF5AnalogLoadFormat const & fmt) -> std::optional<std::string> {
                        if (fmt.time_key.empty()) {
                            return "HDF5 Analog loader requires 'time_key' in config";
                        }
                        if (fmt.value_key.empty()) {
                            return "HDF5 Analog loader requires 'value_key' in config";
                        }
                        if (fmt.scale_divide && fmt.scale == 0.0) {
                            return "HDF5 Analog loader: 'scale' must be non-zero when scale_divide is true";
                        }
                        return std::nullopt;
                    });
        case Media:
            return io::validateLoadConfig<HDF5MediaLoadFormat>(
                    loader, format, data_type, config, "HDF5MediaLoader",
                    [](HDF5MediaLoadFormat const & fmt) -> std::optional<std::string> {
                        if (fmt.data_key.empty()) {
                            return "HDF5 Media loader requires non-empty 'data_key' in config";
                        }
                        return std::nullopt;
                    });
        default:
            return "Unsupported data type for HDF5 loader";
    }
}

LoadResult HDF5Loader::loadMaskData(
        std::string const & file_path,
        nlohmann::json const & config) {
    try {
        HDF5MaskLoadFormat fmt;
        if (auto err = parseAndValidateFormat(normalizeImageSizeConfig(config), fmt, "HDF5MaskLoader")) {
            return LoadResult(*err);
        }

        // Load data using HDF5 utilities
        auto frames = Loader::read_array_hdf5({.filepath = file_path, .key = fmt.frame_key});
        auto x_coords = Loader::read_ragged_hdf5({.filepath = file_path, .key = fmt.x_key});
        auto y_coords = Loader::read_ragged_hdf5({.filepath = file_path, .key = fmt.y_key});

        if (frames.empty() && x_coords.empty() && y_coords.empty()) {
            return LoadResult("No data found in HDF5 file: " + file_path);
        }

        // Stage MaskData via unbound builder
        auto builder = MaskData::builder();
        builder.reserve(frames.size());

        for (std::size_t i = 0; i < frames.size(); i++) {
            TimeFrameIndex const frame_idx{frames[i]};

            if (i < x_coords.size() && i < y_coords.size()) {
                Mask2D mask_points;

                auto const & x_vec = x_coords[i];
                auto const & y_vec = y_coords[i];

                size_t const min_size = std::min(x_vec.size(), y_vec.size());
                for (size_t j = 0; j < min_size; j++) {
                    mask_points.push_back(Point2D<uint32_t>(
                            static_cast<uint32_t>(x_vec[j]),
                            static_cast<uint32_t>(y_vec[j])));
                }

                if (!mask_points.empty()) {
                    builder.append(frame_idx, std::move(mask_points));
                }
            }
        }

        auto mask_data = std::move(builder).build();

        if (fmt.width.has_value() && fmt.height.has_value()) {
            mask_data->setImageSize(ImageSize{.width = fmt.width->value, .height = fmt.height->value});
        }

        std::cout << "HDF5 mask loading complete: " << frames.size() << " frames loaded" << std::endl;

        return LoadResult(std::move(mask_data));

    } catch (std::exception const & e) {
        return LoadResult("Error loading HDF5 mask data: " + std::string(e.what()));
    }
}

LoadResult HDF5Loader::loadLineData(
        std::string const & file_path,
        nlohmann::json const & config) {
    try {
        HDF5LineLoadFormat fmt;
        if (auto err = parseAndValidateFormat(normalizeImageSizeConfig(config), fmt, "HDF5LineLoader")) {
            return LoadResult(*err);
        }

        // Load data using HDF5 utilities
        auto frames = Loader::read_array_hdf5({.filepath = file_path, .key = fmt.frame_key});
        auto x_coords = Loader::read_ragged_hdf5({.filepath = file_path, .key = fmt.x_key});
        auto y_coords = Loader::read_ragged_hdf5({.filepath = file_path, .key = fmt.y_key});

        if (frames.empty() && x_coords.empty() && y_coords.empty()) {
            return LoadResult("No data found in HDF5 file: " + file_path);
        }

        // Stage LineData via unbound builder
        auto builder = LineData::builder();
        builder.reserve(frames.size());

        for (std::size_t i = 0; i < frames.size(); i++) {
            TimeFrameIndex const frame_idx{frames[i]};

            if (i < x_coords.size() && i < y_coords.size()) {
                Line2D line;

                auto const & x_vec = x_coords[i];
                auto const & y_vec = y_coords[i];

                size_t const min_size = std::min(x_vec.size(), y_vec.size());
                for (size_t j = 0; j < min_size; j++) {
                    line.push_back(Point2D<float>(x_vec[j], y_vec[j]));
                }

                if (!line.empty()) {
                    builder.append(frame_idx, std::move(line));
                }
            }
        }

        auto line_data = std::move(builder).build();

        if (fmt.width.has_value() && fmt.height.has_value()) {
            line_data->setImageSize(ImageSize{.width = fmt.width->value, .height = fmt.height->value});
        }

        std::cout << "HDF5 line loading complete: " << frames.size() << " frames loaded" << std::endl;

        return LoadResult(std::move(line_data));

    } catch (std::exception const & e) {
        return LoadResult("Error loading HDF5 line data: " + std::string(e.what()));
    }
}

LoadResult HDF5Loader::loadDigitalEventData(
        std::string const & file_path,
        nlohmann::json const & config) {
    try {
        HDF5DigitalEventLoadFormat fmt;
        if (auto err = parseAndValidateFormat(config, fmt, "HDF5DigitalEventLoader")) {
            return LoadResult(*err);
        }

        bool const has_bitpacked = !fmt.data_key.empty();
        bool const has_parallel = !fmt.time_key.empty() || !fmt.event_key.empty();

        if (has_bitpacked && has_parallel) {
            return LoadResult(
                    "HDF5 DigitalEvent loader: specify either 'data_key' (bit-packed) or "
                    "'time_key'/'event_key' (parallel arrays), not both");
        }

        if (has_bitpacked) {
            return loadBitPackedDigitalEventData(file_path, config);
        }

        if (fmt.time_key.empty()) {
            return LoadResult("HDF5 DigitalEvent loader requires 'time_key' (or 'data_key') in config");
        }
        if (fmt.event_key.empty()) {
            return LoadResult("HDF5 DigitalEvent loader requires 'event_key' in config");
        }
        if (fmt.scale_divide && fmt.scale == 0.0) {
            return LoadResult("HDF5 DigitalEvent loader: 'scale' must be non-zero when scale_divide is true");
        }

        // Load time values (float64/double)
        auto time_values = hdf5::load_array<double>({.filepath = file_path, .key = fmt.time_key});

        // Load event indicators (also as double since they're stored as float64)
        auto event_indicators = hdf5::load_array<double>({.filepath = file_path, .key = fmt.event_key});

        if (time_values.empty()) {
            return LoadResult("No time data found in HDF5 file at key: " + fmt.time_key);
        }

        if (time_values.size() != event_indicators.size()) {
            return LoadResult("HDF5 DigitalEvent: time_key and event_key arrays must have same length. "
                              "time_key has " +
                              std::to_string(time_values.size()) + " elements, "
                                                                   "event_key has " +
                              std::to_string(event_indicators.size()) + " elements.");
        }

        // Extract events where indicator is 1 (non-zero)
        std::vector<TimeFrameIndex> event_times;
        event_times.reserve(time_values.size());// Upper bound

        for (size_t i = 0; i < time_values.size(); ++i) {
            // Check if this is an event (indicator > 0.5 to handle floating point)
            if (event_indicators[i] > 0.5) {
                double scaled_time = time_values[i];

                // Apply scaling
                if (fmt.scale_divide) {
                    scaled_time /= fmt.scale;
                } else {
                    scaled_time *= fmt.scale;
                }

                // Convert to integer frame index (round to nearest)
                auto frame_idx = static_cast<int64_t>(std::round(scaled_time));
                event_times.emplace_back(frame_idx);
            }
        }

        // Create DigitalEventSeries from the event times
        auto event_series = std::make_shared<DigitalEventSeries>(std::move(event_times));

        std::cout << "HDF5 DigitalEvent loading complete: " << event_series->size()
                  << " events loaded from " << time_values.size() << " time points" << std::endl;

        return LoadResult(std::move(event_series));

    } catch (std::exception const & e) {
        return LoadResult("Error loading HDF5 DigitalEvent data: " + std::string(e.what()));
    }
}

LoadResult HDF5Loader::loadDigitalIntervalData(
        std::string const & file_path,
        nlohmann::json const & config) {
    return loadBitPackedDigitalIntervalData(file_path, config);
}

LoadResult HDF5Loader::loadBitPackedDigitalEventData(
        std::string const & file_path,
        nlohmann::json const & config) {
    try {
        HDF5DigitalEventLoadFormat fmt;
        if (auto err = parseAndValidateFormat(config, fmt, "HDF5DigitalEventLoader")) {
            return LoadResult(*err);
        }
        if (fmt.data_key.empty()) {
            return LoadResult("HDF5 bit-packed DigitalEvent loader requires 'data_key' in config");
        }

        auto const samples = hdf5::load_flat_unsigned_array(
                makeFlatUnsignedOptions(file_path, fmt.data_key, fmt.sweep_row.value));
        if (samples.empty()) {
            return LoadResult("No bit-packed digital data found in HDF5 file at key: " + fmt.data_key);
        }

        auto const digital_data = Loader::extractDigitalData(samples, fmt.channel.value);
        auto const events = Loader::extractEvents(
                digital_data, std::string(toTransitionString(fmt.transition)));

        auto event_series = std::make_shared<DigitalEventSeries>(events);
        std::cout << "HDF5 bit-packed DigitalEvent loading complete: " << event_series->size()
                  << " events loaded from " << samples.size() << " samples" << std::endl;

        return LoadResult(std::move(event_series));
    } catch (std::exception const & e) {
        return LoadResult("Error loading HDF5 bit-packed DigitalEvent data: " + std::string(e.what()));
    }
}

LoadResult HDF5Loader::loadBitPackedDigitalIntervalData(
        std::string const & file_path,
        nlohmann::json const & config) {
    try {
        HDF5DigitalIntervalLoadFormat fmt;
        if (auto err = parseAndValidateFormat(config, fmt, "HDF5DigitalIntervalLoader")) {
            return LoadResult(*err);
        }
        if (fmt.data_key.empty()) {
            return LoadResult("HDF5 bit-packed DigitalInterval loader requires 'data_key' in config");
        }

        auto const samples = hdf5::load_flat_unsigned_array(
                makeFlatUnsignedOptions(file_path, fmt.data_key, fmt.sweep_row.value));
        if (samples.empty()) {
            return LoadResult("No bit-packed digital data found in HDF5 file at key: " + fmt.data_key);
        }

        auto const digital_data = Loader::extractDigitalData(samples, fmt.channel.value);
        auto const interval_pairs = Loader::extractIntervals(
                digital_data, std::string(toTransitionString(fmt.transition)));

        auto interval_series = std::make_shared<DigitalIntervalSeries>(interval_pairs);
        std::cout << "HDF5 bit-packed DigitalInterval loading complete: " << interval_series->size()
                  << " intervals loaded from " << samples.size() << " samples" << std::endl;

        return LoadResult(std::move(interval_series));
    } catch (std::exception const & e) {
        return LoadResult("Error loading HDF5 bit-packed DigitalInterval data: " + std::string(e.what()));
    }
}

LoadResult HDF5Loader::loadIdentityTimeFrameData(
        std::string const & file_path,
        nlohmann::json const & config) {
    try {
        HDF5TimeFrameLoadFormat fmt;
        if (auto err = parseAndValidateFormat(config, fmt, "HDF5TimeFrameLoader")) {
            return LoadResult(*err);
        }
        if (fmt.data_key.empty()) {
            return LoadResult("HDF5 identity TimeFrame loader requires 'data_key' in config");
        }

        auto const sample_count = hdf5::get_identity_sample_count(
                makeFlatUnsignedOptions(file_path, fmt.data_key, fmt.sweep_row.value));
        if (!sample_count.has_value() || *sample_count == 0) {
            return LoadResult("Could not determine sample count for HDF5 dataset: " + fmt.data_key);
        }

        std::vector<int> times(*sample_count);
        std::ranges::iota(times, 0);
        auto timeframe = std::make_shared<TimeFrame>(times);

        std::cout << "HDF5 identity TimeFrame loading complete: " << times.size()
                  << " ticks from dataset " << fmt.data_key << std::endl;

        return LoadResult(std::move(timeframe));
    } catch (std::exception const & e) {
        return LoadResult("Error loading HDF5 identity TimeFrame: " + std::string(e.what()));
    }
}

LoadResult HDF5Loader::loadAnalogData(
        std::string const & file_path,
        nlohmann::json const & config) {
    try {
        HDF5AnalogLoadFormat fmt;
        if (auto err = parseAndValidateFormat(config, fmt, "HDF5AnalogLoader")) {
            return LoadResult(*err);
        }

        if (fmt.time_key.empty()) {
            return LoadResult("HDF5 Analog loader requires 'time_key' in config");
        }
        if (fmt.value_key.empty()) {
            return LoadResult("HDF5 Analog loader requires 'value_key' in config");
        }
        if (fmt.scale_divide && fmt.scale == 0.0) {
            return LoadResult("HDF5 Analog loader: 'scale' must be non-zero when scale_divide is true");
        }

        // Load time values (float64/double)
        auto time_values = hdf5::load_array<double>({.filepath = file_path, .key = fmt.time_key});

        // Load analog values (float64/double, will be converted to float)
        auto analog_values = hdf5::load_array<double>({.filepath = file_path, .key = fmt.value_key});

        if (time_values.empty()) {
            return LoadResult("No time data found in HDF5 file at key: " + fmt.time_key);
        }

        if (analog_values.empty()) {
            return LoadResult("No analog data found in HDF5 file at key: " + fmt.value_key);
        }

        if (time_values.size() != analog_values.size()) {
            return LoadResult("HDF5 Analog: time_key and value_key arrays must have same length. "
                              "time_key has " +
                              std::to_string(time_values.size()) + " elements, "
                                                                   "value_key has " +
                              std::to_string(analog_values.size()) + " elements.");
        }

        // Build vectors for AnalogTimeSeries construction
        std::vector<TimeFrameIndex> time_indices;
        std::vector<float> values;
        time_indices.reserve(time_values.size());
        values.reserve(analog_values.size());

        for (size_t i = 0; i < time_values.size(); ++i) {
            double scaled_time = time_values[i];

            // Apply scaling
            if (fmt.scale_divide) {
                scaled_time /= fmt.scale;
            } else {
                scaled_time *= fmt.scale;
            }

            // Convert to integer frame index (round to nearest)
            auto frame_idx = static_cast<int64_t>(std::round(scaled_time));
            time_indices.emplace_back(frame_idx);

            // Convert double to float for analog value
            values.push_back(static_cast<float>(analog_values[i]));
        }

        // Create AnalogTimeSeries from time indices and values
        auto analog_series = std::make_shared<AnalogTimeSeries>(std::move(values), std::move(time_indices));

        std::cout << "HDF5 Analog loading complete: " << analog_series->getAnalogTimeSeries().size()
                  << " samples loaded" << std::endl;

        return LoadResult(std::move(analog_series));

    } catch (std::exception const & e) {
        return LoadResult("Error loading HDF5 Analog data: " + std::string(e.what()));
    }
}

LoadResult HDF5Loader::loadMediaData(
        std::string const & file_path,
        nlohmann::json const & config) {
    try {
        HDF5MediaLoadFormat fmt;
        if (auto err = parseAndValidateFormat(config, fmt, "HDF5MediaLoader")) {
            return LoadResult(*err);
        }
        if (fmt.data_key.empty()) {
            return LoadResult("HDF5 Media loader requires non-empty 'data_key' in config");
        }

        auto media = std::make_shared<MediaData>(
                MediaStorageWrapper{HDF5MediaStorage{fmt.data_key}});
        media->LoadMedia(file_path);
        if (media->getTotalFrameCount() <= 0) {
            return LoadResult("HDF5 Media loader: failed to load 3D uint16 dataset '" +
                              fmt.data_key + "' from: " + file_path);
        }

        return LoadResult(std::move(media));
    } catch (std::exception const & e) {
        return LoadResult("Error loading HDF5 Media data: " + std::string(e.what()));
    }
}

// Note: HDF5 registration is now handled by the LoaderRegistration system
// The HDF5FormatLoader wraps this class for the new registry system

// Keep this function for backward compatibility - some code may still call it
extern "C" void ensure_hdf5_loader_registration() {
    // This function does nothing but ensures the object file is linked
    // Registration is now handled automatically by LoaderRegistration
}
