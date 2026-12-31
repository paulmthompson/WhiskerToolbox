/**
 * @file RowDescriptor.cpp
 * @brief Implementation of RowDescriptor factory methods and accessors
 */

#include "RowDescriptor.hpp"

#include "TimeFrame/TimeFrame.hpp"

#include <stdexcept>
#include <string>
#include <utility>

RowDescriptor RowDescriptor::ordinal(std::size_t count) {
    RowDescriptor rd;
    rd._type = RowType::Ordinal;
    rd._ordinal_count = count;
    return rd;
}

RowDescriptor RowDescriptor::fromTimeIndices(
        std::shared_ptr<TimeIndexStorage> storage,
        std::shared_ptr<TimeFrame> time_frame) {
    if (!storage) {
        throw std::invalid_argument("RowDescriptor::fromTimeIndices: storage must not be null");
    }
    RowDescriptor rd;
    rd._type = RowType::TimeFrameIndex;
    rd._time_storage = std::move(storage);
    rd._time_frame = std::move(time_frame);
    return rd;
}

RowDescriptor RowDescriptor::fromIntervals(
        std::vector<TimeFrameInterval> intervals,
        std::shared_ptr<TimeFrame> time_frame) {
    RowDescriptor rd;
    rd._type = RowType::Interval;
    rd._intervals = std::move(intervals);
    rd._time_frame = std::move(time_frame);
    return rd;
}

RowDescriptor RowDescriptor::fromEntityIds(
        std::shared_ptr<std::vector<EntityId> const> entity_ids,
        std::shared_ptr<TimeFrame> time_frame) {
    if (!entity_ids) {
        throw std::invalid_argument("RowDescriptor::fromEntityIds: entity_ids must not be null");
    }
    RowDescriptor rd;
    rd._type = RowType::EntityId;
    rd._entity_ids = std::move(entity_ids);
    rd._time_frame = std::move(time_frame);
    return rd;
}

RowDescriptor RowDescriptor::fromEntityIds(
        std::vector<EntityId> entity_ids,
        std::shared_ptr<TimeFrame> time_frame) {
    return fromEntityIds(
            std::make_shared<std::vector<EntityId> const>(std::move(entity_ids)),
            std::move(time_frame));
}

std::size_t RowDescriptor::count() const noexcept {
    switch (_type) {
        case RowType::Ordinal:
            return _ordinal_count;
        case RowType::TimeFrameIndex:
            return _time_storage ? _time_storage->size() : 0;
        case RowType::Interval:
            return _intervals.size();
        case RowType::EntityId:
            return _entity_ids ? _entity_ids->size() : 0;
    }
    return 0;// unreachable
}

TimeIndexStorage const & RowDescriptor::timeStorage() const {
    if (_type != RowType::TimeFrameIndex) {
        throw std::logic_error(
                "RowDescriptor::timeStorage: row type is not TimeFrameIndex");
    }
    return *_time_storage;
}

std::shared_ptr<TimeIndexStorage> RowDescriptor::timeStoragePtr() const {
    if (_type != RowType::TimeFrameIndex) {
        throw std::logic_error(
                "RowDescriptor::timeStoragePtr: row type is not TimeFrameIndex");
    }
    return _time_storage;
}

std::span<TimeFrameInterval const> RowDescriptor::intervals() const {
    if (_type != RowType::Interval) {
        throw std::logic_error(
                "RowDescriptor::intervals: row type is not Interval");
    }
    return _intervals;
}

std::span<EntityId const> RowDescriptor::entityIds() const {
    if (_type != RowType::EntityId) {
        throw std::logic_error(
                "RowDescriptor::entityIds: row type is not EntityId");
    }
    return std::span<EntityId const>{*_entity_ids};
}

std::shared_ptr<std::vector<EntityId> const> const & RowDescriptor::entityIdsPtr() const {
    if (_type != RowType::EntityId) {
        throw std::logic_error(
                "RowDescriptor::entityIdsPtr: row type is not EntityId");
    }
    return _entity_ids;
}

std::shared_ptr<TimeFrame> RowDescriptor::timeFrame() const noexcept { return _time_frame; }

std::optional<TimeFrameInterval> RowDescriptor::storageTimeBounds() const {
    switch (_type) {
        case RowType::TimeFrameIndex: {
            if (!_time_storage || _time_storage->size() == 0U) {
                return std::nullopt;
            }
            std::size_t const n = _time_storage->size();
            return TimeFrameInterval{
                    _time_storage->getTimeFrameIndexAt(0U),
                    _time_storage->getTimeFrameIndexAt(n - 1U)};
        }
        case RowType::Interval: {
            if (_intervals.empty()) {
                return std::nullopt;
            }
            TimeFrameIndex min_start = _intervals.front().start;
            TimeFrameIndex max_end = _intervals.front().end;
            for (std::size_t i = 1U; i < _intervals.size(); ++i) {
                if (_intervals[i].start < min_start) {
                    min_start = _intervals[i].start;
                }
                if (_intervals[i].end > max_end) {
                    max_end = _intervals[i].end;
                }
            }
            return TimeFrameInterval{min_start, max_end};
        }
        case RowType::Ordinal:
        case RowType::EntityId:
            return std::nullopt;
    }
    return std::nullopt;
}

