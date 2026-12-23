#include "TimeSeriesDataStore.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/utils/AnalogMomentsTag.hpp"
#include "DataManager/DerivedPropertyCache.hpp"
#include "DataViewer/AnalogTimeSeries/AnalogSeriesHelpers.hpp"
#include "DataViewerStateData.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "SeriesOptionsRegistry.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <algorithm>
#include <vector>

namespace DataViewer {

TimeSeriesDataStore::TimeSeriesDataStore(QObject * parent)
    : QObject(parent) {}

void TimeSeriesDataStore::setPropertyCache(Neuralyzer::DerivedPropertyCache * cache) noexcept {
    _property_cache = cache;
}

void TimeSeriesDataStore::refreshAnalogIntrinsicProperties(std::string const & key) {
    auto it = _analog_series.find(key);
    if (it == _analog_series.end()) {
        return;
    }
    if (!it->second.series) {
        populateSeriesDataCacheFromMoments({}, it->second.data_cache);
        return;
    }
    auto const moments = Neuralyzer::queryProperty<Neuralyzer::AnalogMomentsTag>(
            _property_cache,
            *it->second.series,
            nullptr,
            {},
            Neuralyzer::PropertyFidelity::Approximate);
    populateSeriesDataCacheFromMoments(*moments, it->second.data_cache);
}

// ============================================================================
// Add Series Methods
// ============================================================================

void TimeSeriesDataStore::addAnalogSeries(std::string const & key,
                                          std::shared_ptr<AnalogTimeSeries> series,
                                          std::string const & /*color*/) {
    AnalogSeriesEntry entry;
    entry.series = std::move(series);

    // Initialize layout transform with default values (will be computed by LayoutEngine)
    entry.layout_transform = CorePlotting::LayoutTransform{0.0f, 1.0f};

    // Query mean and std_dev in a single pass via DerivedPropertyCache + AnalogMomentsTag
    if (entry.series) {
        auto const moments = Neuralyzer::queryProperty<Neuralyzer::AnalogMomentsTag>(
                _property_cache,
                *entry.series,
                nullptr,
                {},
                Neuralyzer::PropertyFidelity::Approximate);
        populateSeriesDataCacheFromMoments(*moments, entry.data_cache);
    } else {
        populateSeriesDataCacheFromMoments({}, entry.data_cache);
    }

    _analog_series[key] = std::move(entry);

    emit seriesAdded(QString::fromStdString(key), QStringLiteral("analog"));
    emit layoutDirty();
}

void TimeSeriesDataStore::addEventSeries(std::string const & key,
                                         std::shared_ptr<DigitalEventSeries> series,
                                         std::string const & /*color*/) {
    DigitalEventSeriesEntry entry;
    entry.series = std::move(series);

    // Initialize layout transform with default values
    entry.layout_transform = CorePlotting::LayoutTransform{0.0f, 1.0f};

    _digital_event_series[key] = std::move(entry);

    emit seriesAdded(QString::fromStdString(key), QStringLiteral("event"));
    emit layoutDirty();
}

void TimeSeriesDataStore::addIntervalSeries(std::string const & key,
                                            std::shared_ptr<DigitalIntervalSeries> series,
                                            std::string const & /*color*/) {
    DigitalIntervalSeriesEntry entry;
    entry.series = std::move(series);

    // Initialize layout transform with default values
    entry.layout_transform = CorePlotting::LayoutTransform{0.0f, 1.0f};

    _digital_interval_series[key] = std::move(entry);

    emit seriesAdded(QString::fromStdString(key), QStringLiteral("interval"));
    emit layoutDirty();
}

// ============================================================================
// Remove Series Methods
// ============================================================================

bool TimeSeriesDataStore::removeAnalogSeries(std::string const & key) {
    auto it = _analog_series.find(key);
    if (it != _analog_series.end()) {
        _analog_series.erase(it);
        emit seriesRemoved(QString::fromStdString(key));
        emit layoutDirty();
        return true;
    }
    return false;
}

bool TimeSeriesDataStore::removeEventSeries(std::string const & key) {
    auto it = _digital_event_series.find(key);
    if (it != _digital_event_series.end()) {
        _digital_event_series.erase(it);
        emit seriesRemoved(QString::fromStdString(key));
        emit layoutDirty();
        return true;
    }
    return false;
}

bool TimeSeriesDataStore::removeIntervalSeries(std::string const & key) {
    auto it = _digital_interval_series.find(key);
    if (it != _digital_interval_series.end()) {
        _digital_interval_series.erase(it);
        emit seriesRemoved(QString::fromStdString(key));
        emit layoutDirty();
        return true;
    }
    return false;
}

void TimeSeriesDataStore::clearAll() {
    if (isEmpty()) {
        return;
    }

    // Collect keys before clearing for signal emission
    std::vector<std::string> analog_keys;
    std::vector<std::string> event_keys;
    std::vector<std::string> interval_keys;

    analog_keys.reserve(_analog_series.size());
    event_keys.reserve(_digital_event_series.size());
    interval_keys.reserve(_digital_interval_series.size());

    for (auto const & [key, _]: _analog_series) {
        analog_keys.push_back(key);
    }
    for (auto const & [key, _]: _digital_event_series) {
        event_keys.push_back(key);
    }
    for (auto const & [key, _]: _digital_interval_series) {
        interval_keys.push_back(key);
    }

    // Clear all maps
    _analog_series.clear();
    _digital_event_series.clear();
    _digital_interval_series.clear();

    // Emit cleared signal first
    emit cleared();

    // Emit individual seriesRemoved signals
    for (auto const & key: analog_keys) {
        emit seriesRemoved(QString::fromStdString(key));
    }
    for (auto const & key: event_keys) {
        emit seriesRemoved(QString::fromStdString(key));
    }
    for (auto const & key: interval_keys) {
        emit seriesRemoved(QString::fromStdString(key));
    }

    emit layoutDirty();
}

// ============================================================================
// Series Accessors
// ============================================================================

std::unordered_map<std::string, AnalogSeriesEntry> const & TimeSeriesDataStore::analogSeries() const {
    return _analog_series;
}

std::unordered_map<std::string, DigitalEventSeriesEntry> const & TimeSeriesDataStore::eventSeries() const {
    return _digital_event_series;
}

std::unordered_map<std::string, DigitalIntervalSeriesEntry> const & TimeSeriesDataStore::intervalSeries() const {
    return _digital_interval_series;
}

std::unordered_map<std::string, AnalogSeriesEntry> & TimeSeriesDataStore::analogSeriesMutable() {
    return _analog_series;
}

std::unordered_map<std::string, DigitalEventSeriesEntry> & TimeSeriesDataStore::eventSeriesMutable() {
    return _digital_event_series;
}

std::unordered_map<std::string, DigitalIntervalSeriesEntry> & TimeSeriesDataStore::intervalSeriesMutable() {
    return _digital_interval_series;
}

// ============================================================================
// Series Data Cache Accessors
// ============================================================================

CorePlotting::SeriesDataCache * TimeSeriesDataStore::getAnalogDataCache(std::string const & key) {
    auto it = _analog_series.find(key);
    if (it != _analog_series.end()) {
        return &it->second.data_cache;
    }
    return nullptr;
}

CorePlotting::SeriesDataCache const * TimeSeriesDataStore::getAnalogDataCache(std::string const & key) const {
    auto it = _analog_series.find(key);
    if (it != _analog_series.end()) {
        return &it->second.data_cache;
    }
    return nullptr;
}

// ============================================================================
// Group Scaling
// ============================================================================

float TimeSeriesDataStore::computeGroupMaxStdDev(std::vector<std::string> const & keys) const {
    float max_std_dev = 0.0f;
    for (auto const & key: keys) {
        auto it = _analog_series.find(key);
        if (it != _analog_series.end()) {
            float const sd = it->second.data_cache.individual_std_dev;
            if (sd > max_std_dev) {
                max_std_dev = sd;
            }
        }
    }
    return max_std_dev;
}

void TimeSeriesDataStore::applyGroupStdDev(std::vector<std::string> const & keys, float group_std_dev) {
    for (auto const & key: keys) {
        auto it = _analog_series.find(key);
        if (it != _analog_series.end()) {
            auto & cache = it->second.data_cache;
            cache.cached_std_dev = group_std_dev;
            cache.std_dev_cache_valid = true;
            if (group_std_dev > 0.0f) {
                cache.intrinsic_scale = 1.0f / (3.0f * group_std_dev);
            } else {
                cache.intrinsic_scale = 1.0f;
            }
        }
    }
}

void TimeSeriesDataStore::revertToIndividualScaling(std::vector<std::string> const & keys) {
    for (auto const & key: keys) {
        auto it = _analog_series.find(key);
        if (it != _analog_series.end()) {
            auto & cache = it->second.data_cache;
            cache.cached_std_dev = cache.individual_std_dev;
            cache.std_dev_cache_valid = true;
            if (cache.individual_std_dev > 0.0f) {
                cache.intrinsic_scale = 1.0f / (3.0f * cache.individual_std_dev);
            } else {
                cache.intrinsic_scale = 1.0f;
            }
        }
    }
}

// ============================================================================
// Series Options Registry
// ============================================================================

void TimeSeriesDataStore::setSeriesOptionsRegistry(SeriesOptionsRegistry * registry) {
    _series_options_registry = registry;
}

void TimeSeriesDataStore::applyLayoutResponse(CorePlotting::LayoutResponse const & response) {
    for (auto const & layout: response.layouts) {
        // Find and update analog series layout_transform directly in the entry
        auto analog_it = _analog_series.find(layout.series_id);
        if (analog_it != _analog_series.end()) {
            analog_it->second.layout_transform = layout.y_transform;
            continue;
        }

        // Find and update digital event series
        auto event_it = _digital_event_series.find(layout.series_id);
        if (event_it != _digital_event_series.end()) {
            event_it->second.layout_transform = layout.y_transform;
            continue;
        }

        // Find and update digital interval series
        auto interval_it = _digital_interval_series.find(layout.series_id);
        if (interval_it != _digital_interval_series.end()) {
            interval_it->second.layout_transform = layout.y_transform;
            continue;
        }
    }
}

// ============================================================================
// Series Lookup
// ============================================================================

SeriesType TimeSeriesDataStore::findSeriesTypeByKey(std::string const & key) const {
    if (_analog_series.contains(key)) {
        return SeriesType::Analog;
    }
    if (_digital_event_series.contains(key)) {
        return SeriesType::DigitalEvent;
    }
    if (_digital_interval_series.contains(key)) {
        return SeriesType::DigitalInterval;
    }
    return SeriesType::None;
}

bool TimeSeriesDataStore::isEmpty() const {
    return _analog_series.empty() &&
           _digital_event_series.empty() &&
           _digital_interval_series.empty();
}

size_t TimeSeriesDataStore::totalSeriesCount() const {
    return _analog_series.size() +
           _digital_event_series.size() +
           _digital_interval_series.size();
}

}// namespace DataViewer