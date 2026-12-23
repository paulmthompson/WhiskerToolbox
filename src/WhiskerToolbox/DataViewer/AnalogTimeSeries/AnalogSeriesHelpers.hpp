/**
 * @file AnalogSeriesHelpers.hpp
 * @brief Helpers populating `CorePlotting::SeriesDataCache` from `AnalogMomentsTag` summary moments
 *
 * Maps finite summary moments (`mean`, `std_dev_population`) onto display-lane scaling fields
 * (`cached_mean`, `cached_std_dev`, `individual_std_dev`, `intrinsic_scale`) in a single pass
 * over `AnalogTimeSeries`. Keeping moment-to-cache conversion separate from session caching lets
 * callers inject cached `AnalogMomentsTag::Result` values from an external property cache or fall
 * back to direct deterministic-approximate evaluation when running detached.
 *
 * @note Pure stateless helpers over `AnalogTimeSeries` and `CorePlotting::SeriesDataCache`; does
 *       not own cache storage, invalidation, or group-scaling state.
 */
#ifndef DATAVIEWER_ANALOGSERIESHELPERS_HPP
#define DATAVIEWER_ANALOGSERIESHELPERS_HPP

#include "AnalogTimeSeries/utils/AnalogMomentsTag.hpp"

namespace CorePlotting {
struct SeriesDataCache;
}

class AnalogTimeSeries;
struct NewAnalogTimeSeriesDisplayOptions;

/**
 * @brief Populate @p data_cache from precomputed `AnalogMomentsTag::Result` summary moments.
 *
 * Sets `cached_mean`, `cached_std_dev`, `individual_std_dev`, and `intrinsic_scale`
 * (`1 / (3 * std_dev)` when positive, else `1.0f`). Empty or non-finite moments default cleanly
 * to `mean = 0`, `std_dev = 0`, `intrinsic_scale = 1`.
 */
void populateSeriesDataCacheFromMoments(
        Neuralyzer::AnalogMomentsTag::Result const & moments,
        CorePlotting::SeriesDataCache & data_cache) noexcept;

/**
 * @brief Calculate and populate intrinsic properties (mean, std dev) for legacy display options
 *        using a single-pass `AnalogMomentsTag::computeApproximate` evaluation.
 *
 * @param analog Pointer to analog time series (nullptr safe)
 * @param display_options Display options with data cache to populate
 */
void setAnalogIntrinsicProperties(
        AnalogTimeSeries const * analog,
        NewAnalogTimeSeriesDisplayOptions & display_options);

/**
 * @brief Calculate and populate intrinsic properties directly into a `SeriesDataCache`
 *        using a single-pass `AnalogMomentsTag::computeApproximate` evaluation.
 *
 * @param analog Pointer to analog time series (nullptr safe)
 * @param data_cache Data cache to populate with mean, std_dev, intrinsic_scale
 */
void setAnalogIntrinsicPropertiesForCache(
        AnalogTimeSeries const * analog,
        CorePlotting::SeriesDataCache & data_cache);

/**
 * @brief Get cached standard deviation, computing exact moments if invalid.
 *
 * @param series Analog time series to compute std dev for
 * @param display_options Display options with std dev cache
 * @return Cached or freshly computed standard deviation
 */
float getCachedStdDev(
        AnalogTimeSeries const & series,
        NewAnalogTimeSeriesDisplayOptions & display_options);

/**
 * @brief Invalidate the display cache for an analog series.
 *
 * @param display_options Display options with cache to invalidate
 */
void invalidateDisplayCache(NewAnalogTimeSeriesDisplayOptions & display_options);

#endif// DATAVIEWER_ANALOGSERIESHELPERS_HPP
