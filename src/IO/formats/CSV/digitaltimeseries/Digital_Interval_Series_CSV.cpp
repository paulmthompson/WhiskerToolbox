#include "Digital_Interval_Series_CSV.hpp"

#include "DigitalTimeSeries/Digital_Interval_Series.hpp"// Required for DigitalIntervalSeries
#include "IO/core/AtomicWrite.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>// Required for std::cout, std::cerr
#include <sstream>

bool save(std::string const & filepath,
          DigitalIntervalSeries const * interval_data,
          CSVIntervalSaveFormat const & format) {
    assert(interval_data && "save: interval_data must not be null");

    std::filesystem::path const target_path(filepath);

    bool const ok = atomicWriteFile(target_path, [&](std::ostream & out) {
        if (format.has_header && !format.header.empty()) {
            out << format.header << format.line_delim.value;
        }

        for (size_t i = 0; i < interval_data->size(); ++i) {
            auto const interval = interval_data->getStoredInterval(i);
            out << interval.start.getValue()
                << format.delimiter.value
                << interval.end.getValue()
                << format.line_delim.value;
        }
        return out.good();
    });

    if (ok) {
        std::cout << "Successfully saved digital interval series to " << target_path
                  << " (" << interval_data->size() << " intervals)" << std::endl;
    }
    return ok;
}

bool save(
        DigitalIntervalSeries const * interval_data,
        CSVIntervalSaverOptions const & opts) {
    auto const target_path = std::filesystem::path(opts.parent_dir) / opts.filename;
    CSVIntervalSaveFormat fmt;
    fmt.delimiter = opts.delimiter;
    fmt.line_delim = opts.line_delim;
    fmt.has_header = opts.save_header;
    fmt.header = opts.header;
    return save(target_path.string(), interval_data, fmt);
}


std::vector<TimeFrameInterval> load_digital_series_from_csv(
        std::string const & filename,
        char delimiter) {
    std::string csv_line;

    std::fstream myfile;
    myfile.open(filename, std::fstream::in);

    if (!myfile.is_open()) {
        std::cerr << "Error loading digital series: File " << filename << " not found." << std::endl;
        return {};
    }

    auto output = std::vector<TimeFrameInterval>();
    while (getline(myfile, csv_line)) {
        if (csv_line.empty()) continue;

        // Split by delimiter
        size_t const delimiter_pos = csv_line.find(delimiter);
        if (delimiter_pos == std::string::npos) {
            std::cerr << "Warning: No delimiter found in line: " << csv_line << std::endl;
            continue;
        }

        try {
            std::string const start_str = csv_line.substr(0, delimiter_pos);
            std::string const end_str = csv_line.substr(delimiter_pos + 1);

            int64_t const start = std::stoll(start_str);
            int64_t const end = std::stoll(end_str);

            output.emplace_back(TimeFrameInterval{TimeFrameIndex(start), TimeFrameIndex(end)});
        } catch (std::exception const & e) {
            std::cerr << "Warning: Could not parse line: " << csv_line << " - " << e.what() << std::endl;
            continue;
        }
    }

    return output;
}

std::vector<TimeFrameInterval> load(std::string const & filepath,
                                    CSVIntervalLoadFormat const & format) {
    if (format.start_column.value < 0 || format.end_column.value < 0) {
        std::cerr << "Error loading digital interval series: column indices must be non-negative" << std::endl;
        return {};
    }

    std::fstream file;
    file.open(filepath, std::fstream::in);

    if (!file.is_open()) {
        std::cerr << "Error loading digital interval series: File " << filepath << " not found." << std::endl;
        return {};
    }

    char const delim = format.delimiter.value.empty() ? ',' : format.delimiter.value[0];

    std::vector<TimeFrameInterval> output;
    std::string line;
    bool first_line = true;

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
        int const max_column = std::max(format.start_column.value, format.end_column.value);
        if (static_cast<int>(tokens.size()) <= max_column) {
            std::cerr << "Warning: Line has insufficient columns (expected at least "
                      << (max_column + 1) << ", got " << tokens.size() << "): " << line << std::endl;
            continue;
        }

        try {
            int64_t const start = std::stoll(tokens[static_cast<size_t>(format.start_column.value)]);
            int64_t const end = std::stoll(tokens[static_cast<size_t>(format.end_column.value)]);

            if (start > end) {
                std::cerr << "Warning: Start time (" << start << ") is greater than end time ("
                          << end << ") on line: " << line << std::endl;
                continue;
            }

            output.emplace_back(TimeFrameInterval{TimeFrameIndex(start), TimeFrameIndex(end)});
        } catch (std::exception const & e) {
            std::cerr << "Warning: Failed to parse line: " << line << " - " << e.what() << std::endl;
            continue;
        }
    }

    file.close();
    std::cout << "Successfully loaded " << output.size() << " intervals from " << filepath << std::endl;
    return output;
}

std::vector<TimeFrameInterval> load(CSVIntervalLoaderOptions const & options) {
    CSVIntervalLoadFormat fmt;
    fmt.delimiter = options.delimiter;
    fmt.has_header = options.has_header;
    fmt.start_column = options.start_column;
    fmt.end_column = options.end_column;
    return load(options.filepath, fmt);
}
