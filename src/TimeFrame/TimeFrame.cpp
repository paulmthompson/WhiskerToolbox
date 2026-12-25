#include "TimeFrame.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>// For int64_t
#include <iostream>
#include <numeric>
#include <utility>

namespace {

[[nodiscard]] ClockStepSummary computeClockStepSummary(std::vector<ClockTicks> const & times) {
    if (times.size() < 2U) {
        return ClockStepSummary{};
    }

    std::size_t const num_deltas = times.size() - 1U;
    std::int64_t const first_delta = times[1].getValue() - times[0].getValue();
    std::int64_t min_delta = first_delta;
    std::int64_t max_delta = first_delta;
    bool all_equal_positive = (first_delta > 0);

    for (std::size_t i = 2U; i < times.size(); ++i) {
        std::int64_t const delta = times[i].getValue() - times[i - 1U].getValue();
        if (delta < min_delta) {
            min_delta = delta;
        }
        if (delta > max_delta) {
            max_delta = delta;
        }
        if (delta != first_delta) {
            all_equal_positive = false;
        }
    }

    if (all_equal_positive) {
        ClockTicks const step{first_delta};
        return ClockStepSummary{
                .min_step_ticks = step,
                .nominal_step_ticks = step,
                .max_step_ticks = step,
                .is_uniform = true};
    }

    // Non-uniform clock: compute exact median of positive deltas for <= 65536 steps,
    // or a deterministic uniform stride of <= 65536 steps on very large clocks.
    constexpr std::size_t kMaxSampledDeltas = 65536U;
    std::size_t const stride =
            (num_deltas > kMaxSampledDeltas) ? ((num_deltas + kMaxSampledDeltas - 1U) / kMaxSampledDeltas) : 1U;
    std::vector<std::int64_t> positive_deltas;
    positive_deltas.reserve(std::min(num_deltas, kMaxSampledDeltas));
    for (std::size_t i = 0U; i < num_deltas; i += stride) {
        std::int64_t const delta = times[i + 1U].getValue() - times[i].getValue();
        if (delta > 0) {
            positive_deltas.push_back(delta);
        }
    }

    std::int64_t nominal = 0;
    if (!positive_deltas.empty()) {
        std::size_t const mid = positive_deltas.size() / 2U;
        std::ranges::nth_element(positive_deltas, positive_deltas.begin() + static_cast<std::ptrdiff_t>(mid));
        nominal = positive_deltas[mid];
    }

    return ClockStepSummary{
            .min_step_ticks = ClockTicks{min_delta},
            .nominal_step_ticks = ClockTicks{nominal},
            .max_step_ticks = ClockTicks{max_delta},
            .is_uniform = false};
}

}// namespace

TimeFrame::TimeFrame(std::vector<int> const & times) {
    _times.reserve(times.size());
    for (int const time: times) {
        _times.emplace_back(time);
    }
    _total_frame_count = static_cast<int>(times.size());
    _step_summary = computeClockStepSummary(_times);
}

TimeFrame::TimeFrame(std::vector<ClockTicks> times)
    : _times(std::move(times)),
      _total_frame_count(static_cast<int>(_times.size())),
      _step_summary(computeClockStepSummary(_times)) {}

ClockTicks TimeFrame::getTimeAtIndex(TimeFrameIndex index) const {
    if (index < TimeFrameIndex(0) || static_cast<size_t>(index.getValue()) >= _times.size()) {
        std::cout << "Index " << index.getValue() << " out of range" << " for time frame of size " << _times.size() << std::endl;
        return ClockTicks(0);
    }
    return ClockTicks(_times[static_cast<size_t>(index.getValue())]);
}

