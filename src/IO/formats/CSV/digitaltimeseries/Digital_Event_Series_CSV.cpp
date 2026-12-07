#include "Digital_Event_Series_CSV.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "IO/core/AtomicWrite.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <numeric>
#include <regex>
#include <sstream>

namespace {

/**
 * @brief Attach an identity TimeFrame so stored indices map to matching ClockTicks.
 *
 * CSV persistence stores TimeFrameIndex values; callers may use view() after load.
 */
void assignIdentityTimeFrameForStoredEvents(DigitalEventSeries & series) {
    if (series.size() == 0) {
        return;
    }

    int64_t max_index = 0;
    for (std::size_t i = 0; i < series.size(); ++i) {
        max_index = std::max(max_index, series.getStoredEvent(i).getValue());
    }

    std::vector<int> times(static_cast<std::size_t>(max_index + 1));
    std::iota(times.begin(), times.end(), 0);
    series.setTimeFrame(std::make_shared<TimeFrame>(times));
}

}// namespace

std::vector<std::shared_ptr<DigitalEventSeries>> load(std::string const & filepath,
                                                      CSVEventLoadFormat const & format) {
    std::vector<std::shared_ptr<DigitalEventSeries>> result;

    if (format.event_column.value < 0) {
        std::cerr << "Error loading digital event series: event_column must be non-negative, got "
                  << format.event_column.value << std::endl;
        return result;
    }

    if (format.scale_divide && format.scale == 0.0f) {
        std::cerr << "Error loading digital event series: cannot divide by scale 0" << std::endl;
        return result;
    }

    std::ifstream file(filepath);
    if (!file.is_open()) {
        std::cerr << "Error loading digital event series: File " << filepath << " not found." << std::endl;
        return result;
    }

    char const delim = format.delimiter.value.empty() ? ',' : format.delimiter.value[0];

    std::string line;
    bool first_line = true;

    // Map to store events by identifier (for multi-column case)
    std::map<std::string, std::vector<TimeFrameIndex>> events_by_identifier;

    // Vector to store events (for single column case)
    std::vector<TimeFrameIndex> single_events;

    bool const has_identifier_column = (format.identifier_column >= 0);

    while (std::getline(file, line)) {
        // Strip trailing CR for CRLF files
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        // Skip header if present
        if (first_line && format.has_header) {
            first_line = false;
            continue;
        }
        first_line = false;

        // Skip empty lines
        if (line.empty()) {
            continue;
        }

        // Parse the line
        std::vector<std::string> tokens;
        std::stringstream ss(line);
        std::string token;

        // Split by delimiter
        while (std::getline(ss, token, delim)) {
            tokens.push_back(token);
        }

        // Validate we have enough columns
        int const required_columns = std::max(format.event_column.value,
                                              has_identifier_column ? format.identifier_column : -1) +
                                     1;
        if (static_cast<int>(tokens.size()) < required_columns) {
            std::cerr << "Warning: Line has insufficient columns (expected at least "
                      << required_columns << ", got " << tokens.size() << "): " << line << std::endl;
            continue;
        }

        try {
            // Parse event timestamp
            float event_time_float = std::stof(tokens[static_cast<size_t>(format.event_column.value)]);

            // Apply scaling BEFORE conversion to integer
            // This is critical for timestamps like 0.01493 seconds that need to be
            // converted to sample indices (e.g., 0.01493 * 30000 = 447.9 → 448)
            if (format.scale != 1.0f) {
                if (format.scale_divide) {
                    event_time_float /= format.scale;
                } else {
                    event_time_float *= format.scale;
                }
            }

            if (!std::isfinite(event_time_float)) {
                std::cerr << "Warning: Scaled event timestamp is non-finite on line: " << line << std::endl;
                continue;
            }

            TimeFrameIndex const event_time(static_cast<int64_t>(event_time_float));

            if (has_identifier_column) {
                // Multi-column case: group by identifier
                std::string const & identifier = tokens[static_cast<size_t>(format.identifier_column)];
                events_by_identifier[identifier].push_back(event_time);
            } else {
                // Single column case: add to main vector
                single_events.push_back(event_time);
            }

        } catch (std::exception const & e) {
            std::cerr << "Warning: Failed to parse line: " << line << " - " << e.what() << std::endl;
            continue;
        }
    }

    file.close();

    // Create DigitalEventSeries objects
    if (has_identifier_column) {
        // Multi-column case: create one series per identifier
        for (auto const & [identifier, events]: events_by_identifier) {
            if (!events.empty()) {
                auto series = std::make_shared<DigitalEventSeries>(events);
                assignIdentityTimeFrameForStoredEvents(*series);
                result.push_back(series);
                std::cout << "Created event series '" << format.base_name << "_" << identifier
                          << "' with " << events.size() << " events" << std::endl;
            }
        }

        std::cout << "Successfully loaded " << result.size() << " event series from "
                  << filepath << std::endl;
    } else {
        // Single column case: create one series
        if (!single_events.empty()) {
            auto series = std::make_shared<DigitalEventSeries>(single_events);
            assignIdentityTimeFrameForStoredEvents(*series);
            result.push_back(series);
            std::cout << "Created event series '" << format.base_name
                      << "' with " << single_events.size() << " events" << std::endl;
        }

        std::cout << "Successfully loaded " << single_events.size() << " events from "
                  << filepath << std::endl;
    }

    return result;
}

