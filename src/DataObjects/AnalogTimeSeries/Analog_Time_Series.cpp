#include "Analog_Time_Series.hpp"

#include "Entity/EntityRegistry.hpp"
#include "storage/MemoryMappedAnalogDataStorage.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>// std::nan, std::sqrt
#include <iostream>
#include <numeric>// std::iota
#include <span>
#include <stdexcept>
#include <vector>

// ========== Constructors ==========

AnalogTimeSeries::AnalogTimeSeries()
    : _data_storage(),
      _time_storage(TimeIndexStorageFactory::createDenseFromZero(0)) {
    _cacheOptimizationPointers();
}

AnalogTimeSeries::AnalogTimeSeries(std::map<int, float> const & analog_map)
    : _data_storage(),
      _time_storage(TimeIndexStorageFactory::createDenseFromZero(0)) {
    setData(analog_map);
    _identity.edit_version = 1U;
}

AnalogTimeSeries::AnalogTimeSeries(std::vector<float> analog_vector, std::vector<TimeFrameIndex> time_vector)
    : _data_storage(AnalogDataStorageWrapper(VectorAnalogDataStorage(std::vector<float>()))),
      _time_storage(TimeIndexStorageFactory::createDenseFromZero(0)) {
    setData(std::move(analog_vector), std::move(time_vector));
    _identity.edit_version = 1U;
}

AnalogTimeSeries::AnalogTimeSeries(std::vector<float> analog_vector, size_t num_samples)
    : _data_storage(AnalogDataStorageWrapper(VectorAnalogDataStorage(std::vector<float>()))),
      _time_storage(TimeIndexStorageFactory::createDenseFromZero(num_samples)) {
    if (analog_vector.size() != num_samples) {
        std::cerr << "Error: size of analog vector and number of samples are not the same!" << std::endl;
        return;
    }
    setData(std::move(analog_vector));
    _identity.edit_version = 1U;
}

// Private constructor for factory methods
AnalogTimeSeries::AnalogTimeSeries(AnalogDataStorageWrapper storage, std::vector<TimeFrameIndex> time_vector)
    : _data_storage(std::move(storage)),
      _time_storage(TimeIndexStorageFactory::createFromTimeIndices(std::move(time_vector))) {
    _cacheOptimizationPointers();
}

// ========== Factory Methods ==========

std::shared_ptr<AnalogTimeSeries> AnalogTimeSeries::createMemoryMapped(
        MmapStorageConfig config,
        std::vector<TimeFrameIndex> time_vector) {

    // Create memory-mapped storage
    auto mmap_storage = MemoryMappedAnalogDataStorage(std::move(config));

    // Validate that time vector matches data size
    size_t const num_samples = mmap_storage.size();
    if (time_vector.size() != num_samples) {
        throw std::runtime_error(
                "Time vector size (" + std::to_string(time_vector.size()) +
                ") does not match data size (" + std::to_string(num_samples) + ")");
    }

    // Wrap in type-erased storage
    AnalogDataStorageWrapper storage_wrapper(std::move(mmap_storage));

    // Use make_shared with private constructor access via friendship or helper
    // Since we can't use make_shared with private constructors directly, use new
    return std::shared_ptr<AnalogTimeSeries>(
            new AnalogTimeSeries(std::move(storage_wrapper), std::move(time_vector)));
}