TimeFrameIndex TimeFrame::getIndexAtTime(ClockTicks time, bool preceding) const {
    // Binary search to find the index closest to the given time
    auto it = std::ranges::lower_bound(_times, time);

    // If exact match found
    if (it != _times.end() && ClockTicks(*it) == time) {
        return TimeFrameIndex(std::distance(_times.begin(), it));
    }

    // If time is beyond the last time point
    if (it == _times.end()) {
        return TimeFrameIndex(static_cast<int64_t>(_times.size() - 1));
    }

    // If time is before the first time point
    if (it == _times.begin()) {
        return TimeFrameIndex(0);
    }

    // Find the closest time point, preceding by default
    // If preceding is false, we would return the next time point
    if (preceding) {
        auto prev = it - 1;
        if (std::abs(ClockTicks(*prev) - time) <= std::abs(ClockTicks(*it) - time)) {
            return TimeFrameIndex(std::distance(_times.begin(), prev));
        } else {
            return TimeFrameIndex(std::distance(_times.begin(), it));
        }
    } else {
        // If not preceding, return the next time point
        return TimeFrameIndex(std::distance(_times.begin(), it));
    }
}

std::optional<TimeFrameIndex> TimeFrame::resolveIndexAtTime(
        ClockTicks time,
        ClockLookupMode mode) const {
    if (_times.empty()) {
        return std::nullopt;
    }

    auto const it = std::ranges::lower_bound(_times, time);

    if (it != _times.end() && *it == time) {
        return TimeFrameIndex(std::distance(_times.begin(), it));
    }

    if (mode == ClockLookupMode::Exact) {
        return std::nullopt;
    }

    if (it == _times.end()) {
        return TimeFrameIndex(static_cast<std::int64_t>(_times.size() - 1U));
    }

    if (it == _times.begin()) {
        return TimeFrameIndex(0);
    }

    auto const prev = it - 1;
    // Signed values satisfy prev < time < it; unsigned subtraction avoids signed overflow across int64_t extremes.
    std::uint64_t const dist_prev =
            static_cast<std::uint64_t>(time.getValue()) -
            static_cast<std::uint64_t>(prev->getValue());
    std::uint64_t const dist_next =
            static_cast<std::uint64_t>(it->getValue()) -
            static_cast<std::uint64_t>(time.getValue());

    if (dist_prev <= dist_next) {
        return TimeFrameIndex(std::distance(_times.begin(), prev));
    }
    return TimeFrameIndex(std::distance(_times.begin(), it));
}

int TimeFrame::checkFrameInbounds(int frame_id) const {

    if (frame_id < 0) {
        frame_id = 0;
    } else if (frame_id >= _total_frame_count) {
        frame_id = _total_frame_count;
    }
    return frame_id;
}

std::pair<TimeFrameIndex, TimeFrameIndex> convertTimeFrameRange(
        TimeFrameIndex const start_index,
        TimeFrameIndex const stop_index,
        TimeFrame const & from_time_frame,
        TimeFrame const & to_time_frame) {

    // Get the time values from the source timeframe
    auto start_time_value = from_time_frame.getTimeAtIndex(start_index);
    auto stop_time_value = from_time_frame.getTimeAtIndex(stop_index);

    // Convert to indices in the target timeframe
    auto target_start_index = to_time_frame.getIndexAtTime(start_time_value, false);
    auto target_stop_index = to_time_frame.getIndexAtTime(stop_time_value);

    return {target_start_index, target_stop_index};
}

TimeFrameIndex convert_time_index(TimeFrameIndex const time,
                                  TimeFrame const * source_timeframe,
                                  TimeFrame const * target_timeframe) {
    if (source_timeframe == target_timeframe) {
        return time;
    }
    if (!source_timeframe || !target_timeframe) {
        return time;
    }
    auto const time_value = source_timeframe->getTimeAtIndex(time);
    auto const target_index = target_timeframe->getIndexAtTime(time_value);
    return target_index;
}

// ========== Filename-based TimeFrame Creation Implementation ==========

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <regex>

