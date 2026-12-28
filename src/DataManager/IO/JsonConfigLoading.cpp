/**
 * @file JsonConfigLoading.cpp
 * @brief Implementation of JSON workspace data loading, derived clock setup, and V1 pipeline execution.
 */
#include "DataManager/IO/JsonConfigLoading.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "IO/formats/CSV/points/Point_Data_CSV.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "transforms/TransformPipeline.hpp"
#include "transforms/TransformRegistry.hpp"
#include "utils/DerivedTimeFrame.hpp"
#include "utils/JsonDataLoadExpansion.hpp"

#include "nlohmann/json.hpp"
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <regex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

using nlohmann::json;

namespace {

JsonPythonEnvironmentConfigurator & jsonPythonEnvironmentConfigurator() {
    static JsonPythonEnvironmentConfigurator configurator;
    return configurator;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void recordLoadedFileSource(
        DataManager * dm,
        std::string const & data_key,
        std::string const & file_path,
        json const & item) {
    if (dm == nullptr) {
        return;
    }
    EntityRegistry * reg = dm->getEntityRegistry();
    if (reg == nullptr) {
        return;
    }
    EntityId const cid = dm->resolveDataKey(data_key);
    if (!cid.isValid()) {
        return;
    }

    reg->setFileOrigin(
            cid,
            Neuralyzer::Entity::Lineage::FileOriginRecord{
                    .filepath = file_path,
                    .format = item.value("format", std::string{}),
                    .data_type = item.value("data_type", std::string{}),
                    .load_params_json = item.dump()});
}

bool isDeclaredClockAvailable(
        DataManager * dm,
        std::string const & clock_name,
        std::unordered_set<std::string> const & declared_clock_names) {
    assert(dm != nullptr && "isDeclaredClockAvailable: dm must not be null");

    if (dm->getTime(TimeKey(clock_name)) != nullptr) {
        return true;
    }

    return declared_clock_names.contains(clock_name);
}

TimeKey resolveRegistrationTimeKey(
        DataManager * dm,
        json const & item,
        std::unordered_set<std::string> const & declared_clock_names) {
    if (!item.contains("clock") || !item["clock"].is_string()) {
        return TimeKey("time");
    }

    std::string const clock_name = item["clock"].get<std::string>();
    if (!isDeclaredClockAvailable(dm, clock_name, declared_clock_names)) {
        return TimeKey("time");
    }

    return TimeKey(clock_name);
}

bool tryRegistryThenLegacyLoad(
        DataManager * dm,
        std::string const & file_path,
        DM_DataType data_type,
        nlohmann::json const & item,
        std::string const & name,
        TimeKey const & registration_time_key,
        std::vector<DataInfo> & data_info_list) {
    if (item.contains("format")) {
        std::string const format = item["format"];

        LoaderRegistry & registry = LoaderRegistry::getInstance();
        if (registry.isFormatSupported(format, data_type)) {
            std::cout << "Using registry loader for " << name << " (format: " << format << ")" << std::endl;

            LoadResult result = registry.tryLoad(format, data_type, file_path, item);
            if (result.success) {
                switch (data_type) {
                    case DM_DataType::Line: {
                        if (std::holds_alternative<std::shared_ptr<LineData>>(result.data)) {
                            auto line_data = std::get<std::shared_ptr<LineData>>(result.data);
                            dm->setData<LineData>(name, line_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);
                            std::string const color = item.value("color", "0000FF");
                            data_info_list.push_back({name, "LineData", color});
                        }
                        break;
                    }
                    case DM_DataType::Mask: {
                        if (std::holds_alternative<std::shared_ptr<MaskData>>(result.data)) {
                            auto mask_data = std::get<std::shared_ptr<MaskData>>(result.data);
                            dm->setData<MaskData>(name, mask_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);
                            std::string const color = item.value("color", "0000FF");
                            data_info_list.push_back({name, "MaskData", color});
                        }
                        break;
                    }
                    case DM_DataType::Analog: {
                        if (std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(result.data)) {
                            auto analog_data = std::get<std::shared_ptr<AnalogTimeSeries>>(result.data);
                            std::string const & channel_name = name;
                            dm->setData<AnalogTimeSeries>(channel_name, analog_data, registration_time_key);
                            recordLoadedFileSource(dm, channel_name, file_path, item);
                        }
                        break;
                    }
                    case DM_DataType::DigitalEvent: {
                        if (std::holds_alternative<std::shared_ptr<DigitalEventSeries>>(result.data)) {
                            auto event_data = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);
                            std::string const & channel_name = name;
                            dm->setData<DigitalEventSeries>(channel_name, event_data, registration_time_key);
                            recordLoadedFileSource(dm, channel_name, file_path, item);
                        }
                        break;
                    }
                    case DM_DataType::DigitalInterval: {
                        if (std::holds_alternative<std::shared_ptr<DigitalIntervalSeries>>(result.data)) {
                            auto interval_data = std::get<std::shared_ptr<DigitalIntervalSeries>>(result.data);
                            dm->setData<DigitalIntervalSeries>(name, interval_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);
                        }
                        break;
                    }
                    case DM_DataType::Points: {
                        if (std::holds_alternative<std::shared_ptr<PointData>>(result.data)) {
                            auto point_data = std::get<std::shared_ptr<PointData>>(result.data);
                            dm->setData<PointData>(name, point_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);
                            std::string const color = item.value("color", "#0000FF");
                            data_info_list.push_back({name, "PointData", color});
                        }
                        break;
                    }
                    case DM_DataType::Tensor: {
                        if (std::holds_alternative<std::shared_ptr<TensorData>>(result.data)) {
                            auto tensor_data = std::get<std::shared_ptr<TensorData>>(result.data);
                            dm->setData<TensorData>(name, tensor_data, registration_time_key);
                            recordLoadedFileSource(dm, name, file_path, item);
                        }
                        break;
                    }
                    case DM_DataType::Time: {
                        if (std::holds_alternative<std::shared_ptr<TimeFrame>>(result.data)) {
                            auto timeframe = std::get<std::shared_ptr<TimeFrame>>(result.data);
                            dm->setTime(TimeKey(name), timeframe, true, ContainerOrigin::LoadedFromFile);
                        }
                        break;
                    }
                    default:
                        std::cerr << "Registry loaded unsupported data type: " << static_cast<int>(data_type) << std::endl;
                        return false;
                }

                return true;
            }
            std::cout << "Registry loading failed for " << name << ": " << result.error_message
                      << ", falling back to legacy loader" << std::endl;
        }
    }

    return false;
}

bool tryBatchLoadFromRegistry(
        DataManager * dm,
        std::string const & file_path,
        DM_DataType data_type,
        nlohmann::json const & item,
        std::string const & name,
        TimeKey const & registration_time_key,
        std::vector<std::string> * loaded_keys = nullptr) {
    if (!item.contains("format")) {
        return false;
    }

    std::string const format = item["format"];
    LoaderRegistry & registry = LoaderRegistry::getInstance();
    auto const io_data_type = data_type;

    if (!registry.isBatchLoadingSupported(format, io_data_type)) {
        return false;
    }

    if (data_type == DM_DataType::DigitalInterval) {
        bool const all_columns = item.value("all_columns", false);
        if (!all_columns) {
            return false;
        }
    }

    if (data_type == DM_DataType::DigitalEvent) {
        bool const multi_file = item.value("multi_file", false) || format == "csv_multi";
        bool const has_identifier = item.contains("identifier_column") && item["identifier_column"].get<int>() >= 0;
        bool const has_label = item.contains("label_column") && item["label_column"].get<int>() >= 0;
        if (!multi_file && !has_identifier && !has_label) {
            return false;
        }
    }

    std::cout << "Using batch loading for " << name << " (format: " << format << ")" << std::endl;

    BatchLoadResult batch_result = registry.tryLoadBatch(format, io_data_type, file_path, item);
    if (!batch_result.success) {
        std::cout << "Batch loading failed for " << name << ": " << batch_result.error_message
                  << ", falling back to legacy loader" << std::endl;
        return false;
    }

    for (std::size_t i = 0; i < batch_result.results.size(); ++i) {
        auto const & result = batch_result.results[i];
        if (!result.success) {
            std::cerr << "Batch item " << i << " failed: " << result.error_message << std::endl;
            continue;
        }

        std::string channel_name;
        if (item.value("multi_file", false) || format == "csv_multi") {
            if (item.value("append_filename", false) && !result.name.empty()) {
                channel_name = name + "_" + result.name;
            } else {
                channel_name = name + "_" + std::to_string(i);
            }
        } else if (batch_result.results.size() == 1) {
            channel_name = name;
        } else if (!result.name.empty()) {
            channel_name = name + "_" + result.name;
        } else {
            channel_name = name + "_" + std::to_string(i);
        }

        switch (data_type) {
            case DM_DataType::Analog: {
                if (std::holds_alternative<std::shared_ptr<TensorData>>(result.data)) {
                    auto tensor_data = std::get<std::shared_ptr<TensorData>>(result.data);
                    dm->setData<TensorData>(name, tensor_data, registration_time_key);
                    recordLoadedFileSource(dm, name, file_path, item);
                    if (loaded_keys != nullptr) {
                        loaded_keys->push_back(name);
                    }
                } else if (std::holds_alternative<std::shared_ptr<AnalogTimeSeries>>(result.data)) {
                    auto analog_data = std::get<std::shared_ptr<AnalogTimeSeries>>(result.data);
                    dm->setData<AnalogTimeSeries>(channel_name, analog_data, registration_time_key);
                    recordLoadedFileSource(dm, channel_name, file_path, item);
                    if (loaded_keys != nullptr) {
                        loaded_keys->push_back(channel_name);
                    }
                }
                break;
            }
            case DM_DataType::DigitalEvent: {
                if (std::holds_alternative<std::shared_ptr<DigitalEventSeries>>(result.data)) {
                    auto event_data = std::get<std::shared_ptr<DigitalEventSeries>>(result.data);
                    dm->setData<DigitalEventSeries>(channel_name, event_data, registration_time_key);
                    recordLoadedFileSource(dm, channel_name, file_path, item);
                    if (loaded_keys != nullptr) {
                        loaded_keys->push_back(channel_name);
                    }
                }
                break;
            }
            case DM_DataType::Points: {
                if (std::holds_alternative<std::shared_ptr<PointData>>(result.data)) {
                    auto point_data = std::get<std::shared_ptr<PointData>>(result.data);
                    dm->setData<PointData>(channel_name, point_data, registration_time_key);
                    recordLoadedFileSource(dm, channel_name, file_path, item);
                    if (loaded_keys != nullptr) {
                        loaded_keys->push_back(channel_name);
                    }
                }
                break;
            }
            case DM_DataType::DigitalInterval: {
                if (std::holds_alternative<std::shared_ptr<DigitalIntervalSeries>>(result.data)) {
                    auto interval_data = std::get<std::shared_ptr<DigitalIntervalSeries>>(result.data);
                    dm->setData<DigitalIntervalSeries>(channel_name, interval_data, registration_time_key);
                    recordLoadedFileSource(dm, channel_name, file_path, item);
                    if (loaded_keys != nullptr) {
                        loaded_keys->push_back(channel_name);
                    }
                }
                break;
            }
            default:
                std::cerr << "Batch loading not supported for data type: "
                          << static_cast<int>(data_type) << std::endl;
                break;
        }
    }

    std::cout << "Batch loaded " << batch_result.results.size() << " objects for " << name << std::endl;
    return true;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::optional<std::string> processFilePath(
        std::string const & file_path,
        std::string const & base_path) {
    std::filesystem::path const base(base_path);
    std::filesystem::path full_path = file_path;

    if (file_path.find('*') != std::string::npos) {
        std::string const pattern = std::regex_replace(full_path.string(), std::regex("\\*"), ".*");
        std::regex const regex_pattern(pattern);

        for (auto const & entry: std::filesystem::directory_iterator(base)) {
            std::cout << "Checking " << entry.path().string() << " with full path " << full_path << std::endl;
            if (std::regex_match(entry.path().string(), regex_pattern)) {
                std::cout << "Loading file " << entry.path().string() << std::endl;
                return entry.path().string();
            }
        }
        return std::nullopt;
    }

    if (!std::filesystem::path(file_path).is_absolute()) {
        full_path = base / file_path;
    }
    if (std::filesystem::exists(full_path)) {
        std::cout << "Loading file " << full_path.string() << std::endl;
        return full_path.string();
    }
    return std::nullopt;
}

bool checkRequiredFields(json const & item, std::vector<std::string> const & requiredFields) {
    for (auto const & field: requiredFields) {
        if (!item.contains(field)) {
            std::cerr << "Error: Missing required field \"" << field << "\" in JSON item." << std::endl;
            return false;
        }
    }
    return true;
}

std::string substituteVariablesInJsonString(
        std::string const & json_str,
        std::map<std::string, std::string> const & variables) {
    std::string result = json_str;
    std::string::size_type pos = 0;
    while ((pos = result.find("${", pos)) != std::string::npos) {
        auto const end = result.find('}', pos + 2);
        if (end == std::string::npos) {
            pos += 2;
            continue;
        }
        auto const name = result.substr(pos + 2, end - pos - 2);
        std::string value;
        bool resolved = false;
        if (auto const it = variables.find(name); it != variables.end()) {
            value = it->second;
            resolved = true;
        }
        if (!resolved) {
            // NOLINTNEXTLINE(concurrency-mt-unsafe) -- single-threaded data loading path
            if (char const * env_val = std::getenv(name.c_str()); env_val != nullptr) {
                value = env_val;
                resolved = true;
            }
        }
        if (resolved) {
            std::ranges::replace(value, '\\', '/');
            result.replace(pos, end - pos + 1, value);
            pos += value.size();
        } else {
            pos = end + 1;
        }
    }
    return result;
}

struct MediaTimeFallbackCandidate {
    std::string key;
    int frame_count{0};
    bool is_video{false};
};

std::optional<MediaTimeFallbackCandidate> selectMediaForTimeFallback(DataManager & dm) {
    std::vector<MediaTimeFallbackCandidate> candidates;
    for (auto const & key: dm.getKeys<MediaData>()) {
        auto media = dm.getData<MediaData>(key);
        if (!media) {
            continue;
        }
        int const frame_count = media->getTotalFrameCount();
        if (frame_count <= 0) {
            continue;
        }
        candidates.push_back({key, frame_count, media->getMediaType() == MediaData::MediaType::Video});
    }

    if (candidates.empty()) {
        return std::nullopt;
    }

    auto const pick_best = [](std::vector<MediaTimeFallbackCandidate> const & pool)
            -> std::optional<MediaTimeFallbackCandidate> {
        if (pool.empty()) {
            return std::nullopt;
        }
        auto const * best = &pool.front();
        for (auto const & candidate: pool) {
            if (candidate.frame_count > best->frame_count) {
                best = &candidate;
            }
        }
        return *best;
    };

    std::vector<MediaTimeFallbackCandidate> media_key_pool;
    for (auto const & candidate: candidates) {
        if (candidate.key == "media") {
            media_key_pool.push_back(candidate);
        }
    }
    if (!media_key_pool.empty()) {
        return pick_best(media_key_pool);
    }

    std::vector<MediaTimeFallbackCandidate> video_pool;
    for (auto const & candidate: candidates) {
        if (candidate.is_video) {
            video_pool.push_back(candidate);
        }
    }
    if (!video_pool.empty()) {
        auto const chosen = pick_best(video_pool);
        if (video_pool.size() > 1 && chosen.has_value()) {
            spdlog::warn(
                    "ensureDefaultTimeFrameFallback: multiple video media keys found; using '{}' "
                    "({} frames) for default 'time' TimeFrame",
                    chosen->key,
                    chosen->frame_count);
        }
        return chosen;
    }

    auto const chosen = pick_best(candidates);
    if (candidates.size() > 1 && chosen.has_value()) {
        spdlog::warn(
                "ensureDefaultTimeFrameFallback: multiple media keys found; using '{}' "
                "({} frames) for default 'time' TimeFrame",
                chosen->key,
                chosen->frame_count);
    }
    return chosen;
}

bool parseDeclaredClockNames(json const & clocks_json, std::vector<std::string> & out) {
    if (!clocks_json.is_array()) {
        std::cerr << "Error: 'clocks' must be a JSON array of clock names" << std::endl;
        return false;
    }

    for (auto const & entry: clocks_json) {
        if (!entry.is_string()) {
            std::cerr << "Error: each entry in 'clocks' must be a string" << std::endl;
            return false;
        }
        out.push_back(entry.get<std::string>());
    }
    return true;
}

bool registerDeclaredClocks(DataManager * dm, std::vector<std::string> const & clock_names) {
    assert(dm != nullptr && "registerDeclaredClocks: dm must not be null");

    for (auto const & name: clock_names) {
        auto const existing = dm->getTime(TimeKey(name));
        if (existing) {
            if (existing->getTotalFrameCount() > 0) {
                std::cerr << "Error: Cannot forward-declare clock '" << name
                          << "' because a populated TimeFrame already exists" << std::endl;
                return false;
            }
            continue;
        }

        if (!dm->setTime(TimeKey(name), std::make_shared<TimeFrame>(), false)) {
            return false;
        }
    }
    return true;
}

bool validateDeclaredClocks(DataManager & dm, std::vector<std::string> const & clock_names) {
    for (auto const & name: clock_names) {
        auto const timeframe = dm.getTime(TimeKey(name));
        if (!timeframe) {
            std::cerr << "Error: Declared clock '" << name << "' was not registered" << std::endl;
            return false;
        }
        if (timeframe->getTotalFrameCount() == 0) {
            std::cerr << "Error: Declared clock '" << name << "' was not populated during load" << std::endl;
            return false;
        }
    }
    return true;
}

}// namespace

void setJsonPythonEnvironmentConfigurator(JsonPythonEnvironmentConfigurator configurator) {
    jsonPythonEnvironmentConfigurator() = std::move(configurator);
}

void clearJsonPythonEnvironmentConfigurator() {
    jsonPythonEnvironmentConfigurator() = nullptr;
}

bool ensureDefaultTimeFrameFallback(DataManager & dm) {
    auto const time_tf = dm.getTime(TimeKey("time"));
    if (!time_tf || time_tf->getTotalFrameCount() > 0) {
        return false;
    }

    auto const chosen = selectMediaForTimeFallback(dm);
    if (!chosen) {
        return false;
    }

    std::vector<int> times(static_cast<std::size_t>(chosen->frame_count));
    std::ranges::iota(times, 0);

    auto new_timeframe = std::make_shared<TimeFrame>(times);
    if (!dm.setTime(TimeKey("time"), new_timeframe, true)) {
        spdlog::error(
                "ensureDefaultTimeFrameFallback: failed to register 'time' TimeFrame from media '{}'",
                chosen->key);
        return false;
    }

    spdlog::info(
            "ensureDefaultTimeFrameFallback: created default 'time' TimeFrame with {} samples from media '{}'",
            chosen->frame_count,
            chosen->key);
    return true;
}

std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        json const & j,
        std::string const & base_path,
        JsonLoadProgressCallback const & progress_callback) {
    std::vector<DataInfo> data_info_list;

    std::map<std::string, std::string> clock_mappings;
    std::vector<std::string> declared_clocks;
    std::unordered_set<std::string> declared_clock_names;
    bool saw_video_in_config = false;

    json resolved;
    json const * working_ptr = &j;

    if (j.is_object() && j.contains("data") && j["data"].is_array()) {
        if (j.contains("python")) {
            auto & configurator = jsonPythonEnvironmentConfigurator();
            if (!configurator) {
                std::cerr << "Error: JSON contains a top-level 'python' block, but no Python environment configurator is registered." << std::endl;
                return data_info_list;
            }

            std::string error_message;
            if (!configurator(j["python"], error_message)) {
                std::cerr << "Error: Failed to configure Python environment for JSON loading: "
                          << error_message << std::endl;
                return data_info_list;
            }
        }

        std::map<std::string, std::string> variables;
        if (j.contains("variables") && j["variables"].is_object()) {
            for (auto const & [k, v]: j["variables"].items()) {
                if (v.is_string()) {
                    variables[k] = v.get<std::string>();
                }
            }
        }
        json data_array = j["data"];
        if (j.contains("loops")) {
            data_array = expandDataArrayLoops(data_array, j["loops"]);
        }
        auto data_str = data_array.dump();
        data_str = substituteVariablesInJsonString(data_str, variables);
        resolved = json::parse(data_str);
        working_ptr = &resolved;
    }

    if (j.is_object() && j.contains("clocks")) {
        if (!parseDeclaredClockNames(j["clocks"], declared_clocks)) {
            return data_info_list;
        }
        if (!registerDeclaredClocks(dm, declared_clocks)) {
            return data_info_list;
        }
        declared_clock_names.insert(declared_clocks.begin(), declared_clocks.end());
    }

    json const & working = *working_ptr;

    int total_items = 0;
    for (auto const & item: working) {
        if (!item.contains("transformations")) {
            total_items++;
        }
    }

    if (progress_callback) {
        bool const should_continue = progress_callback(0, total_items, "Preparing to load data...");
        if (!should_continue) {
            std::cout << "Loading cancelled by user" << std::endl;
            return data_info_list;
        }
    }

    int current_item = 0;
    std::cout << "getting ready to iterate through " << total_items << " items" << std::endl;

    for (auto const & item: working) {
        if (item.contains("transformations")) {
            continue;
        }

        if (item.contains("format") && item["format"] == "derived") {
            if (!checkRequiredFields(item, {"data_type", "name"})) {
                continue;
            }

            std::string const data_type_str = item["data_type"];
            if (data_type_str != "time") {
                std::cerr << "Error: 'derived' format is only supported for 'time' data type" << std::endl;
                continue;
            }

            std::string const name = item["name"];
            if (!item.contains("source_timeframe")) {
                std::cerr << "Error: 'derived' format requires 'source_timeframe' parameter" << std::endl;
                continue;
            }
            std::string const source_timeframe_name = item["source_timeframe"];
            auto source_timeframe = dm->getTime(TimeKey(source_timeframe_name));
            if (!source_timeframe) {
                std::cerr << "Error: Source timeframe '" << source_timeframe_name << "' not found. "
                          << "Make sure it is loaded before the derived TimeFrame." << std::endl;
                continue;
            }

            std::shared_ptr<TimeFrame> derived_timeframe = nullptr;
            std::string series_name;
            std::string series_type;

            if (item.contains("source_series") && item.contains("source_type")) {
                series_name = item["source_series"];
                series_type = item["source_type"];
            } else if (item.contains("interval_series")) {
                series_name = item["interval_series"];
                series_type = "interval";
            } else if (item.contains("event_series")) {
                series_name = item["event_series"];
                series_type = "event";
            } else {
                std::cerr << "Error: 'derived' format requires either 'source_series'+'source_type' or "
                          << "'interval_series'/'event_series' parameter" << std::endl;
                continue;
            }

            if (series_type == "interval_series" || series_type == "interval") {
                auto interval_series = dm->getData<DigitalIntervalSeries>(series_name);
                if (!interval_series) {
                    std::cerr << "Error: Interval series '" << series_name << "' not found. "
                              << "Make sure it is loaded before the derived TimeFrame." << std::endl;
                    continue;
                }

                DerivedTimeFrameFromIntervalsOptions opts;
                opts.source_timeframe = source_timeframe;
                opts.interval_series = interval_series;

                std::string const edge_str = item.value("edge", "start");
                opts.edge = (edge_str == "end") ? IntervalEdge::END : IntervalEdge::START;

                derived_timeframe = createDerivedTimeFrame(opts);
            } else if (series_type == "event_series" || series_type == "event") {
                auto event_series = dm->getData<DigitalEventSeries>(series_name);
                if (!event_series) {
                    std::cerr << "Error: Event series '" << series_name << "' not found. "
                              << "Make sure it is loaded before the derived TimeFrame." << std::endl;
                    continue;
                }

                DerivedTimeFrameFromEventsOptions opts;
                opts.source_timeframe = source_timeframe;
                opts.event_series = event_series;

                derived_timeframe = createDerivedTimeFrame(opts);
            } else {
                std::cerr << "Error: Unknown source_type '" << series_type << "'. "
                          << "Use 'interval', 'interval_series', 'event', or 'event_series'." << std::endl;
                continue;
            }

            if (derived_timeframe) {
                dm->setTime(TimeKey(name), derived_timeframe, true);
                std::cout << "Created derived TimeFrame '" << name << "'" << std::endl;
            } else {
                std::cerr << "Error: Failed to create derived TimeFrame for " << name << std::endl;
            }

            current_item++;
            if (progress_callback) {
                std::string message = "Created derived TimeFrame: ";
                message += name;
                if (!progress_callback(current_item, total_items, message)) {
                    std::cout << "Loading cancelled by user" << std::endl;
                    return data_info_list;
                }
            }
            continue;
        }

        if (item.contains("format") && item["format"] == "max_value") {
            if (!checkRequiredFields(item, {"data_type", "name"})) {
                continue;
            }

            std::string const data_type_str = item["data_type"];
            if (data_type_str != "time") {
                std::cerr << "Error: 'max_value' format is only supported for 'time' data type" << std::endl;
                continue;
            }

            std::string const name = item["name"];
            if (!item.contains("source_data")) {
                std::cerr << "Error: 'max_value' format requires 'source_data' parameter" << std::endl;
                continue;
            }

            std::string const source_data_name = item["source_data"];
            int const start_value = item.value("start_value", 0);
            std::int64_t max_index = -1;

            if (auto digital_event = dm->getData<DigitalEventSeries>(source_data_name)) {
                if (digital_event->size() > 0) {
                    auto last_event = *(digital_event->view().end() - 1);
                    max_index = last_event.time().getValue();
                    std::cout << "Found max TimeFrameIndex " << max_index
                              << " in DigitalEventSeries '" << source_data_name << "'" << std::endl;
                } else {
                    std::cerr << "Error: DigitalEventSeries '" << source_data_name
                              << "' is empty, cannot determine max value" << std::endl;
                    continue;
                }
            }

            if (max_index < 0) {
                if (auto analog_series = dm->getData<AnalogTimeSeries>(source_data_name)) {
                    auto const & time_indices = analog_series->getTimeSeries();
                    if (!time_indices.empty()) {
                        max_index = time_indices.back().getValue();
                        std::cout << "Found max TimeFrameIndex " << max_index
                                  << " in AnalogTimeSeries '" << source_data_name << "'" << std::endl;
                    } else {
                        std::cerr << "Error: AnalogTimeSeries '" << source_data_name
                                  << "' is empty, cannot determine max value" << std::endl;
                        continue;
                    }
                }
            }

            if (max_index < 0) {
                std::cerr << "Error: Source data '" << source_data_name
                          << "' not found or is not a DigitalEventSeries or AnalogTimeSeries" << std::endl;
                std::cerr << "Make sure the source data is loaded before creating the TimeFrame" << std::endl;
                continue;
            }

            if (max_index < start_value) {
                std::cerr << "Error: start_value (" << start_value << ") exceeds max_index ("
                          << max_index << ") for TimeFrame '" << name << "'" << std::endl;
                continue;
            }

            std::vector<int> time_values;
            auto const num_values = static_cast<std::size_t>(max_index - start_value + 1);
            time_values.reserve(num_values);
            for (int i = start_value; i <= static_cast<int>(max_index); ++i) {
                time_values.push_back(i);
            }

            auto timeframe = std::make_shared<TimeFrame>(time_values);
            dm->setTime(TimeKey(name), timeframe, true);
            std::cout << "Created TimeFrame '" << name << "' with " << time_values.size()
                      << " values [" << start_value << " to " << max_index << "]" << std::endl;

            current_item++;
            if (progress_callback) {
                std::string message = "Created max_value TimeFrame: ";
                message += name;
                if (!progress_callback(current_item, total_items, message)) {
                    std::cout << "Loading cancelled by user" << std::endl;
                    return data_info_list;
                }
            }
            continue;
        }

        if (!checkRequiredFields(item, {"data_type", "name", "filepath"})) {
            continue;
        }

        std::string const data_type_str = item["data_type"];
        auto const data_type = stringToDataType(data_type_str);
        if (data_type == DM_DataType::Unknown) {
            std::cout << "Unknown data type: " << data_type_str << std::endl;
            continue;
        }

        std::string const name = item["name"];
        TimeKey const registration_time_key = resolveRegistrationTimeKey(dm, item, declared_clock_names);

        auto file_exists = processFilePath(item["filepath"], base_path);
        if (!file_exists) {
            std::cout << "File does not exist: " << item["filepath"] << std::endl;
            continue;
        }

        std::string const & file_path = file_exists.value();
        std::vector<std::string> batch_loaded_keys;

        switch (data_type) {
            case DM_DataType::Media: {
                std::string format_str = item.value("format", "");
                std::error_code dir_ec;
                if (format_str.empty()) {
                    std::string ext = std::filesystem::path(file_path).extension().string();
                    std::ranges::transform(ext, ext.begin(),
                                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (data_type_str == "images" || std::filesystem::is_directory(file_path, dir_ec)) {
                        format_str = "image_sequence";
                    } else if (ext == ".h5" || ext == ".hdf5" || ext == ".mat") {
                        format_str = "hdf5";
                    } else {
                        format_str = "video";
                    }
                } else if (format_str == "images") {
                    format_str = "image_sequence";
                }

                if (format_str == "video") {
                    saw_video_in_config = true;
                }

                LoaderRegistry & registry = LoaderRegistry::getInstance();
                LoadResult const result = registry.tryLoad(format_str, DM_DataType::Media, file_path, item);
                if (result.success && std::holds_alternative<std::shared_ptr<MediaData>>(result.data)) {
                    auto media_data = std::get<std::shared_ptr<MediaData>>(result.data);
                    auto const item_key = item.value("name", "media");
                    dm->setData<MediaData>(item_key, media_data, registration_time_key);
                    recordLoadedFileSource(dm, item_key, file_path, item);
                    std::string const data_class =
                            (media_data && media_data->getMediaType() == MediaData::MediaType::Images)
                                    ? "ImageData"
                                    : "VideoData";
                    data_info_list.push_back({name, data_class, ""});
                } else {
                    std::cerr << "Failed to load media data (" << format_str << "): " << file_path
                              << " - " << result.error_message << std::endl;
                }
                break;
            }
            case DM_DataType::Points: {
                if (item.contains("format") && item["format"] == "dlc_csv") {
                    auto multi_point_data = load_multiple_PointData_from_dlc(file_path, item);
                    for (auto const & [bodypart, point_data]: multi_point_data) {
                        std::string bodypart_name = name;
                        bodypart_name += '_';
                        bodypart_name += bodypart;
                        dm->setData<PointData>(bodypart_name, point_data, registration_time_key);
                        recordLoadedFileSource(dm, bodypart_name, file_path, item);
                        data_info_list.push_back({bodypart_name, "PointData", ""});
                    }
                    break;
                }

                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }

                std::cerr << "Error: Failed to load PointData from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Mask: {
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }
                std::cerr << "Error: Failed to load MaskData from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Line: {
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }
                std::cerr << "Error: Failed to load LineData from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Analog: {
                if (tryBatchLoadFromRegistry(dm, file_path, data_type, item, name, registration_time_key, &batch_loaded_keys)) {
                    break;
                }
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }
                std::cerr << "Error: Failed to load AnalogTimeSeries from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::DigitalEvent: {
                if (tryBatchLoadFromRegistry(dm, file_path, data_type, item, name, registration_time_key, &batch_loaded_keys)) {
                    break;
                }
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }
                std::cerr << "Error: Failed to load DigitalEventSeries from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::DigitalInterval: {
                if (tryBatchLoadFromRegistry(dm, file_path, data_type, item, name, registration_time_key, &batch_loaded_keys)) {
                    break;
                }
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }
                std::cerr << "Error: Failed to load DigitalIntervalSeries from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Tensor: {
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }
                std::cerr << "Error: Failed to load TensorData from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            case DM_DataType::Time: {
                if (tryRegistryThenLegacyLoad(dm, file_path, data_type, item, name, registration_time_key, data_info_list)) {
                    break;
                }
                std::cerr << "Error: Failed to load TimeFrame from " << file_path
                          << " - no suitable loader found for format: " << item.value("format", "unknown") << std::endl;
                break;
            }
            default:
                std::cout << "Unsupported data type: " << data_type_str << std::endl;
                continue;
        }

        if (item.contains("clock") && item["clock"].is_string()) {
            std::string const clock_str = item["clock"].get<std::string>();
            if (!batch_loaded_keys.empty()) {
                for (auto const & loaded_key: batch_loaded_keys) {
                    if (dm->getTimeKey(loaded_key) != TimeKey(clock_str)) {
                        std::cout << "Deferring clock binding for " << loaded_key << " to " << clock_str << std::endl;
                        clock_mappings[loaded_key] = clock_str;
                    }
                }
            } else {
                bool const skip_base_key = item.contains("format") && item["format"] == "dlc_csv";
                if (!skip_base_key && dm->getTimeKey(name) != TimeKey(clock_str)) {
                    std::cout << "Deferring clock binding for " << name << " to " << clock_str << std::endl;
                    clock_mappings[name] = clock_str;
                }
            }
        }

        current_item++;
        if (progress_callback) {
            std::string message = "Loaded ";
            message += data_type_str;
            message += ": ";
            message += name;
            if (!progress_callback(current_item, total_items, message)) {
                std::cout << "Loading cancelled by user" << std::endl;
                return data_info_list;
            }
        }
    }

    for (auto const & [data_name, clock_name]: clock_mappings) {
        std::cout << "Data item '" << data_name << "' is mapped to clock '" << clock_name << "'" << std::endl;
        if (!dm->setTimeKey(data_name, TimeKey(clock_name))) {
            std::cerr << "Error: Failed to bind data item '" << data_name << "' to clock '" << clock_name << "'"
                      << std::endl;
            return data_info_list;
        }
    }

    if (!declared_clocks.empty() && !validateDeclaredClocks(*dm, declared_clocks)) {
        return data_info_list;
    }

    for (auto const & item: working) {
        if (item.contains("transformations")) {
            std::cout << "Found transformations section, executing pipeline..." << std::endl;

            try {
                auto registry = std::make_unique<TransformRegistry>();
                TransformPipeline pipeline(dm, registry.get());

                if (!pipeline.loadFromJson(item["transformations"])) {
                    std::cerr << "Failed to load pipeline configuration from JSON" << std::endl;
                    continue;
                }

                auto result = pipeline.execute([](int step_index, std::string const & step_name, int step_progress, int overall_progress) {
                    std::cout << "Step " << step_index << " ('" << step_name << "'): "
                              << step_progress << "% (Overall: " << overall_progress << "%)" << std::endl;
                });

                if (result.success) {
                    std::cout << "Pipeline executed successfully!" << std::endl;
                    std::cout << "Steps completed: " << result.steps_completed << "/" << result.total_steps << std::endl;
                    std::cout << "Total execution time: " << result.total_execution_time_ms << " ms" << std::endl;
                } else {
                    std::cerr << "Pipeline execution failed: " << result.error_message << std::endl;
                }
            } catch (std::exception const & e) {
                std::cerr << "Exception during pipeline execution: " << e.what() << std::endl;
            }
        }
    }

    ensureDefaultTimeFrameFallback(*dm);
    if (saw_video_in_config && dm->getTime(TimeKey("time"))->getTotalFrameCount() == 0) {
        spdlog::warn(
                "JSON config included video entries but no media with frames was loaded; "
                "default 'time' TimeFrame remains empty. Check file paths, ENABLE_FFMPEG, and decoder output.");
    }

    return data_info_list;
}

std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        json const & j,
        std::string const & base_path) {
    return load_data_from_json_config(dm, j, base_path, nullptr);
}

std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        std::string const & json_filepath,
        JsonLoadProgressCallback const & progress_callback) {
    std::ifstream ifs(json_filepath);
    if (!ifs.is_open()) {
        std::cerr << "Failed to open JSON file: " << json_filepath << std::endl;
        return {};
    }

    json j;
    ifs >> j;

    std::string const base_path = std::filesystem::path(json_filepath).parent_path().string();
    return load_data_from_json_config(dm, j, base_path, progress_callback);
}

std::vector<DataInfo> load_data_from_json_config(
        DataManager * dm,
        std::string const & json_filepath) {
    return load_data_from_json_config(dm, json_filepath, nullptr);
}
