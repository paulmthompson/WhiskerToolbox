#ifndef TIMEFRAME_HPP
#define TIMEFRAME_HPP

#include "ClockTicks.hpp"
#include "Entity/ContainerIdentity.hpp"
#include "TimeFrameIndex.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief Immutable step-interval summary of a `TimeFrame`'s physical `ClockTicks` cadence.
 *
 * Computed once during `TimeFrame` construction so continuity checks can determine clock
 * uniformity, worst-case step size, and nominal cadence in $O(1)$ without rescanning `_times`.
 *
 * @note Pure temporal geometry; carries no container storage or upper-tier policy concepts.
 */
struct ClockStepSummary {
    ClockTicks min_step_ticks{0};    ///< Minimum adjacent delta `t[i] - t[i - 1]` (`0` if `< 2` frames)
    ClockTicks nominal_step_ticks{0};///< Typical cadence (exact step if `is_uniform`, else median positive delta)
    ClockTicks max_step_ticks{0};    ///< Maximum adjacent delta `t[i] - t[i - 1]` (`0` if `< 2` frames)
    bool is_uniform{true};           ///< True iff `< 2` frames or every adjacent delta is equal and `> 0`

    [[nodiscard]] bool operator==(ClockStepSummary const &) const noexcept = default;
};

/**
 * @brief Lookup policy for resolving physical `ClockTicks` to a `TimeFrame`'s storage `TimeFrameIndex`.
 *
 * Distinguishes nearest-frame synchronization (the default for cross-clock alignment) from strict
 * exact-timestamp probing where non-matching ticks must report absence rather than snapping to a
 * neighbor.
 *
 * @note Pure temporal lookup policy; carries no container storage or upper-tier semantics.
 */
enum class ClockLookupMode {
    Nearest,///< Select closest stored frame (ties prefer the preceding frame; clamps to `[0, N - 1]`; `std::nullopt` if empty)
    Exact,  ///< Require an exact `ClockTicks` match in the clock table (`std::nullopt` if absent)
};

class TimeFrame {
public:
    TimeFrame() = default;
    explicit TimeFrame(std::vector<int> const & times);
    explicit TimeFrame(std::vector<ClockTicks> times);

    [[nodiscard]] int getTotalFrameCount() const { return _total_frame_count; }

    [[nodiscard]] ClockTicks getTimeAtIndex(TimeFrameIndex index) const;

    /**
     * @brief Find the frame index corresponding to a clock tick via binary search.
     *
     * @perf_role TimeFrame::steady_query
     * @perf_time NlgN
     * @perf_alloc zero
     */
    [[nodiscard]] TimeFrameIndex getIndexAtTime(ClockTicks time, bool preceding = true) const;

    /**
     * @brief Resolve a physical `ClockTicks` timestamp to a `TimeFrameIndex` under @p mode.
     *
     * Performs $O(\log N)$ binary search over the sorted clock table without throwing.
     * Under `ClockLookupMode::Nearest` (default), returns the index whose timestamp is closest to
     * @p time (breaking exact midpoint ties toward the preceding frame and clamping out-of-range
     * queries to `0` or `N - 1`), or `std::nullopt` if this `TimeFrame` is empty.
     * Under `ClockLookupMode::Exact`, returns the first index whose timestamp equals @p time, or
     * `std::nullopt` if no exact match exists.
     *
     * @param time Physical clock tick to resolve.
     * @param mode Resolution policy (`ClockLookupMode::Nearest` by default).
     * @return Matching `TimeFrameIndex`, or `std::nullopt` on empty clock or `Exact` miss.
     */
    [[nodiscard]] std::optional<TimeFrameIndex> resolveIndexAtTime(
            ClockTicks time,
            ClockLookupMode mode = ClockLookupMode::Nearest) const;

    [[nodiscard]] int checkFrameInbounds(int frame_id) const;

    /**
     * @brief Return the immutable physical `ClockTicks` step summary computed at construction.
     */
    [[nodiscard]] ClockStepSummary const & stepSummary() const noexcept { return _step_summary; }

    /**
     * @brief Monotonically increasing 1-based revision counter for this clock.
     *
     * @note Starts at 1 on newly constructed TimeFrames (`0` is reserved for invalid/uninitialized
     *       version slots).
     */
    [[nodiscard]] std::uint32_t version() const noexcept { return _identity.edit_version; }