std::shared_ptr<AnalogTimeSeries> AnalogTimeSeries::createView(
        std::shared_ptr<AnalogTimeSeries const> const & source,
        TimeFrameIndex start_time,
        TimeFrameIndex end_time) {
    auto make_empty_view = [&source]() {
        auto view_storage = ViewAnalogDataStorage{std::shared_ptr<void const>{}, nullptr, 0};
        AnalogDataStorageWrapper storage_wrapper(std::move(view_storage));

        auto result = std::shared_ptr<AnalogTimeSeries>(
                new AnalogTimeSeries(
                        std::move(storage_wrapper),
                        TimeIndexStorageFactory::createDenseFromZero(0)));
        result->_time_frame = source->_time_frame;
        return result;
    };

    // Find the data array indices for the time range (view-local if source is already a view)
    auto start_index_opt = source->_findDataArrayIndexGreaterOrEqual(start_time);
    auto end_index_opt = source->_findDataArrayIndexLessOrEqual(end_time);

    // Handle empty range before touching storage (avoids unnecessary materialization on empty slices)
    if (!start_index_opt.has_value() || !end_index_opt.has_value()) {
        return make_empty_view();
    }

    size_t const start_idx = start_index_opt.value().getValue();
    size_t const end_idx = end_index_opt.value().getValue();

    // Validate indices
    if (start_idx > end_idx) {
        return make_empty_view();
    }

    // Try zero-copy view over any contiguous backend (Vector, TensorColumn, View, contiguous Mmap).
    // For view-of-a-view, tryCreateContiguousView flattens directly to the root owner and applies
    // the cumulative pointer offset from source's span, so view-local indices map to the exact slice.
    AnalogDataStorageWrapper storage_wrapper;
    if (auto view_storage = source->_data_storage.tryCreateContiguousView(start_idx, end_idx + 1)) {
        storage_wrapper = AnalogDataStorageWrapper(std::move(*view_storage));
    } else {
        // Non-contiguous backend (strided/scaled mmap, block-cached mmap, lazy view, non-Armadillo tensor):
        // materialize only the requested [start_idx, end_idx] slice rather than the entire source.
        size_t const slice_count = end_idx - start_idx + 1;
        std::vector<float> slice_data;
        slice_data.reserve(slice_count);
        for (size_t i = start_idx; i <= end_idx; ++i) {
            slice_data.push_back(source->_data_storage.getValueAt(i));
        }
        auto vec_storage = std::make_shared<VectorAnalogDataStorage const>(std::move(slice_data));
        storage_wrapper = AnalogDataStorageWrapper(ViewAnalogDataStorage{std::move(vec_storage), 0, slice_count});
    }

    // Create time storage for the view range
    // Optimization: If source has dense time storage, create a new dense storage
    // with the appropriate start index (O(1)) instead of materializing a vector (O(n))
    std::shared_ptr<TimeIndexStorage> view_time_storage;

    auto const * dense_source = dynamic_cast<DenseTimeIndexStorage const *>(source->_time_storage.get());
    if (dense_source != nullptr) {
        // Source is dense - create new dense storage with offset applied
        // The view's time indices are: source_start + start_idx, source_start + start_idx + 1, ...
        TimeFrameIndex const view_start = dense_source->getTimeFrameIndexAt(start_idx);
        size_t const view_count = end_idx - start_idx + 1;
        view_time_storage = TimeIndexStorageFactory::createDense(view_start, view_count);
    } else {
        // Source is sparse - must materialize the time indices for the view range
        std::vector<TimeFrameIndex> view_time_indices;
        view_time_indices.reserve(end_idx - start_idx + 1);
        for (size_t i = start_idx; i <= end_idx; ++i) {
            view_time_indices.push_back(source->_time_storage->getTimeFrameIndexAt(i));
        }
        view_time_storage = TimeIndexStorageFactory::createFromTimeIndices(std::move(view_time_indices));
    }

    auto result = std::shared_ptr<AnalogTimeSeries>(
            new AnalogTimeSeries(std::move(storage_wrapper), std::move(view_time_storage)));
    result->_time_frame = source->_time_frame;

    return result;
}

std::shared_ptr<AnalogTimeSeries> AnalogTimeSeries::createView(
        std::shared_ptr<AnalogTimeSeries const> const & source,
        ClockTicksInterval const & interval) {
    if (!source) {
        return nullptr;
    }
    auto const resolved = source->_resolveClockTicksRange(interval);
    if (!resolved.has_value()) {
        return createView(source, TimeFrameIndex{1}, TimeFrameIndex{0});
    }
    return createView(source, resolved->start, resolved->end);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::shared_ptr<AnalogTimeSeries> AnalogTimeSeries::createView(
        std::shared_ptr<AnalogTimeSeries const> const & source,
        ClockTicks const start_time,
        ClockTicks const end_time) {
    return createView(source, ClockTicksInterval{start_time, end_time});
}

std::shared_ptr<AnalogTimeSeries> AnalogTimeSeries::createFromStorage(
        AnalogDataStorageWrapper storage,
        std::shared_ptr<TimeIndexStorage> time_storage) {
    assert(time_storage != nullptr && "createFromStorage: time_storage must not be null");
    assert(storage.size() == time_storage->size() &&
           "createFromStorage: storage and time_storage size mismatch");

    return std::shared_ptr<AnalogTimeSeries>(
            new AnalogTimeSeries(std::move(storage), std::move(time_storage)));
}

void AnalogTimeSeries::setData(std::vector<float> analog_vector) {
    size_t const size = analog_vector.size();
    _data_storage = AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(analog_vector)));
    _time_storage = TimeIndexStorageFactory::createDenseFromZero(size);
    _identity.bumpVersion();
    _cacheOptimizationPointers();
}

