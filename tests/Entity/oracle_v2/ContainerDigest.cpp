/**
 * @file ContainerDigest.cpp
 * @brief Implementation of shared bit-exact container hashing, element counts, and `ClockTicks` windows.
 */
#include "oracle_v2/ContainerDigest.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <algorithm>
#include <array>
#include <type_traits>
#include <variant>

namespace Neuralyzer::Entity::OracleV2 {

ClockTicks frameIndexToClockTicks(TimeFrameIndex const idx, TimeFrame const * clock) noexcept {
    if (clock != nullptr && clock->getTotalFrameCount() > 0) {
        auto const total = clock->getTotalFrameCount();
        auto const raw = idx.getValue();
        if (raw >= 0 && raw < total) {
            return ClockTicks{clock->getTimeAtIndex(idx)};
        }
        if (total == 1) {
            return ClockTicks{clock->getTimeAtIndex(TimeFrameIndex{0}) + raw};
        }
        if (raw < 0) {
            auto const t0 = clock->getTimeAtIndex(TimeFrameIndex{0});
            auto const t1 = clock->getTimeAtIndex(TimeFrameIndex{1});
            auto const step = std::max<std::int64_t>(1, t1 - t0);
            return ClockTicks{t0 + raw * step};
        }
        auto const t_last = clock->getTimeAtIndex(TimeFrameIndex{total - 1});
        auto const t_prev = clock->getTimeAtIndex(TimeFrameIndex{total - 2});
        auto const step = std::max<std::int64_t>(1, t_last - t_prev);
        return ClockTicks{t_last + (raw - (total - 1)) * step};
    }
    return ClockTicks{idx.getValue()};
}

std::size_t containerElementCount(DataTypeVariant const & container) {
    return std::visit(
            [](auto const & ptr) -> std::size_t {
                if (!ptr) {
                    return 0U;
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    return ptr->getNumSamples();
                } else if constexpr (std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    return ptr->getTotalValueCount();
                } else if constexpr (std::is_same_v<T, PointData> ||
                                     std::is_same_v<T, LineData> ||
                                     std::is_same_v<T, MaskData>) {
                    return ptr->getTotalEntryCount();
                } else if constexpr (std::is_same_v<T, DigitalEventSeries> ||
                                     std::is_same_v<T, DigitalIntervalSeries>) {
                    return ptr->size();
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    return ptr->numRows();
                } else {
                    return 0U;
                }
            },
            container);
}

std::vector<std::uint64_t> hashElementsBitExact(DataTypeVariant const & container) {
    std::vector<std::uint64_t> digests;
    std::visit(
            [&](auto const & ptr) {
                if (!ptr) {
                    return;
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    digests.reserve(ptr->getNumSamples());
                    for (auto const tv: ptr->view()) {
                        BitDigest64 h;
                        h.mixU64(1U);
                        h.mixI64(tv.time().getValue());
                        h.mixF32Canonical(tv.value());
                        digests.push_back(h.value());
                    }
                } else if constexpr (std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    digests.reserve(ptr->getTotalValueCount());
                    for (auto const & [t, v]: ptr->elements()) {
                        BitDigest64 h;
                        h.mixU64(2U);
                        h.mixI64(t.getValue());
                        h.mixF32Canonical(v);
                        digests.push_back(h.value());
                    }
                } else if constexpr (std::is_same_v<T, PointData>) {
                    digests.reserve(ptr->getTotalEntryCount());
                    for (auto const & elem: ptr->elements()) {
                        BitDigest64 h;
                        h.mixU64(3U);
                        h.mixI64(elem.time().getValue());
                        h.mixPoint(elem.data(), /*canonical_floats=*/true);
                        digests.push_back(h.value());
                    }
                } else if constexpr (std::is_same_v<T, LineData>) {
                    digests.reserve(ptr->getTotalEntryCount());
                    for (auto const & elem: ptr->elements()) {
                        BitDigest64 h;
                        h.mixU64(4U);
                        h.mixI64(elem.time().getValue());
                        h.mixLine(elem.data(), /*canonical_floats=*/true);
                        digests.push_back(h.value());
                    }
                } else if constexpr (std::is_same_v<T, MaskData>) {
                    digests.reserve(ptr->getTotalEntryCount());
                    for (auto const & elem: ptr->elements()) {
                        BitDigest64 h;
                        h.mixU64(5U);
                        h.mixI64(elem.time().getValue());
                        h.mixMask(elem.data());
                        digests.push_back(h.value());
                    }
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    std::size_t const n = ptr->size();
                    digests.reserve(n);
                    bool const rel = ptr->storesRelativeTimes();
                    for (std::size_t i = 0U; i < n; ++i) {
                        BitDigest64 h;
                        h.mixU64(6U);
                        h.mixBool(rel);
                        h.mixI64(
                                rel ? ptr->getStoredRelativeEvent(i).getValue()
                                    : ptr->getStoredEvent(i).getValue());
                        digests.push_back(h.value());
                    }
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    std::size_t const n = ptr->size();
                    digests.reserve(n);
                    for (std::size_t i = 0U; i < n; ++i) {
                        TimeFrameInterval const iv = ptr->getStoredInterval(i);
                        BitDigest64 h;
                        h.mixU64(7U);
                        h.mixI64(iv.start.getValue());
                        h.mixI64(iv.end.getValue());
                        digests.push_back(h.value());
                    }
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    std::size_t const n_rows = ptr->numRows();
                    std::size_t const n_cols = ptr->numColumns();
                    digests.reserve(n_rows);
                    auto const & rows = ptr->rows();
                    for (std::size_t r = 0U; r < n_rows; ++r) {
                        BitDigest64 h;
                        h.mixU64(8U);
                        h.mixU64(static_cast<std::uint64_t>(rows.type()));
                        h.mixU64(n_cols);
                        if (rows.type() == RowType::TimeFrameIndex) {
                            h.mixI64(rows.timeStorage().getTimeFrameIndexAt(r).getValue());
                        } else if (rows.type() == RowType::Interval) {
                            TimeFrameInterval const iv = rows.intervals()[r];
                            h.mixI64(iv.start.getValue());
                            h.mixI64(iv.end.getValue());
                        } else if (rows.type() == RowType::EntityId) {
                            h.mixU64(rows.entityIds()[r].id);
                        } else {
                            h.mixU64(r);
                        }
                        for (std::size_t c = 0U; c < n_cols; ++c) {
                            std::array<std::size_t, 2> const idx{r, c};
                            h.mixF32Canonical(ptr->at(idx));
                        }
                        digests.push_back(h.value());
                    }
                }
            },
            container);
    return digests;
}

std::uint64_t hashContainerBitExact(DataTypeVariant const & container) {
    BitDigest64 h;
    h.mixU64(container.index());
    auto const elem_digests = hashElementsBitExact(container);
    h.mixU64(elem_digests.size());
    for (std::uint64_t const d: elem_digests) {
        h.mixU64(d);
    }
    return h.value();
}

std::vector<Lineage::ClockTicksWindow> extractElementClockTicksWindows(
        DataTypeVariant const & container,
        TimeFrame const * clock) {
    using Lineage::ClockTicksWindow;
    std::vector<ClockTicksWindow> windows;
    std::visit(
            [&](auto const & ptr) {
                if (!ptr) {
                    return;
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    windows.reserve(ptr->getNumSamples());
                    for (auto const tv: ptr->view()) {
                        ClockTicks const tick = frameIndexToClockTicks(tv.time(), clock);
                        windows.push_back(ClockTicksWindow{.start = tick, .end = tick});
                    }
                } else if constexpr (std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    windows.reserve(ptr->getTotalValueCount());
                    for (auto const & [t, v]: ptr->elements()) {
                        (void) v;
                        ClockTicks const tick = frameIndexToClockTicks(t, clock);
                        windows.push_back(ClockTicksWindow{.start = tick, .end = tick});
                    }
                } else if constexpr (std::is_same_v<T, PointData> ||
                                     std::is_same_v<T, LineData> ||
                                     std::is_same_v<T, MaskData>) {
                    windows.reserve(ptr->getTotalEntryCount());
                    for (auto const & elem: ptr->elements()) {
                        ClockTicks const tick = frameIndexToClockTicks(elem.time(), clock);
                        windows.push_back(ClockTicksWindow{.start = tick, .end = tick});
                    }
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    std::size_t const n = ptr->size();
                    windows.reserve(n);
                    bool const rel = ptr->storesRelativeTimes();
                    for (std::size_t i = 0U; i < n; ++i) {
                        ClockTicks const tick =
                                rel ? ptr->getStoredRelativeEvent(i)
                                    : frameIndexToClockTicks(ptr->getStoredEvent(i), clock);
                        windows.push_back(ClockTicksWindow{.start = tick, .end = tick});
                    }
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    std::size_t const n = ptr->size();
                    windows.reserve(n);
                    for (std::size_t i = 0U; i < n; ++i) {
                        TimeFrameInterval const iv = ptr->getStoredInterval(i);
                        ClockTicks const s = frameIndexToClockTicks(iv.start, clock);
                        ClockTicks const e = frameIndexToClockTicks(iv.end, clock);
                        windows.push_back(
                                ClockTicksWindow{.start = std::min(s, e), .end = std::max(s, e)});
                    }
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    std::size_t const n = ptr->numRows();
                    windows.reserve(n);
                    auto const & rows = ptr->rows();
                    switch (rows.type()) {
                        case RowType::TimeFrameIndex: {
                            auto const & ts = rows.timeStorage();
                            for (std::size_t i = 0U; i < n; ++i) {
                                ClockTicks const tick =
                                        frameIndexToClockTicks(ts.getTimeFrameIndexAt(i), clock);
                                windows.push_back(ClockTicksWindow{.start = tick, .end = tick});
                            }
                            break;
                        }
                        case RowType::Interval: {
                            auto const ivs = rows.intervals();
                            for (std::size_t i = 0U; i < n; ++i) {
                                ClockTicks const s = frameIndexToClockTicks(ivs[i].start, clock);
                                ClockTicks const e = frameIndexToClockTicks(ivs[i].end, clock);
                                windows.push_back(ClockTicksWindow{
                                        .start = std::min(s, e),
                                        .end = std::max(s, e)});
                            }
                            break;
                        }
                        case RowType::Ordinal:
                        case RowType::EntityId: {
                            for (std::size_t i = 0U; i < n; ++i) {
                                ClockTicks const tick{static_cast<std::int64_t>(i)};
                                windows.push_back(ClockTicksWindow{.start = tick, .end = tick});
                            }
                            break;
                        }
                    }
                }
            },
            container);
    return windows;
}

}// namespace Neuralyzer::Entity::OracleV2