    /**
     * @brief Return the `TimeFrameEntity` ID assigned to this clock (`EntityId{0}` if unbound).
     */
    [[nodiscard]] EntityId containerId() const noexcept { return _identity.container_id; }

    /**
     * @brief Access the embedded `ContainerIdentity` for this clock.
     */
    [[nodiscard]] ContainerIdentity const & containerIdentity() const noexcept { return _identity; }

    /**
     * @brief Bind this TimeFrame to a `TimeFrameEntity` slot in `EntityRegistry`.
     */
    void bindContainerIdentity(std::weak_ptr<EntityRegistry> registry,
                               EntityId clock_id,
                               std::uint32_t synced_version = 0U,
                               ContainerIdentity::SyncVersionFn sync_fn = nullptr) noexcept {
        if (!clock_id.isValid() || registry.expired()) {
            _identity.unbindPreservingVersion();
            return;
        }
        _identity.registry = std::move(registry);
        _identity.stack_registry_token.reset();
        _identity.container_id = clock_id;
        if (synced_version > 0U) {
            _identity.edit_version = synced_version;
        }
        _identity.sync_version_fn = sync_fn;
    }

protected:
private:
    std::vector<ClockTicks> _times;
    int _total_frame_count{0};
    ClockStepSummary _step_summary{};
    ContainerIdentity _identity{};
};

//TimeFrameIndex and TimeFrame struct
struct TimeIndexAndFrame {
    TimeFrameIndex index;
    TimeFrame const * const time_frame;

    TimeIndexAndFrame(int64_t index_value, TimeFrame const * time_frame_ptr)
        : index(TimeFrameIndex(index_value)),
          time_frame(time_frame_ptr) {}

    TimeIndexAndFrame(TimeFrameIndex time_frame_index, TimeFrame const * time_frame_ptr)
        : index(time_frame_index),
          time_frame(time_frame_ptr) {}
};

/**
 * @brief Converts a time index range from one TimeFrame to another.
 *
 * This function takes a range defined by start and stop indices in the source
 * timeframe and converts it to the corresponding range in the target timeframe.
 * The conversion is done by:
 * 1. Getting the time values at the source indices
 * 2. Finding the corresponding indices in the target timeframe
 *
 * @param start_index The start index in the source timeframe
 * @param stop_index The stop index in the source timeframe
 * @param from_time_frame The source timeframe containing the input range
 * @param to_time_frame The target timeframe for the converted range
 * @return A pair of TimeFrameIndex representing the converted start and stop indices
 */
[[nodiscard]] std::pair<TimeFrameIndex, TimeFrameIndex> convertTimeFrameRange(
        TimeFrameIndex start_index,
        TimeFrameIndex stop_index,
        TimeFrame const & from_time_frame,
        TimeFrame const & to_time_frame);

/**
 * @brief Convert a time index from one TimeFrame to another.
 *
 * @param time The time index to convert.
 * @param source_timeframe The source TimeFrame.
 * @param target_timeframe The target TimeFrame.
 * @return The converted time index.
 */
TimeFrameIndex convert_time_index(TimeFrameIndex const time,
                                  TimeFrame const * source_timeframe,
                                  TimeFrame const * target_timeframe);

/**
 * @brief Position in time with clock identity
 * 
 * Combines a TimeFrameIndex with the TimeFrame it belongs to.
 * This is the primary type for time change signals because it allows:
 * - Pointer comparison to check if two positions are on the same clock
 * - Direct index conversion between different TimeFrames
 * - Safe passage through Qt signals (shared_ptr keeps TimeFrame alive)
 * 
 * @note Uses shared_ptr for signal safety (TimeFrame outlives async signals)
 */
struct TimePosition {
    TimeFrameIndex index{0};
    std::shared_ptr<TimeFrame> time_frame;

    TimePosition() = default;

    TimePosition(TimeFrameIndex idx, std::shared_ptr<TimeFrame> tf)
        : index(idx),
          time_frame(std::move(tf)) {}

    explicit TimePosition(int64_t idx, std::shared_ptr<TimeFrame> tf = nullptr)
        : index(TimeFrameIndex(idx)),
          time_frame(std::move(tf)) {}