void AnalogTimeSeries::setData(std::vector<float> analog_vector, std::vector<TimeFrameIndex> time_vector) {
    if (analog_vector.size() != time_vector.size()) {
        std::cerr << "Error: size of analog vector and time vector are not the same!" << std::endl;
        return;
    }

    if (!std::ranges::is_sorted(time_vector)) {
        std::vector<size_t> order(time_vector.size());
        std::ranges::iota(order, size_t{0});
        std::ranges::stable_sort(order, [&](size_t a, size_t b) {
            return time_vector[a] < time_vector[b];
        });

        std::vector<float> sorted_analog;
        std::vector<TimeFrameIndex> sorted_times;
        sorted_analog.reserve(analog_vector.size());
        sorted_times.reserve(time_vector.size());
        for (size_t const idx: order) {
            sorted_analog.push_back(analog_vector[idx]);
            sorted_times.push_back(time_vector[idx]);
        }
        analog_vector = std::move(sorted_analog);
        time_vector = std::move(sorted_times);
    }

    _data_storage = AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(analog_vector)));
    _time_storage = TimeIndexStorageFactory::createFromTimeIndices(std::move(time_vector));
    _identity.bumpVersion();
    _cacheOptimizationPointers();
}

void AnalogTimeSeries::setData(std::map<int, float> const & analog_map) {
    std::vector<float> data_vec;
    std::vector<TimeFrameIndex> time_vec;
    data_vec.reserve(analog_map.size());
    time_vec.reserve(analog_map.size());

    for (auto & [key, value]: analog_map) {
        time_vec.emplace_back(key);
        data_vec.push_back(value);
    }

    _data_storage = AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(data_vec)));
    _time_storage = std::make_shared<SparseTimeIndexStorage>(std::move(time_vec));
    _identity.bumpVersion();
    _cacheOptimizationPointers();
}

void AnalogTimeSeries::bindContainerIdentity(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId container_id,
        std::uint32_t synced_version) noexcept {
    bindContainerIdentityToRegistry(_identity, registry, container_id, false, synced_version);
}

EntityId AnalogTimeSeries::bindDetachedPreview(
        std::shared_ptr<EntityRegistry> const & registry,
        EntityId clock_entity_id) {
    EntityId const clock_id = clock_entity_id.isValid()
                                      ? clock_entity_id
                                      : (_time_frame ? _time_frame->containerId() : EntityId{0});
    return registerDetachedPreviewContainer(_identity, registry, DataTraits::dm_data_type, clock_id);
}

// ========== Getting Data ==========

std::span<float const> AnalogTimeSeries::getDataInTimeFrameIndexRange(TimeFrameIndex start_time, TimeFrameIndex end_time) const {
    // Find the start and end indices using our boundary-finding methods
    auto start_index_opt = _findDataArrayIndexGreaterOrEqual(start_time);
    auto end_index_opt = _findDataArrayIndexLessOrEqual(end_time);

    // Check if both boundaries were found
    if (!start_index_opt.has_value() || !end_index_opt.has_value()) {
        // Return empty span if either boundary is not found
        return {};
    }

    size_t const start_idx = start_index_opt.value().getValue();
    size_t const end_idx = end_index_opt.value().getValue();

    // Validate that start <= end (should always be true if our logic is correct)
    if (start_idx > end_idx) {
        // Return empty span for invalid range
        return {};
    }

    // Use storage's getSpanRange for efficient access
    return _data_storage.getSpanRange(start_idx, end_idx + 1);
}


[[nodiscard]] std::span<float const> AnalogTimeSeries::getDataInTimeFrameIndexRange(TimeFrameIndex start_time,
                                                                                    TimeFrameIndex end_time,
                                                                                    TimeFrame const * source_timeFrame) const {
    if (source_timeFrame == _time_frame.get()) {
        return getDataInTimeFrameIndexRange(start_time, end_time);
    }

    // If either timeframe is null, fall back to original behavior
    if (!source_timeFrame || !_time_frame) {
        return getDataInTimeFrameIndexRange(start_time, end_time);
    }

    // Convert the time index from source timeframe to target timeframe
    // 1. Get the time value from the source timeframe
    auto start_time_value = source_timeFrame->getTimeAtIndex(start_time);
    auto end_time_value = source_timeFrame->getTimeAtIndex(end_time);

    // 2. Convert that time value to an index in the analog timeframe
    auto target_start_index = _time_frame->getIndexAtTime(start_time_value, false);
    auto target_end_index = _time_frame->getIndexAtTime(end_time_value);

    // 3. Use the converted indices to get the data in the target timeframe
    return getDataInTimeFrameIndexRange(target_start_index, target_end_index);
}

