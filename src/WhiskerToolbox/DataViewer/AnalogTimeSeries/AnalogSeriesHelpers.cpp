/**
 * @file AnalogSeriesHelpers.cpp
 * @brief Implementation of single-pass `AnalogMomentsTag`-backed display cache helpers.
 */
#include "AnalogSeriesHelpers.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/utils/AnalogMomentsTag.hpp"
#include "AnalogTimeSeriesDisplayOptions.hpp"
#include "CorePlotting/DataTypes/SeriesDataCache.hpp"

#include <cmath>

void populateSeriesDataCacheFromMoments(
        Neuralyzer::AnalogMomentsTag::Result const & moments,
        CorePlotting::SeriesDataCache & data_cache) noexcept {
    auto const mean = static_cast<float>(moments.mean);
    auto const std_dev = static_cast<float>(moments.std_dev_population);
    if (moments.finite_count == 0U || !std::isfinite(mean) || !std::isfinite(std_dev)) {
        data_cache.cached_mean = 0.0f;
        data_cache.cached_std_dev = 0.0f;
        data_cache.individual_std_dev = 0.0f;
        data_cache.intrinsic_scale = 1.0f;
        data_cache.mean_cache_valid = true;
        data_cache.std_dev_cache_valid = true;
        return;
    }

    data_cache.cached_mean = mean;
    data_cache.cached_std_dev = std_dev;
    data_cache.individual_std_dev = std_dev;
    data_cache.intrinsic_scale = (std_dev > 0.0f) ? (1.0f / (3.0f * std_dev)) : 1.0f;
    data_cache.mean_cache_valid = true;
    data_cache.std_dev_cache_valid = true;
}

void setAnalogIntrinsicProperties(
        AnalogTimeSeries const * analog,
        NewAnalogTimeSeriesDisplayOptions & display_options) {
    setAnalogIntrinsicPropertiesForCache(analog, display_options.data_cache);
}

void setAnalogIntrinsicPropertiesForCache(
        AnalogTimeSeries const * analog,
        CorePlotting::SeriesDataCache & data_cache) {
    if (analog == nullptr) {
        populateSeriesDataCacheFromMoments({}, data_cache);
        return;
    }

    auto const [moments, is_exact] = Neuralyzer::AnalogMomentsTag::computeApproximate(*analog);
    (void) is_exact;
    populateSeriesDataCacheFromMoments(moments, data_cache);
}

float getCachedStdDev(
        AnalogTimeSeries const & series,
        NewAnalogTimeSeriesDisplayOptions & display_options) {
    if (!display_options.data_cache.std_dev_cache_valid) {
        auto const moments = Neuralyzer::AnalogMomentsTag::compute(series);
        populateSeriesDataCacheFromMoments(moments, display_options.data_cache);
    }
    return display_options.data_cache.cached_std_dev;
}

void invalidateDisplayCache(NewAnalogTimeSeriesDisplayOptions & display_options) {
    display_options.data_cache.std_dev_cache_valid = false;
    display_options.data_cache.mean_cache_valid = false;
}