    /// Check if two positions are on the same clock (pointer comparison)
    [[nodiscard]] bool sameClock(TimePosition const & other) const {
        return time_frame.get() == other.time_frame.get();
    }

    /// Check against a raw TimeFrame pointer (e.g., from data->getTimeFrame().get())
    [[nodiscard]] bool sameClock(TimeFrame const * other) const {
        return time_frame.get() == other;
    }

    /// Check against a shared_ptr (e.g., from data->getTimeFrame())
    [[nodiscard]] bool sameClock(std::shared_ptr<TimeFrame> const & other) const {
        return time_frame.get() == other.get();
    }

    /// Convert this position to a different timeframe
    [[nodiscard]] TimeFrameIndex convertTo(TimeFrame const * target) const {
        if (!time_frame || !target || time_frame.get() == target) {
            return index;
        }
        return convert_time_index(index, time_frame.get(), target);
    }

    /// Convert to a shared_ptr timeframe
    [[nodiscard]] TimeFrameIndex convertTo(std::shared_ptr<TimeFrame> const & target) const {
        return convertTo(target.get());
    }

    /// Check if this position has a valid TimeFrame
    [[nodiscard]] bool isValid() const {
        return time_frame != nullptr;
    }

    /// Equality (same clock AND same index)
    bool operator==(TimePosition const & other) const {
        return sameClock(other) && index == other.index;
    }

    bool operator!=(TimePosition const & other) const {
        return !(*this == other);
    }
};


// ========== Filename-based TimeFrame Creation ==========

/**
 * @brief Mode for creating TimeFrame from filename-extracted values
 */
enum class FilenameTimeFrameMode {
    FOUND_VALUES,///< Use only the values found in filenames (sparse)
    ZERO_TO_MAX, ///< Create range from 0 to maximum found value (dense)
    MIN_TO_MAX   ///< Create range from minimum to maximum found value (dense)
};

/**
 * @brief Options for creating TimeFrame from image folder filenames
 */
struct FilenameTimeFrameOptions {
    std::string folder_path;                                         ///< Path to the folder containing files
    std::string file_extension;                                      ///< File extension to filter (e.g., ".jpg", ".png")
    std::string regex_pattern;                                       ///< Regex pattern to extract numerical values from filenames
    FilenameTimeFrameMode mode = FilenameTimeFrameMode::FOUND_VALUES;///< Mode for TimeFrame creation
    bool sort_ascending = true;                                      ///< Whether to sort extracted values in ascending order
};

/**
 * @brief Create a legacy TimeFrame from image folder filenames
 * 
 * This function scans a folder for files with a specific extension, extracts numerical
 * values from their filenames using a regex pattern, and creates a TimeFrame based on
 * the specified mode.
 * 
 * @param options Configuration options for the operation
 * @return A shared pointer to the created TimeFrame, or nullptr on failure
 * 
 * @note Files with no extractable numbers or invalid patterns are skipped with warnings
 * @note The regex pattern should contain exactly one capture group for the numerical value
 * 
 * @example
 * ```cpp
 * FilenameTimeFrameOptions opts;
 * opts.folder_path = "/path/to/images";
 * opts.file_extension = ".jpg";
 * opts.regex_pattern = R"(frame_(\d+)\.jpg)";  // Captures number after "frame_"
 * opts.mode = FilenameTimeFrameMode::FOUND_VALUES;
 * 
 * auto timeframe = createTimeFrameFromFilenames(opts);
 * ```
 */
std::shared_ptr<TimeFrame> createTimeFrameFromFilenames(FilenameTimeFrameOptions const & options);

/**
 * @brief Create a TimeFrame with linearly spaced clock ticks: start + i * step for i in [0, count).
 *
 * With default arguments (start = 0, step = 1), creates an identity TimeFrame
 * mapping index i to clock tick i.
 *
 * @param count Number of time points to generate.
 * @param start Initial clock tick value (default: 0).
 * @param step  Step between consecutive clock ticks (default: 1).
 * @return Shared pointer to the newly constructed TimeFrame.
 */
[[nodiscard]] std::shared_ptr<TimeFrame> createLinearTimeFrame(
        std::size_t count,
        int64_t start = 0,
        int64_t step = 1);

#endif// TIMEFRAME_HPP