std::shared_ptr<TimeFrame> createTimeFrameFromFilenames(FilenameTimeFrameOptions const & options) {
    try {
        // Check if directory exists - be more permissive for WSL/Windows mounted drives
        std::cout << "Checking directory: " << options.folder_path << std::endl;

        bool directory_accessible = false;
        try {
            // First try the standard check
            if (std::filesystem::exists(options.folder_path) && std::filesystem::is_directory(options.folder_path)) {
                directory_accessible = true;
                std::cout << "Directory verified via filesystem::exists" << std::endl;
            } else {
                // If that fails, try to iterate the directory as a fallback
                // This can work even when exists() fails on WSL mounted drives
                std::filesystem::directory_iterator const dir_iter(options.folder_path);
                directory_accessible = true;// If we get here, directory is accessible
                std::cout << "Directory verified via directory_iterator (filesystem::exists failed)" << std::endl;
            }
        } catch (std::filesystem::filesystem_error const & e) {
            std::cerr << "Error accessing directory: " << options.folder_path << " - " << e.what() << std::endl;
            return nullptr;
        }

        if (!directory_accessible) {
            std::cerr << "Error: Directory is not accessible: " << options.folder_path << std::endl;
            return nullptr;
        }

        std::vector<int64_t> extracted_values;
        std::regex const pattern(options.regex_pattern);
        std::smatch match;

        // Iterate through files in directory
        for (auto const & entry: std::filesystem::directory_iterator(options.folder_path)) {
            if (!entry.is_regular_file()) {
                continue;
            }

            std::string const filename = entry.path().filename().string();

            // Check file extension
            if (!options.file_extension.empty() &&
                !filename.ends_with(options.file_extension)) {
                continue;
            }

            // Extract numerical value using regex
            if (std::regex_search(filename, match, pattern)) {
                if (match.size() >= 2) {// Must have at least one capture group
                    try {
                        int64_t const value = std::stoll(match[1].str());
                        extracted_values.push_back(value);
                    } catch (std::exception const & e) {
                        std::cout << "Warning: Could not parse number from filename " << filename
                                  << " (matched: '" << match[1].str() << "'): " << e.what() << std::endl;
                    }
                } else {
                    std::cout << "Warning: Regex pattern matched but no capture group found in filename: "
                              << filename << std::endl;
                }
            } else {
                std::cout << "Warning: No match found for pattern in filename: " << filename << std::endl;
            }
        }

        if (extracted_values.empty()) {
            std::cerr << "Error: No valid numerical values extracted from filenames" << std::endl;
            return nullptr;
        }

        // Sort values if requested
        if (options.sort_ascending) {
            std::ranges::sort(extracted_values);
        }

        // Create TimeFrame based on mode
        std::vector<int> time_values;

        switch (options.mode) {
            case FilenameTimeFrameMode::FOUND_VALUES: {
                // Use only the extracted values
                time_values.reserve(extracted_values.size());
                for (int64_t val: extracted_values) {
                    time_values.push_back(static_cast<int>(val));
                }
                break;
            }
            case FilenameTimeFrameMode::ZERO_TO_MAX: {
                // Create range from 0 to maximum value
                auto max_val = *std::ranges::max_element(extracted_values);
                time_values.resize(static_cast<size_t>(max_val + 1));
                std::ranges::iota(time_values, 0);
                break;
            }
            case FilenameTimeFrameMode::MIN_TO_MAX: {
                // Create range from minimum to maximum value
                auto [min_it, max_it] = std::ranges::minmax_element(extracted_values);
                int64_t const min_val = *min_it;
                int64_t const max_val = *max_it;
                auto const range_size = static_cast<size_t>(max_val - min_val + 1);
                time_values.resize(range_size);
                std::ranges::iota(time_values, static_cast<int>(min_val));
                break;
            }
        }

        std::cout << "Created TimeFrame from " << extracted_values.size()
                  << " filenames with " << time_values.size() << " time points" << std::endl;

        return std::make_shared<TimeFrame>(time_values);

    } catch (std::exception const & e) {
        std::cerr << "Error creating TimeFrame from filenames: " << e.what() << std::endl;
        return nullptr;
    }
}

std::shared_ptr<TimeFrame> createLinearTimeFrame(
        std::size_t count,
        int64_t start,
        int64_t step) {
    std::vector<ClockTicks> times;
    times.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        times.emplace_back(start + static_cast<int64_t>(i) * step);
    }
    return std::make_shared<TimeFrame>(std::move(times));
}
