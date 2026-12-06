#include "Analog_Time_Series_CSV.hpp"
#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "IO/core/AtomicWrite.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>

std::vector<float> load_analog_series_from_csv(std::string const & filename) {

    std::string csv_line;
    std::fstream myfile;
    myfile.open(filename, std::fstream::in);

    if (!myfile.is_open()) {
        std::cerr << "Error: File " << filename << " not found." << std::endl;
        return {};
    }

    std::string y_str;
    auto output = std::vector<float>{};

    while (getline(myfile, csv_line)) {

        std::stringstream ss(csv_line);

        getline(ss, y_str);

        output.push_back(std::stof(y_str));
    }

    myfile.close();

    return output;
}

std::optional<std::string> validate(CSVAnalogLoaderOptions const & options) {
    if (options.delimiter.empty()) {
        return "Invalid delimiter: must not be empty";
    }
    if (options.time_column < 0) {
        return "Invalid time_column: " + std::to_string(options.time_column) + ". Must be >= 0";
    }
    if (options.data_column < 0) {
        return "Invalid data_column: " + std::to_string(options.data_column) + ". Must be >= 0";
    }
    return std::nullopt;
}

std::shared_ptr<AnalogTimeSeries> load(std::string const & filepath,
                                       CSVAnalogLoadFormat const & format) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        throw std::runtime_error("Error: Could not open file: " + filepath);
    }

    char const delim_char = format.delimiter.value.empty() ? ',' : format.delimiter.value[0];

    std::vector<float> data_values;
    std::vector<TimeFrameIndex> time_values;
    std::string line;

    // Skip header if present
    if (format.has_header && std::getline(file, line)) {
        // Header line consumed, continue with data
    }

    while (std::getline(file, line)) {
        if (line.empty()) continue;

        std::stringstream ss(line);
        std::string cell;
        std::vector<std::string> row;

        // Parse the line based on delimiter
        while (std::getline(ss, cell, delim_char)) {
            row.push_back(cell);
        }

        if (row.empty()) continue;

        try {
            if (format.single_column_format) {
                // Single column format: only data, time is inferred as index
                if (!row.empty()) {
                    data_values.push_back(std::stof(row[0]));
                    time_values.emplace_back(static_cast<int64_t>(time_values.size()));// Use index as time
                }
            } else {
                // Two column format: time and data columns
                if (row.size() > static_cast<size_t>(std::max(format.time_column.value, format.data_column.value))) {
                    time_values.emplace_back(static_cast<int64_t>(std::stof(row[static_cast<size_t>(format.time_column.value)])));
                    data_values.push_back(std::stof(row[static_cast<size_t>(format.data_column.value)]));
                }
            }
        } catch (std::exception const & e) {
            std::cerr << "Warning: Could not parse line: " << line << " - " << e.what() << std::endl;
            continue;
        }
    }

    file.close();

    if (data_values.empty()) {
        throw std::runtime_error("Error: No valid data found in file: " + filepath);
    }

    return std::make_shared<AnalogTimeSeries>(data_values, time_values);
}

std::shared_ptr<AnalogTimeSeries> load(CSVAnalogLoaderOptions const & options) {
    CSVAnalogLoadFormat format;
    format.delimiter = options.delimiter;
    format.has_header = options.has_header;
    format.single_column_format = options.single_column_format;
    format.time_column = options.time_column;
    format.data_column = options.data_column;
    return load(options.filepath, format);
}

bool save(std::string const & filepath,
          AnalogTimeSeries const * analog_data,
          CSVAnalogSaveFormat const & format) {
    assert(analog_data && "save: analog_data must not be null");

    std::filesystem::path const target_path(filepath);

    bool const ok = atomicWriteFile(target_path, [&](std::ostream & out) {
        if (format.has_header) {
            out << format.header << format.line_delim.value;
        }

        out << std::fixed << std::setprecision(format.precision.value);

        for (auto const & sample: analog_data->getAllSamples()) {
            out << sample.time_frame_index.getValue()
                << format.delimiter.value
                << sample.value()
                << format.line_delim.value;
        }
        return out.good();
    });

    if (ok) {
        std::cout << "Successfully saved analog data to " << target_path << std::endl;
    }
    return ok;
}

bool save(AnalogTimeSeries const * analog_data,
          CSVAnalogSaverOptions const & opts) {
    auto const target_path = std::filesystem::path(opts.parent_dir) / opts.filename;
    CSVAnalogSaveFormat format;
    format.delimiter = opts.delimiter;
    format.line_delim = opts.line_delim;
    format.has_header = opts.save_header;
    format.header = opts.header;
    format.precision = opts.precision;
    return save(target_path.string(), analog_data, format);
}