RowDescriptor RowDescriptor::filterRows(std::span<std::size_t const> valid_indices) const {
    auto const total = count();
    bool is_identity = (valid_indices.size() == total);
    for (std::size_t i = 0; i < valid_indices.size(); ++i) {
        if (valid_indices[i] >= total) {
            throw std::out_of_range(
                    "RowDescriptor::filterRows: index " + std::to_string(valid_indices[i]) +
                    " out of range (count=" + std::to_string(total) + ")");
        }
        if (valid_indices[i] != i) {
            is_identity = false;
        }
    }
    if (is_identity) {
        return *this;
    }

    switch (_type) {
        case RowType::Ordinal:
            return RowDescriptor::ordinal(valid_indices.size());
        case RowType::TimeFrameIndex: {
            std::vector<TimeFrameIndex> filtered;
            filtered.reserve(valid_indices.size());
            for (std::size_t const idx: valid_indices) {
                filtered.push_back(_time_storage->getTimeFrameIndexAt(idx));
            }
            auto ts = TimeIndexStorageFactory::createFromTimeIndices(std::move(filtered));
            return RowDescriptor::fromTimeIndices(std::move(ts), _time_frame);
        }
        case RowType::Interval: {
            std::vector<TimeFrameInterval> filtered;
            filtered.reserve(valid_indices.size());
            for (std::size_t const idx: valid_indices) {
                filtered.push_back(_intervals[idx]);
            }
            return RowDescriptor::fromIntervals(std::move(filtered), _time_frame);
        }
        case RowType::EntityId: {
            std::vector<EntityId> filtered;
            filtered.reserve(valid_indices.size());
            auto const & src = *_entity_ids;
            for (std::size_t const idx: valid_indices) {
                filtered.push_back(src[idx]);
            }
            return RowDescriptor::fromEntityIds(std::move(filtered), _time_frame);
        }
    }
    return RowDescriptor::ordinal(valid_indices.size());// unreachable
}

RowDescriptor::RowLabel RowDescriptor::labelAt(std::size_t row) const {
    if (row >= count()) {
        throw std::out_of_range(
                "RowDescriptor::labelAt: row " + std::to_string(row) +
                " out of range (count=" + std::to_string(count()) + ")");
    }
    switch (_type) {
        case RowType::Ordinal:
            return row;
        case RowType::TimeFrameIndex:
            return _time_storage->getTimeFrameIndexAt(row);
        case RowType::Interval:
            return _intervals[row];
        case RowType::EntityId:
            return (*_entity_ids)[row];
    }
    return std::monostate{};// unreachable
}

// =============================================================================
// Mutation
// =============================================================================

void RowDescriptor::setOrdinalCount(std::size_t new_count) {
    if (_type != RowType::Ordinal) {
        throw std::logic_error(
                "RowDescriptor::setOrdinalCount: row type is not Ordinal");
    }
    if (new_count == 0) {
        throw std::invalid_argument(
                "RowDescriptor::setOrdinalCount: new_count must be > 0");
    }
    _ordinal_count = new_count;
}

void RowDescriptor::appendInterval(TimeFrameInterval interval) {
    if (_type != RowType::Interval) {
        throw std::logic_error(
                "RowDescriptor::appendInterval: row type is not Interval");
    }
    _intervals.push_back(interval);
}

void RowDescriptor::insertInterval(std::size_t index, TimeFrameInterval interval) {
    if (_type != RowType::Interval) {
        throw std::logic_error(
                "RowDescriptor::insertInterval: row type is not Interval");
    }
    if (index > _intervals.size()) {
        throw std::out_of_range(
                "RowDescriptor::insertInterval: index " + std::to_string(index) +
                " > count " + std::to_string(_intervals.size()));
    }
    _intervals.insert(
            _intervals.begin() + static_cast<std::ptrdiff_t>(index),
            interval);
}

void RowDescriptor::appendEntityId(EntityId entity_id) {
    if (_type != RowType::EntityId) {
        throw std::logic_error(
                "RowDescriptor::appendEntityId: row type is not EntityId");
    }
    std::vector<EntityId> copy = *_entity_ids;
    copy.push_back(entity_id);
    _entity_ids = std::make_shared<std::vector<EntityId> const>(std::move(copy));
}

void RowDescriptor::insertEntityId(std::size_t index, EntityId entity_id) {
    if (_type != RowType::EntityId) {
        throw std::logic_error(
                "RowDescriptor::insertEntityId: row type is not EntityId");
    }
    if (index > _entity_ids->size()) {
        throw std::out_of_range(
                "RowDescriptor::insertEntityId: index " + std::to_string(index) +
                " > count " + std::to_string(_entity_ids->size()));
    }
    std::vector<EntityId> copy = *_entity_ids;
    copy.insert(
            copy.begin() + static_cast<std::ptrdiff_t>(index),
            entity_id);
    _entity_ids = std::make_shared<std::vector<EntityId> const>(std::move(copy));
}

void RowDescriptor::setTimeFrame(std::shared_ptr<TimeFrame> time_frame) noexcept {
    if (_type == RowType::Ordinal) {
        return;
    }
    _time_frame = std::move(time_frame);
}

// =============================================================================
// Comparison
// =============================================================================

bool RowDescriptor::operator==(RowDescriptor const & other) const {
    if (_type != other._type) {
        return false;
    }
    switch (_type) {
        case RowType::Ordinal:
            return _ordinal_count == other._ordinal_count;
        case RowType::TimeFrameIndex:
            // Compare by size and contents (both storages must produce same indices)
            if (_time_storage->size() != other._time_storage->size()) {
                return false;
            }
            for (std::size_t i = 0; i < _time_storage->size(); ++i) {
                if (_time_storage->getTimeFrameIndexAt(i) !=
                    other._time_storage->getTimeFrameIndexAt(i)) {
                    return false;
                }
            }
            return true;
        case RowType::Interval:
            return _intervals == other._intervals;
        case RowType::EntityId:
            if (_entity_ids == other._entity_ids) {
                return true;
            }
            return (_entity_ids && other._entity_ids) && (*_entity_ids == *other._entity_ids);
    }
    return false;// unreachable
}