std::span<float const> AnalogTimeSeries::getDataInRange(ClockTicksInterval const & interval) const {
    auto const resolved = _resolveClockTicksRange(interval);
    if (!resolved.has_value()) {
        return {};
    }
    return getDataInTimeFrameIndexRange(resolved->start, resolved->end);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::span<float const> AnalogTimeSeries::getDataInRange(
        ClockTicks const start_time,
        ClockTicks const end_time) const {
    return getDataInRange(ClockTicksInterval{start_time, end_time});
}

std::optional<float> AnalogTimeSeries::getAtTime(
        ClockTicks const time,
        ClockLookupMode const mode) const {
    auto const resolved = _resolveClockTicks(time, mode);
    if (!resolved.has_value()) {
        return std::nullopt;
    }
    return getAtTime(*resolved);
}

std::optional<TimeFrameIndex> AnalogTimeSeries::_resolveClockTicks(
        ClockTicks const time,
        ClockLookupMode const mode) const {
    if (!_time_frame) {
        return TimeFrameIndex{time.getValue()};
    }
    return _time_frame->resolveIndexAtTime(time, mode);
}

std::optional<TimeFrameInterval> AnalogTimeSeries::_resolveClockTicksRange(
        ClockTicksInterval const & interval) const {
    if (interval.start > interval.end) {
        return std::nullopt;
    }
    if (!_time_frame) {
        return TimeFrameInterval{
                TimeFrameIndex{interval.start.getValue()},
                TimeFrameIndex{interval.end.getValue()}};
    }
    int const frame_count = _time_frame->getTotalFrameCount();
    if (frame_count <= 0) {
        return std::nullopt;
    }

    auto const last_valid_idx = TimeFrameIndex{static_cast<std::int64_t>(frame_count - 1)};
    ClockTicks const first_tick = _time_frame->getTimeAtIndex(TimeFrameIndex{0});
    ClockTicks const last_tick = _time_frame->getTimeAtIndex(last_valid_idx);

    if (interval.end < first_tick || interval.start > last_tick) {
        return std::nullopt;
    }

    TimeFrameIndex const start_idx =
            _time_frame->getIndexAtTime(interval.start, /*preceding=*/false);

    TimeFrameIndex end_idx = last_valid_idx;
    if (interval.end < last_tick) {
        TimeFrameIndex candidate =
                _time_frame->getIndexAtTime(interval.end, /*preceding=*/false);
        if (_time_frame->getTimeAtIndex(candidate) == interval.end) {
            while (candidate < last_valid_idx &&
                   _time_frame->getTimeAtIndex(TimeFrameIndex{candidate.getValue() + 1}) ==
                           interval.end) {
                candidate = TimeFrameIndex{candidate.getValue() + 1};
            }
            end_idx = candidate;
        } else {
            if (candidate <= TimeFrameIndex{0}) {
                return std::nullopt;
            }
            end_idx = TimeFrameIndex{candidate.getValue() - 1};
        }
    }

    if (start_idx > end_idx) {
        return std::nullopt;
    }
    return TimeFrameInterval{start_idx, end_idx};
}


// ========== TimeFrame Support ==========

std::optional<DataArrayIndex> AnalogTimeSeries::_findDataArrayIndexForTimeFrameIndex(TimeFrameIndex time_index) const {
    auto position = _time_storage->findArrayPositionForTimeIndex(time_index);
    if (position.has_value()) {
        return DataArrayIndex(position.value());
    }
    return std::nullopt;
}

std::optional<DataArrayIndex> AnalogTimeSeries::_findDataArrayIndexGreaterOrEqual(TimeFrameIndex target_time) const {
    auto position = _time_storage->findArrayPositionGreaterOrEqual(target_time);
    if (position.has_value()) {
        return DataArrayIndex(position.value());
    }
    return std::nullopt;
}

std::optional<DataArrayIndex> AnalogTimeSeries::_findDataArrayIndexLessOrEqual(TimeFrameIndex target_time) const {
    auto position = _time_storage->findArrayPositionLessOrEqual(target_time);
    if (position.has_value()) {
        return DataArrayIndex(position.value());
    }
    return std::nullopt;
}

// ========== TimeIndexRange Implementation ==========

AnalogTimeSeries::TimeIndexRange::TimeIndexRange(AnalogTimeSeries const * series, DataArrayIndex start_index, DataArrayIndex end_index)
    : _series(series),
      _start_index(start_index),
      _end_index(end_index) {}

std::unique_ptr<::TimeIndexIterator> AnalogTimeSeries::TimeIndexRange::begin() const {
    return _series->getTimeStorage()->createIterator(_start_index.getValue(), _end_index.getValue(), false);
}

std::unique_ptr<::TimeIndexIterator> AnalogTimeSeries::TimeIndexRange::end() const {
    return _series->getTimeStorage()->createIterator(_start_index.getValue(), _end_index.getValue(), true);
}

size_t AnalogTimeSeries::TimeIndexRange::size() const {
    if (_start_index.getValue() >= _end_index.getValue()) {
        return 0;
    }
    return _end_index.getValue() - _start_index.getValue();
}

bool AnalogTimeSeries::TimeIndexRange::empty() const {
    return size() == 0;
}

AnalogTimeSeries::TimeValueSpanPair::TimeValueSpanPair(std::span<float const> data_span, AnalogTimeSeries const * series, DataArrayIndex start_index, DataArrayIndex end_index)
    : values(data_span),
      time_indices(series, start_index, end_index) {}

AnalogTimeSeries::TimeValueSpanPair AnalogTimeSeries::getTimeValueSpanInTimeFrameIndexRange(TimeFrameIndex start_time, TimeFrameIndex end_time) const {
    // Use existing getDataInTimeFrameIndexRange for the span
    auto data_span = getDataInTimeFrameIndexRange(start_time, end_time);

    // Find the corresponding array indices for the time iterator
    auto start_index_opt = _findDataArrayIndexGreaterOrEqual(start_time);
    auto end_index_opt = _findDataArrayIndexLessOrEqual(end_time);

    // Handle cases where boundaries are not found
    if (!start_index_opt.has_value() || !end_index_opt.has_value()) {
        // Return empty span pair
        return {std::span<float const>(), this, DataArrayIndex(0), DataArrayIndex(0)};
    }

    size_t const start_idx = start_index_opt.value().getValue();
    size_t const end_idx = end_index_opt.value().getValue();

    // Validate that start <= end
    if (start_idx > end_idx) {
        // Return empty span pair for invalid range
        return {std::span<float const>(), this, DataArrayIndex(0), DataArrayIndex(0)};
    }

    // Create span pair (end_idx + 1 because end is exclusive for the range)
    return {data_span, this, DataArrayIndex(start_idx), DataArrayIndex(end_idx + 1)};
}

AnalogTimeSeries::TimeValueSpanPair AnalogTimeSeries::getTimeValueSpanInTimeFrameIndexRange(
        TimeFrameIndex start_time,
        TimeFrameIndex end_time,
        TimeFrame const * source_timeFrame) const {

    if (source_timeFrame == _time_frame.get()) {
        return getTimeValueSpanInTimeFrameIndexRange(start_time, end_time);
    }

    // If either timeframe is null, fall back to original behavior
    if (!source_timeFrame || !_time_frame) {
        return getTimeValueSpanInTimeFrameIndexRange(start_time, end_time);
    }

    // Convert the time index from source timeframe to target timeframe
    // 1. Get the time value from the source timeframe
    auto start_time_value = source_timeFrame->getTimeAtIndex(start_time);
    auto end_time_value = source_timeFrame->getTimeAtIndex(end_time);

    // 2. Convert that time value to an index in the analog timeframe
    auto target_start_index = _time_frame->getIndexAtTime(start_time_value, false);
    auto target_end_index = _time_frame->getIndexAtTime(end_time_value);

    // 3. Use the converted indices to get the data in the target timeframe
    return getTimeValueSpanInTimeFrameIndexRange(target_start_index, target_end_index);
}

AnalogTimeSeries::TimeValueSpanPair AnalogTimeSeries::getTimeValueSpanInRange(
        ClockTicksInterval const & interval) const {
    auto const resolved = _resolveClockTicksRange(interval);
    if (!resolved.has_value()) {
        return {std::span<float const>(), this, DataArrayIndex(0), DataArrayIndex(0)};
    }
    return getTimeValueSpanInTimeFrameIndexRange(resolved->start, resolved->end);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
AnalogTimeSeries::TimeValueSpanPair AnalogTimeSeries::getTimeValueSpanInRange(
        ClockTicks const start_time,
        ClockTicks const end_time) const {
    return getTimeValueSpanInRange(ClockTicksInterval{start_time, end_time});
}