std::vector<CSVEventMultiFileLoadEntry> load(std::string const & parent_dir,
                                             CSVEventMultiFileLoadFormat const & format) {
    std::vector<CSVEventMultiFileLoadEntry> result;

    if (format.event_column.value < 0) {
        std::cerr << "Error loading digital event series: event_column must be non-negative, got "
                  << format.event_column.value << std::endl;
        return result;
    }

    if (!std::filesystem::exists(parent_dir)) {
        std::cerr << "Error loading digital event series: Directory does not exist: "
                  << parent_dir << std::endl;
        return result;
    }

    std::vector<std::filesystem::path> matched_files;
    auto const matches_pattern = [&](std::string const & filename) {
        if (format.file_pattern.empty()) {
            return filename.size() >= 4 &&
                   (filename.ends_with(".csv") || filename.ends_with(".txt"));
        }

        std::string const regex_pattern =
                std::regex_replace(format.file_pattern, std::regex("\\*"), ".*");
        std::regex const file_regex(regex_pattern);
        return std::regex_match(filename, file_regex);
    };

    for (auto const & entry: std::filesystem::directory_iterator(parent_dir)) {
        if (!entry.is_regular_file()) {
            continue;
        }

        std::string const filename = entry.path().filename().string();
        if (matches_pattern(filename)) {
            matched_files.push_back(entry.path());
        }
    }

    if (matched_files.empty()) {
        std::cerr << "Error loading digital event series: No matching files in directory: "
                  << parent_dir << std::endl;
        return result;
    }

    std::sort(matched_files.begin(), matched_files.end());

    CSVEventLoadFormat single_fmt;
    single_fmt.delimiter = format.delimiter;
    single_fmt.has_header = format.has_header;
    single_fmt.event_column = format.event_column;
    single_fmt.identifier_column = -1;
    single_fmt.base_name = format.base_name;
    single_fmt.scale = format.scale;
    single_fmt.scale_divide = format.scale_divide;

    for (auto const & file_path: matched_files) {
        auto const loaded = load(file_path.string(), single_fmt);
        if (loaded.empty()) {
            std::cerr << "Warning: No events loaded from file: " << file_path.string() << std::endl;
            continue;
        }

        if (loaded.size() > 1) {
            std::cerr << "Warning: File " << file_path.string() << " produced "
                      << loaded.size() << " series; using the first" << std::endl;
        }

        result.push_back({file_path.stem().string(), loaded.front()});
    }

    if (result.empty()) {
        std::cerr << "Error loading digital event series: No events loaded from directory: "
                  << parent_dir << std::endl;
    } else {
        std::cout << "Successfully loaded " << result.size() << " event series from directory "
                  << parent_dir << std::endl;
    }

    return result;
}

bool save(std::string const & filepath,
          DigitalEventSeries const * event_data,
          CSVEventSaveFormat const & format) {
    assert(event_data && "save: event_data must not be null");

    std::filesystem::path const target_path(filepath);

    bool const ok = atomicWriteFile(target_path, [&](std::ostream & out) {
        if (format.has_header && !format.header.empty()) {
            out << format.header << format.line_delim.value;
        }

        out << std::fixed << std::setprecision(format.precision.value);

        for (std::size_t i = 0; i < event_data->size(); ++i) {
            out << event_data->getStoredEvent(i).getValue() << format.line_delim.value;
        }
        return out.good();
    });

    if (ok) {
        std::cout << "Successfully saved digital event series to " << target_path
                  << " (" << event_data->size() << " events)" << std::endl;
    }
    return ok;
}

std::vector<std::shared_ptr<DigitalEventSeries>> load(CSVEventLoaderOptions const & options) {
    CSVEventLoadFormat fmt;
    fmt.delimiter = options.delimiter;
    fmt.has_header = options.has_header;
    fmt.event_column = options.event_column;
    fmt.identifier_column = options.identifier_column;
    fmt.base_name = options.base_name;
    fmt.scale = options.scale;
    fmt.scale_divide = options.scale_divide;
    return load(options.filepath, fmt);
}

std::vector<CSVEventMultiFileLoadEntry> load(CSVEventMultiFileLoaderOptions const & options) {
    CSVEventMultiFileLoadFormat fmt;
    fmt.delimiter = options.delimiter;
    fmt.has_header = options.has_header;
    fmt.event_column = options.event_column;
    fmt.base_name = options.base_name;
    fmt.scale = options.scale;
    fmt.scale_divide = options.scale_divide;
    fmt.file_pattern = options.file_pattern;
    return load(options.parent_dir, fmt);
}

bool save(DigitalEventSeries const * event_data, CSVEventSaverOptions const & opts) {
    auto const target_path = std::filesystem::path(opts.parent_dir) / opts.filename;
    CSVEventSaveFormat fmt;
    fmt.delimiter = opts.delimiter;
    fmt.line_delim = opts.line_delim;
    fmt.has_header = opts.save_header;
    fmt.header = opts.header;
    fmt.precision = opts.precision;
    return save(target_path.string(), event_data, fmt);
}