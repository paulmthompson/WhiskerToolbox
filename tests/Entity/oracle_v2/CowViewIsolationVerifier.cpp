/**
 * @file CowViewIsolationVerifier.cpp
 * @brief Implementation of FrozenCowViewPool (Law A3) and MultiClockTimeEntityTracker
 */
#include "oracle_v2/CowViewIsolationVerifier.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "AnalogTimeSeries/storage/TensorColumnAnalogStorage.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "oracle_v2/ContainerDigest.hpp"
#include "stochastic/FuzzRng.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

struct ComputedViewFingerprint {
    bool structural_ok{true};
    std::size_t primary_count{0};
    std::size_t secondary_count{0};
    std::uint64_t bit_digest{0};
    std::string_view structural_error{};
};

[[nodiscard]] ComputedViewFingerprint fingerprintEventView(DigitalEventSeries const & view) {
    ComputedViewFingerprint out;
    out.primary_count = view.size();
    out.secondary_count = view.isView() ? 1U : 0U;
    if (!view.isView()) {
        out.structural_ok = false;
        out.structural_error = "DigitalEventSeries view lost isView() == true";
        return out;
    }

    BitDigest64 hasher;
    hasher.mixU64(out.primary_count);
    hasher.mixBool(view.isView());
    hasher.mixBool(view.storesRelativeTimes());

    if (view.storesRelativeTimes()) {
        for (std::size_t i = 0; i < out.primary_count; ++i) {
            hasher.mixI64(view.getStoredRelativeEvent(i).getValue());
            hasher.mixU64(view.getStoredEntityId(i).id);
        }
    } else {
        for (std::size_t i = 0; i < out.primary_count; ++i) {
            hasher.mixI64(view.getStoredEvent(i).getValue());
            hasher.mixU64(view.getStoredEntityId(i).id);
        }
    }

    std::size_t iter_count = 0;
    for (auto const ev: view.view()) {
        hasher.mixI64(ev.time().getValue());
        hasher.mixU64(ev.id().id);
        ++iter_count;
    }
    if (iter_count != out.primary_count) {
        out.structural_ok = false;
        out.structural_error = "DigitalEventSeries view() count != size()";
        return out;
    }

    out.bit_digest = hasher.value();
    return out;
}

[[nodiscard]] ComputedViewFingerprint fingerprintIntervalView(DigitalIntervalSeries const & view) {
    ComputedViewFingerprint out;
    out.primary_count = view.size();
    out.secondary_count = static_cast<std::size_t>(view.layout());
    if (!view.isView()) {
        out.structural_ok = false;
        out.structural_error = "DigitalIntervalSeries view lost isView() == true";
        return out;
    }

    BitDigest64 hasher;
    hasher.mixU64(out.primary_count);
    hasher.mixU64(out.secondary_count);

    for (std::size_t i = 0; i < out.primary_count; ++i) {
        TimeFrameInterval const iv = view.getStoredInterval(i);
        hasher.mixI64(iv.start.getValue());
        hasher.mixI64(iv.end.getValue());
        hasher.mixU64(view.getStoredEntityId(i).id);
    }

    std::size_t iter_count = 0;
    for (auto const iv: view.view()) {
        hasher.mixI64(iv.value().start.getValue());
        hasher.mixI64(iv.value().end.getValue());
        hasher.mixU64(iv.id().id);
        ++iter_count;
    }
    if (iter_count != out.primary_count) {
        out.structural_ok = false;
        out.structural_error = "DigitalIntervalSeries view() count != size()";
        return out;
    }

    out.bit_digest = hasher.value();
    return out;
}

[[nodiscard]] ComputedViewFingerprint fingerprintAnalogView(AnalogTimeSeries const & view) {
    ComputedViewFingerprint out;
    out.primary_count = view.getNumSamples();
    auto const contiguous_span = view.getAnalogTimeSeries();
    out.secondary_count = contiguous_span.size();

    BitDigest64 hasher;
    hasher.mixU64(out.primary_count);
    hasher.mixU64(out.secondary_count);

    if (!contiguous_span.empty()) {
        if (contiguous_span.size() != out.primary_count) {
            out.structural_ok = false;
            out.structural_error = "AnalogTimeSeries contiguous span size != getNumSamples()";
            return out;
        }
        for (float const sample: contiguous_span) {
            hasher.mixF32Bits(sample);
        }
    }

    std::size_t iter_count = 0;
    for (auto const tv: view.view()) {
        hasher.mixI64(tv.time().getValue());
        hasher.mixF32Bits(tv.value());
        ++iter_count;
    }
    if (iter_count != out.primary_count) {
        out.structural_ok = false;
        out.structural_error = "AnalogTimeSeries view() count != getNumSamples()";
        return out;
    }

    out.bit_digest = hasher.value();
    return out;
}

[[nodiscard]] ComputedViewFingerprint fingerprintTensorSnapshot(TensorData const & snap) {
    ComputedViewFingerprint out;
    out.primary_count = snap.numRows();
    out.secondary_count = snap.numColumns();

    BitDigest64 hasher;
    hasher.mixU64(out.primary_count);
    hasher.mixU64(out.secondary_count);
    hasher.mixU64(static_cast<std::uint64_t>(snap.rowType()));
    hasher.mixBool(snap.isContiguous());
    hasher.mixBool(snap.hasNamedColumns());

    for (std::string const & col_name: snap.columnNames()) {
        hasher.mixString(col_name);
    }

    RowDescriptor const & rows = snap.rows();
    if (rows.type() == RowType::Interval) {
        for (TimeFrameInterval const & iv: rows.intervals()) {
            hasher.mixI64(iv.start.getValue());
            hasher.mixI64(iv.end.getValue());
        }
    } else if (rows.type() == RowType::TimeFrameIndex) {
        TimeIndexStorage const & ts = rows.timeStorage();
        for (std::size_t r = 0; r < ts.size(); ++r) {
            hasher.mixI64(ts.getTimeFrameIndexAt(r).getValue());
        }
    } else if (rows.type() == RowType::EntityId) {
        for (EntityId const eid: rows.entityIds()) {
            hasher.mixU64(eid.id);
        }
    }

    if (snap.isContiguous()) {
        auto const flat = snap.flatData();
        if (flat.size() != out.primary_count * out.secondary_count) {
            out.structural_ok = false;
            out.structural_error = "TensorData flatData() size != numRows() * numColumns()";
            return out;
        }
        for (float const cell: flat) {
            hasher.mixF32Bits(cell);
        }
    } else {
        for (std::size_t r = 0; r < out.primary_count; ++r) {
            for (std::size_t c = 0; c < out.secondary_count; ++c) {
                std::array<std::size_t, 2> const idx{r, c};
                hasher.mixF32Bits(snap.at(idx));
            }
        }
    }

    out.bit_digest = hasher.value();
    return out;
}

template<typename DerivedT>
[[nodiscard]] ComputedViewFingerprint fingerprintRaggedView(DerivedT const & view) {
    ComputedViewFingerprint out;
    out.primary_count = view.getTotalEntryCount();
    out.secondary_count = view.getTimeCount();
    if (!view.isView()) {
        out.structural_ok = false;
        out.structural_error = "RaggedTimeSeries view lost isView() == true";
        return out;
    }
    if (view.containerId() != EntityId{0}) {
        out.structural_ok = false;
        out.structural_error = "RaggedTimeSeries view unexpectedly bound to non-zero ContainerEntity";
        return out;
    }

    auto const & cache = view.getStorageCache();
    if (cache.isValid() && cache.cache_size != out.primary_count) {
        out.structural_ok = false;
        out.structural_error = "RaggedTimeSeries view contiguous cache_size != getTotalEntryCount()";
        return out;
    }

    BitDigest64 hasher;
    hasher.mixU64(out.primary_count);
    hasher.mixU64(out.secondary_count);
    if constexpr (DerivedT::DataTraits::is_spatial) {
        hasher.mixI64(view.getImageSize().width);
        hasher.mixI64(view.getImageSize().height);
    }
    auto const tf = view.getTimeFrame();
    hasher.mixBool(tf != nullptr);
    if (tf != nullptr) {
        hasher.mixI64(static_cast<std::int64_t>(tf->getTotalFrameCount()));
    }

    std::size_t iter_count = 0;
    EntityId first_valid_eid{0};
    TimeFrameIndex first_valid_time{0};
    for (auto const elem: view.elements()) {
        hasher.mixI64(elem.time().getValue());
        if constexpr (DerivedT::DataTraits::has_entity_ids) {
            hasher.mixU64(elem.id().id);
            if (!first_valid_eid.isValid() && elem.id().isValid()) {
                first_valid_eid = elem.id();
                first_valid_time = elem.time();
            }
        }
        auto const & payload = elem.data();
        if constexpr (std::is_same_v<DerivedT, PointData>) {
            hasher.mixPoint(payload);
        } else if constexpr (std::is_same_v<DerivedT, LineData>) {
            hasher.mixLine(payload);
        } else if constexpr (std::is_same_v<DerivedT, MaskData>) {
            hasher.mixMask(payload);
        } else if constexpr (std::is_same_v<DerivedT, RaggedAnalogTimeSeries>) {
            hasher.mixF32Bits(payload);
        }
        ++iter_count;
    }
    if (iter_count != out.primary_count) {
        out.structural_ok = false;
        out.structural_error = "RaggedTimeSeries elements() count != getTotalEntryCount()";
        return out;
    }
    if constexpr (DerivedT::DataTraits::has_entity_ids) {
        if (first_valid_eid.isValid() && view.findTimeByEntityId(first_valid_eid) != first_valid_time) {
            out.structural_ok = false;
            out.structural_error = "RaggedTimeSeries view findTimeByEntityId disagreed with elements()";
            return out;
        }
    }

    out.bit_digest = hasher.value();
    return out;
}

[[nodiscard]] ComputedViewFingerprint computeEntryFingerprint(
        FrozenCowViewPool::ViewHandleVariant const & handle) {
    return std::visit(
            []<typename PtrT>(PtrT const & ptr) -> ComputedViewFingerprint {
                using ObjT = std::remove_const_t<typename PtrT::element_type>;
                if constexpr (std::is_same_v<ObjT, DigitalEventSeries>) {
                    return fingerprintEventView(*ptr);
                } else if constexpr (std::is_same_v<ObjT, DigitalIntervalSeries>) {
                    return fingerprintIntervalView(*ptr);
                } else if constexpr (std::is_same_v<ObjT, AnalogTimeSeries>) {
                    return fingerprintAnalogView(*ptr);
                } else if constexpr (std::is_same_v<ObjT, PointData> ||
                                     std::is_same_v<ObjT, LineData> ||
                                     std::is_same_v<ObjT, MaskData> ||
                                     std::is_same_v<ObjT, RaggedAnalogTimeSeries>) {
                    return fingerprintRaggedView(*ptr);
                } else {
                    return fingerprintTensorSnapshot(*ptr);
                }
            },
            handle);
}

[[nodiscard]] std::pair<TimeFrameIndex, TimeFrameIndex> randomSubRangeInside(
        TimeFrameIndex outer_lo,
        TimeFrameIndex outer_hi,
        std::mt19937_64 & rng) noexcept {
    std::int64_t a = TestStochastic::randomInt64(rng, outer_lo.getValue(), outer_hi.getValue());
    std::int64_t b = TestStochastic::randomInt64(rng, outer_lo.getValue(), outer_hi.getValue());
    if (a > b) {
        std::swap(a, b);
    }
    return {TimeFrameIndex{a}, TimeFrameIndex{b}};
}

[[nodiscard]] FrozenCowViewPool::PinnedEntry makePinnedEntry(
        FrozenCowViewPool::ViewHandleVariant handle,
        std::string source_key,
        std::string_view const view_kind,
        std::size_t const step) {
    ComputedViewFingerprint const fp = computeEntryFingerprint(handle);
    if (!fp.structural_ok) {
        throw std::logic_error(std::string(fp.structural_error));
    }
    return FrozenCowViewPool::PinnedEntry{
            .pinned_at_step = step,
            .source_key = std::move(source_key),
            .view_kind = view_kind,
            .expected_primary_count = fp.primary_count,
            .expected_secondary_count = fp.secondary_count,
            .expected_bit_digest = fp.bit_digest,
            .handle = std::move(handle)};
}

}// namespace

// ============================================================================
// FrozenCowViewPool Implementation
// ============================================================================

FrozenCowViewPool::FrozenCowViewPool(std::size_t max_pinned_views)
    : m_max_views(std::max<std::size_t>(1U, max_pinned_views)) {
    m_entries.reserve(m_max_views);
}

void FrozenCowViewPool::clear() noexcept {
    m_entries.clear();
    m_write_cursor = 0U;
    m_total_pinned = 0U;
}

void FrozenCowViewPool::insertOrEvict(PinnedEntry entry) {
    ++m_total_pinned;
    if (m_entries.size() < m_max_views) {
        m_entries.push_back(std::move(entry));
    } else {
        m_entries[m_write_cursor % m_max_views] = std::move(entry);
        ++m_write_cursor;
    }
}

void FrozenCowViewPool::pinEventView(
        std::shared_ptr<DigitalEventSeries const> view,
        std::string source_key,
        std::string_view view_kind,
        std::size_t step) {
    if (view) {
        insertOrEvict(makePinnedEntry(std::move(view), std::move(source_key), view_kind, step));
    }
}

void FrozenCowViewPool::pinIntervalView(
        std::shared_ptr<DigitalIntervalSeries const> view,
        std::string source_key,
        std::string_view view_kind,
        std::size_t step) {
    if (view) {
        insertOrEvict(makePinnedEntry(std::move(view), std::move(source_key), view_kind, step));
    }
}

void FrozenCowViewPool::pinAnalogView(
        std::shared_ptr<AnalogTimeSeries const> view,
        std::string source_key,
        std::string_view view_kind,
        std::size_t step) {
    if (view) {
        insertOrEvict(makePinnedEntry(std::move(view), std::move(source_key), view_kind, step));
    }
}

void FrozenCowViewPool::pinTensorSnapshot(
        std::shared_ptr<TensorData const> snapshot,
        std::string source_key,
        std::string_view view_kind,
        std::size_t step) {
    if (snapshot) {
        insertOrEvict(makePinnedEntry(std::move(snapshot), std::move(source_key), view_kind, step));
    }
}

void FrozenCowViewPool::pinPointView(
        std::shared_ptr<PointData const> view,
        std::string source_key,
        std::string_view view_kind,
        std::size_t step) {
    if (view) {
        insertOrEvict(makePinnedEntry(std::move(view), std::move(source_key), view_kind, step));
    }
}

void FrozenCowViewPool::pinLineView(
        std::shared_ptr<LineData const> view,
        std::string source_key,
        std::string_view view_kind,
        std::size_t step) {
    if (view) {
        insertOrEvict(makePinnedEntry(std::move(view), std::move(source_key), view_kind, step));
    }
}

void FrozenCowViewPool::pinMaskView(
        std::shared_ptr<MaskData const> view,
        std::string source_key,
        std::string_view view_kind,
        std::size_t step) {
    if (view) {
        insertOrEvict(makePinnedEntry(std::move(view), std::move(source_key), view_kind, step));
    }
}

void FrozenCowViewPool::pinRaggedAnalogView(
        std::shared_ptr<RaggedAnalogTimeSeries const> view,
        std::string source_key,
        std::string_view view_kind,
        std::size_t step) {
    if (view) {
        insertOrEvict(makePinnedEntry(std::move(view), std::move(source_key), view_kind, step));
    }
}

bool FrozenCowViewPool::pinRandomViewFromSession(
        MethodFuzzSession const & session,
        std::span<TestStochastic::HostedDataSlot const> active_targets,
        std::size_t step,
        std::mt19937_64 & rng) {
    std::array<TestStochastic::HostedDataSlot, 32> cow_candidates{};
    std::size_t candidate_count = 0;
    for (TestStochastic::HostedDataSlot const & slot: active_targets) {
        if (slot.data_type == DM_DataType::DigitalEvent ||
            slot.data_type == DM_DataType::DigitalInterval ||
            slot.data_type == DM_DataType::Analog ||
            slot.data_type == DM_DataType::Tensor ||
            slot.data_type == DM_DataType::Points ||
            slot.data_type == DM_DataType::Line ||
            slot.data_type == DM_DataType::Mask ||
            slot.data_type == DM_DataType::RaggedAnalog) {
            if (candidate_count < cow_candidates.size()) {
                cow_candidates[candidate_count++] = slot;
            }
        }
    }
    if (candidate_count == 0U) {
        return false;
    }

    TestStochastic::HostedDataSlot const chosen =
            cow_candidates[TestStochastic::randomIndex(rng, candidate_count)];
    std::string const key{chosen.key};

    switch (chosen.data_type) {
        case DM_DataType::DigitalEvent: {
            auto const src = session.dm->getData<DigitalEventSeries>(key);
            if (!src) {
                return false;
            }
            auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
            auto const to_ticks = [&src](TimeFrameIndex t) -> ClockTicks {
                auto const tf = src->getTimeFrame();
                return (tf && tf->getTotalFrameCount() > 0) ? tf->getTimeAtIndex(t) : ClockTicks{t.getValue()};
            };
            ClockTicks const c0 = to_ticks(t0);
            ClockTicks const c1 = to_ticks(t1);
            switch (rng() & 3ULL) {
                case 0ULL:
                    pinEventView(
                            DigitalEventSeries::createView(src, c0, c1),
                            key,
                            "DigitalEventSeries::createView(range)",
                            step);
                    break;
                case 1ULL: {
                    auto const it = session.current_snapshot.containers_by_key.find(key);
                    std::span<EntityId const> const live_ids =
                            (it != session.current_snapshot.containers_by_key.end())
                                    ? std::span<EntityId const>{it->second.sorted_unique_ids}
                                    : std::span<EntityId const>{};
                    auto const subset = TestStochastic::pickRandomEntityIdSubset(
                            live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
                    pinEventView(
                            DigitalEventSeries::createView(src, subset),
                            key,
                            "DigitalEventSeries::createView(EntityIds)",
                            step);
                    break;
                }
                case 2ULL:
                    pinEventView(
                            DigitalEventSeries::createFullView(src),
                            key,
                            "DigitalEventSeries::createFullView",
                            step);
                    break;
                default: {
                    // Nested view-of-view where intermediate view1 is destroyed immediately
                    auto const [sub_t0, sub_t1] = randomSubRangeInside(t0, t1, rng);
                    std::shared_ptr<DigitalEventSeries> nested;
                    {
                        auto view1 = DigitalEventSeries::createView(src, c0, c1);
                        nested = DigitalEventSeries::createView(view1, to_ticks(sub_t0), to_ticks(sub_t1));
                    }
                    pinEventView(
                            std::move(nested),
                            key,
                            "DigitalEventSeries::createView(nested)",
                            step);
                    break;
                }
            }

            // Reverse view-to-parent guard: non-owning event view must reject mutation cleanly
            if ((rng() & 3ULL) == 0ULL) {
                auto guard_view = DigitalEventSeries::createView(src, c0, c1);
                bool threw = false;
                try {
                    guard_view->addEvent(to_ticks(TimeFrameIndex{5}));
                } catch (std::runtime_error const &) {
                    threw = true;
                }
                if (!threw) {
                    throw std::logic_error(
                            "Law A3 violation: non-owning DigitalEventSeries view accepted addEvent()");
                }
            }
            return true;
        }

        case DM_DataType::DigitalInterval: {
            auto const src = session.dm->getData<DigitalIntervalSeries>(key);
            if (!src) {
                return false;
            }
            auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
            auto const to_ticks = [&src](TimeFrameIndex t) -> ClockTicks {
                auto const tf = src->getTimeFrame();
                return (tf && tf->getTotalFrameCount() > 0) ? tf->getTimeAtIndex(t) : ClockTicks{t.getValue()};
            };
            ClockTicks const c0 = to_ticks(t0);
            ClockTicks const c1 = to_ticks(t1);
            switch (rng() & 3ULL) {
                case 0ULL:
                    pinIntervalView(
                            DigitalIntervalSeries::createView(src, c0, c1),
                            key,
                            "DigitalIntervalSeries::createView(range)",
                            step);
                    break;
                case 1ULL: {
                    auto const it = session.current_snapshot.containers_by_key.find(key);
                    std::span<EntityId const> const live_ids =
                            (it != session.current_snapshot.containers_by_key.end())
                                    ? std::span<EntityId const>{it->second.sorted_unique_ids}
                                    : std::span<EntityId const>{};
                    auto const subset = TestStochastic::pickRandomEntityIdSubset(
                            live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
                    pinIntervalView(
                            DigitalIntervalSeries::createView(src, subset),
                            key,
                            "DigitalIntervalSeries::createView(EntityIds)",
                            step);
                    break;
                }
                case 2ULL:
                    pinIntervalView(
                            DigitalIntervalSeries::createFullView(src),
                            key,
                            "DigitalIntervalSeries::createFullView",
                            step);
                    break;
                default: {
                    auto const [sub_t0, sub_t1] = randomSubRangeInside(t0, t1, rng);
                    std::shared_ptr<DigitalIntervalSeries> nested;
                    {
                        auto view1 = DigitalIntervalSeries::createView(src, c0, c1);
                        nested = DigitalIntervalSeries::createView(view1, to_ticks(sub_t0), to_ticks(sub_t1));
                    }
                    pinIntervalView(
                            std::move(nested),
                            key,
                            "DigitalIntervalSeries::createView(nested)",
                            step);
                    break;
                }
            }

            // Reverse view-to-parent guard: mutating an interval view auto-materializes independently
            if ((rng() & 3ULL) == 0ULL) {
                std::uint32_t const src_ver_before = src->version();
                std::size_t const src_size_before = src->size();
                auto detachable_view = DigitalIntervalSeries::createView(src, c0, c1);
                detachable_view->addEvent(ClockTicksInterval{
                        to_ticks(TimeFrameIndex{TestStochastic::kDefaultMaxFrameIndex - 2}),
                        to_ticks(TimeFrameIndex{TestStochastic::kDefaultMaxFrameIndex})});
                if (src->version() != src_ver_before || src->size() != src_size_before) {
                    throw std::logic_error(
                            "Law A3 violation: mutating DigitalIntervalSeries view altered parent container");
                }
            }
            return true;
        }

        case DM_DataType::Analog: {
            auto const src = session.dm->getData<AnalogTimeSeries>(key);
            if (!src) {
                return false;
            }
            auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
            auto const to_ticks = [&src](TimeFrameIndex t) -> ClockTicks {
                auto const tf = src->getTimeFrame();
                return (tf && tf->getTotalFrameCount() > 0) ? tf->getTimeAtIndex(t) : ClockTicks{t.getValue()};
            };
            ClockTicks const c0 = to_ticks(t0);
            ClockTicks const c1 = to_ticks(t1);
            if ((rng() & 1ULL) == 0ULL) {
                pinAnalogView(
                        AnalogTimeSeries::createView(src, c0, c1),
                        key,
                        "AnalogTimeSeries::createView(range)",
                        step);
            } else {
                auto const [sub_t0, sub_t1] = randomSubRangeInside(t0, t1, rng);
                std::shared_ptr<AnalogTimeSeries> nested;
                {
                    auto view1 = AnalogTimeSeries::createView(src, c0, c1);
                    nested = AnalogTimeSeries::createView(view1, to_ticks(sub_t0), to_ticks(sub_t1));
                }
                pinAnalogView(
                        std::move(nested),
                        key,
                        "AnalogTimeSeries::createView(nested)",
                        step);
            }
            return true;
        }

        case DM_DataType::Tensor: {
            auto const src = session.dm->getData<TensorData>(key);
            if (!src || src->ndim() != 2U || src->numColumns() == 0U || src->numRows() == 0U) {
                return false;
            }
            if (key == "ten_lazy" || !src->isContiguous()) {
                pinTensorSnapshot(
                        std::make_shared<TensorData>(src->toArmadillo()),
                        key,
                        "TensorData::toArmadillo(lazy_snapshot)",
                        step);
                return true;
            }

            switch (rng() % 3ULL) {
                case 0ULL:
                    // Shallow CoW copy sharing DenseTensorStorage / ArmadilloTensorStorage
                    pinTensorSnapshot(
                            std::make_shared<TensorData>(*src),
                            key,
                            "TensorData::shallowCopy(CoW)",
                            step);
                    break;
                case 1ULL: {
                    // Direct TensorColumnAnalogStorage zero-copy column view
                    std::size_t const col = TestStochastic::randomIndex(rng, src->numColumns());
                    auto time_storage = TimeIndexStorageFactory::createDenseFromZero(src->numRows());
                    auto col_series = AnalogTimeSeries::createFromStorage(
                            AnalogDataStorageWrapper(TensorColumnAnalogStorage(src, col)),
                            std::move(time_storage));
                    col_series->setTimeFrame(session.primary_clock);
                    pinAnalogView(
                            std::move(col_series),
                            key,
                            "TensorColumnAnalogStorage(column_view)",
                            step);
                    break;
                }
                default: {
                    // ViewAnalogDataStorage slice of a TensorColumnAnalogStorage channel whose
                    // intermediate AnalogTimeSeries goes out of scope immediately!
                    std::size_t const col = TestStochastic::randomIndex(rng, src->numColumns());
                    std::int64_t max_row =
                            static_cast<std::int64_t>(src->numRows()) - 1;
                    if (session.primary_clock && session.primary_clock->getTotalFrameCount() > 0) {
                        max_row = std::min(
                                max_row,
                                static_cast<std::int64_t>(session.primary_clock->getTotalFrameCount()) - 1);
                    }
                    auto const [r0, r1] = TestStochastic::randomOrderedFrameRange(rng, max_row);
                    std::shared_ptr<AnalogTimeSeries> sliced_col;
                    {
                        auto time_storage =
                                TimeIndexStorageFactory::createDenseFromZero(src->numRows());
                        auto col_series = AnalogTimeSeries::createFromStorage(
                                AnalogDataStorageWrapper(TensorColumnAnalogStorage(src, col)),
                                std::move(time_storage));
                        col_series->setTimeFrame(session.primary_clock);
                        auto const to_ticks = [&col_series](TimeFrameIndex t) -> ClockTicks {
                            auto const tf = col_series->getTimeFrame();
                            return (tf && tf->getTotalFrameCount() > 0) ? tf->getTimeAtIndex(t)
                                                                        : ClockTicks{t.getValue()};
                        };
                        sliced_col = AnalogTimeSeries::createView(
                                col_series, to_ticks(r0), to_ticks(r1));
                    }
                    pinAnalogView(
                            std::move(sliced_col),
                            key,
                            "TensorColumnAnalogStorage::createView(slice)",
                            step);
                    break;
                }
            }
            return true;
        }

        case DM_DataType::Points:
        case DM_DataType::Line:
        case DM_DataType::Mask:
        case DM_DataType::RaggedAnalog: {
            struct RaggedViewLabels {
                std::string_view range;
                std::string_view entity_ids;
                std::string_view full;
                std::string_view nested;
                std::string_view with_tf;
            };

            auto pin_ragged = [&]<typename DerivedT>(
                                      auto pin_fn,
                                      RaggedViewLabels const & labels) -> bool {
                auto const src = session.dm->getData<DerivedT>(key);
                if (!src) {
                    return false;
                }
                auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
                constexpr std::uint64_t kModeCount =
                        DerivedT::DataTraits::has_entity_ids ? 5ULL : 4ULL;
                std::uint64_t mode = rng() % kModeCount;
                if constexpr (!DerivedT::DataTraits::has_entity_ids) {
                    if (mode >= 1ULL) {
                        ++mode;
                    }
                }
                switch (mode) {
                    case 0ULL:
                        (this->*pin_fn)(DerivedT::createView(src, t0, t1), key, labels.range, step);
                        break;
                    case 1ULL: {
                        if constexpr (DerivedT::DataTraits::has_entity_ids) {
                            auto const it = session.current_snapshot.containers_by_key.find(key);
                            std::span<EntityId const> const live_ids =
                                    (it != session.current_snapshot.containers_by_key.end())
                                            ? std::span<EntityId const>{it->second.sorted_unique_ids}
                                            : std::span<EntityId const>{};
                            auto const subset = TestStochastic::pickRandomEntityIdSubset(
                                    live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
                            (this->*pin_fn)(DerivedT::createView(src, subset), key, labels.entity_ids, step);
                        }
                        break;
                    }
                    case 2ULL:
                        (this->*pin_fn)(DerivedT::createFullView(src), key, labels.full, step);
                        break;
                    case 3ULL: {
                        auto const [sub_t0, sub_t1] = randomSubRangeInside(t0, t1, rng);
                        std::shared_ptr<DerivedT> nested;
                        {
                            auto view1 = DerivedT::createView(src, t0, t1);
                            nested = DerivedT::createView(view1, sub_t0, sub_t1);
                        }
                        (this->*pin_fn)(std::move(nested), key, labels.nested, step);
                        break;
                    }
                    default: {
                        auto const alt_tf = session.secondary_clock ? session.secondary_clock
                                                                    : session.primary_clock;
                        (this->*pin_fn)(DerivedT::withTimeFrame(src, alt_tf), key, labels.with_tf, step);
                        break;
                    }
                }

                // Reverse view-to-parent guard: non-owning ragged view must reject mutation cleanly
                if ((rng() & 3ULL) == 0ULL) {
                    auto guard_view = DerivedT::createView(src, t0, t1);
                    bool threw = false;
                    try {
                        guard_view->clearAll(NotifyObservers::No);
                    } catch (std::runtime_error const &) {
                        threw = true;
                    }
                    if (!threw) {
                        throw std::logic_error(
                                "Law A3 violation: non-owning RaggedTimeSeries view accepted clearAll()");
                    }
                }
                return true;
            };

            if (chosen.data_type == DM_DataType::Points) {
                return pin_ragged.template operator()<PointData>(
                        &FrozenCowViewPool::pinPointView,
                        RaggedViewLabels{
                                .range = "PointData::createView(range)",
                                .entity_ids = "PointData::createView(EntityIds)",
                                .full = "PointData::createFullView",
                                .nested = "PointData::createView(nested)",
                                .with_tf = "PointData::withTimeFrame"});
            }
            if (chosen.data_type == DM_DataType::Line) {
                return pin_ragged.template operator()<LineData>(
                        &FrozenCowViewPool::pinLineView,
                        RaggedViewLabels{
                                .range = "LineData::createView(range)",
                                .entity_ids = "LineData::createView(EntityIds)",
                                .full = "LineData::createFullView",
                                .nested = "LineData::createView(nested)",
                                .with_tf = "LineData::withTimeFrame"});
            }
            if (chosen.data_type == DM_DataType::RaggedAnalog) {
                return pin_ragged.template operator()<RaggedAnalogTimeSeries>(
                        &FrozenCowViewPool::pinRaggedAnalogView,
                        RaggedViewLabels{
                                .range = "RaggedAnalogTimeSeries::createView(range)",
                                .entity_ids = "",
                                .full = "RaggedAnalogTimeSeries::createFullView",
                                .nested = "RaggedAnalogTimeSeries::createView(nested)",
                                .with_tf = "RaggedAnalogTimeSeries::withTimeFrame"});
            }
            return pin_ragged.template operator()<MaskData>(
                    &FrozenCowViewPool::pinMaskView,
                    RaggedViewLabels{
                            .range = "MaskData::createView(range)",
                            .entity_ids = "MaskData::createView(EntityIds)",
                            .full = "MaskData::createFullView",
                            .nested = "MaskData::createView(nested)",
                            .with_tf = "MaskData::withTimeFrame"});
        }
        case DM_DataType::Video:
        case DM_DataType::Images:
        case DM_DataType::Time:
        case DM_DataType::Unknown:
            return false;
    }
    return false;
}

std::optional<std::string> FrozenCowViewPool::verifyAllPinnedViews(std::size_t current_step) const {
    for (PinnedEntry const & entry: m_entries) {
        ComputedViewFingerprint const actual = computeEntryFingerprint(entry.handle);
        if (!actual.structural_ok ||
            actual.primary_count != entry.expected_primary_count ||
            actual.secondary_count != entry.expected_secondary_count ||
            actual.bit_digest != entry.expected_bit_digest) {
            std::ostringstream oss;
            oss << "Law A3 (Frozen CoW View Isolation) violated at step " << current_step
                << " for view '" << entry.view_kind << "' of container '" << entry.source_key
                << "' (pinned at step " << entry.pinned_at_step << "): ";
            if (!actual.structural_ok) {
                oss << actual.structural_error;
            } else {
                oss << "expected (count=" << entry.expected_primary_count
                    << ", aux=" << entry.expected_secondary_count << ", digest=0x" << std::hex
                    << std::setw(16) << std::setfill('0') << entry.expected_bit_digest << std::dec
                    << ") but observed (count=" << actual.primary_count
                    << ", aux=" << actual.secondary_count << ", digest=0x" << std::hex
                    << std::setw(16) << std::setfill('0') << actual.bit_digest << std::dec << ")";
            }
            return oss.str();
        }
    }
    return std::nullopt;
}

// ============================================================================
// MultiClockTimeEntityTracker Implementation
// ============================================================================

void MultiClockTimeEntityTracker::reset() noexcept {
    m_primary_time_entities.clear();
    m_secondary_time_entities.clear();
    m_group_alpha_time_entities.clear();
    m_group_beta_time_entities.clear();
}

EntityId MultiClockTimeEntityTracker::recordAndCheckMint(
        std::string_view clock_key,
        std::int64_t frame_value,
        EntityId minted_id) {
    if (minted_id == EntityId{0}) {
        throw std::logic_error("DataManager::ensureTimeEntityId returned sentinel EntityId{0}");
    }
    bool const is_primary = (clock_key == "time");
    auto & own_map = is_primary ? m_primary_time_entities : m_secondary_time_entities;
    auto const & sibling_map = is_primary ? m_secondary_time_entities : m_primary_time_entities;

    auto const [it, inserted] = own_map.emplace(frame_value, minted_id);
    if (!inserted && it->second != minted_id) {
        throw std::logic_error(
                "TimeEntity idempotency failure: ensureTimeEntityId returned different EntityId for same (TimeKey, TimeFrameIndex)");
    }
    if (auto const sib_it = sibling_map.find(frame_value);
        sib_it != sibling_map.end() && sib_it->second == minted_id) {
        throw std::logic_error(
                "TimeEntity cross-clock collision: 'time' and 'fast_clk' yielded identical EntityId at same frame index");
    }
    return minted_id;
}

void MultiClockTimeEntityTracker::seedSessionTimeEntities(
        MethodFuzzSession & session,
        std::mt19937_64 & rng) {
    reset();
    DataManager & dm = *session.dm;
    TimeKey const primary_tk("time");
    TimeKey const secondary_tk("fast_clk");

    // Deliberately include overlapping TimeFrameIndex{0} and {3} on BOTH clocks so cross-clock
    // namespace isolation and mixed-group conversion are stressed on every seed.
    std::array<std::int64_t, 4> const primary_seed_frames = {
            0,
            3,
            TestStochastic::randomInt64(rng, 4, 19),
            TestStochastic::randomInt64(rng, 20, 39)};
    std::array<std::int64_t, 5> const secondary_seed_frames = {
            0,
            3,
            TestStochastic::randomInt64(rng, 4, 30),
            TestStochastic::randomInt64(rng, 31, 55),
            TestStochastic::randomInt64(rng, 56, 79)};

    for (std::int64_t const f: primary_seed_frames) {
        EntityId const id = Neuralyzer::Entity::ensureTimeEntityId(dm, primary_tk, TimeFrameIndex{f});
        EntityId const repeat_id = Neuralyzer::Entity::ensureTimeEntityId(dm, primary_tk, TimeFrameIndex{f});
        if (id != repeat_id) {
            throw std::logic_error("ensureTimeEntityId failed immediate idempotency on 'time'");
        }
        (void) recordAndCheckMint("time", f, id);
    }

    for (std::int64_t const f: secondary_seed_frames) {
        EntityId const id = Neuralyzer::Entity::ensureTimeEntityId(dm, secondary_tk, TimeFrameIndex{f});
        (void) recordAndCheckMint("fast_clk", f, id);
    }

    if (EntityGroupManager * gm = dm.getEntityGroupManager()) {
        std::size_t idx = 0;
        for (auto const & [_, id]: m_primary_time_entities) {
            if ((idx % 2U) == 0U && session.group_alpha.isValid()) {
                gm->addEntityToGroup(session.group_alpha, id);
                m_group_alpha_time_entities.push_back(id);
            } else if (session.group_beta.isValid()) {
                gm->addEntityToGroup(session.group_beta, id);
                m_group_beta_time_entities.push_back(id);
            }
            ++idx;
        }
        idx = 0;
        for (auto const & [_, id]: m_secondary_time_entities) {
            if ((idx % 2U) == 0U && session.group_beta.isValid()) {
                gm->addEntityToGroup(session.group_beta, id);
                m_group_beta_time_entities.push_back(id);
            } else if (session.group_alpha.isValid()) {
                gm->addEntityToGroup(session.group_alpha, id);
                m_group_alpha_time_entities.push_back(id);
            }
            ++idx;
        }
        std::ranges::sort(m_group_alpha_time_entities);
        std::ranges::sort(m_group_beta_time_entities);
    }

    session.current_snapshot = captureIdentitySnapshot(dm);
    auto const ledger_errs = session.ledger.recordSnapshot(session.current_snapshot);
    if (!ledger_errs.empty()) {
        throw std::logic_error("TombstoneLedger rejected seeded TimeEntities: " + ledger_errs.front());
    }
}

ContractTargetScope MultiClockTimeEntityTracker::executeRandomClockMintStep(
        MethodFuzzSession & session,
        std::mt19937_64 & rng) {
    bool const use_primary = ((rng() & 1ULL) != 0ULL);
    std::string_view const clk_sv = use_primary ? "time" : "fast_clk";
    TimeKey const tk{std::string(clk_sv)};
    std::int64_t const max_idx = use_primary ? 39 : 79;

    if ((rng() & 1ULL) != 0ULL) {
        std::int64_t const frame = TestStochastic::randomInt64(rng, 0, max_idx);
        EntityId const id = Neuralyzer::Entity::ensureTimeEntityId(*session.dm, tk, TimeFrameIndex{frame});
        (void) recordAndCheckMint(clk_sv, frame, id);
        return ContractTargetScope::forClock(
                std::string(clk_sv),
                "DataManager::ensureTimeEntityId(" + std::string(clk_sv) + ")");
    }

    std::int64_t const s = TestStochastic::randomInt64(rng, 0, max_idx);
    std::int64_t const e = std::min(max_idx, s + TestStochastic::randomInt64(rng, 0, 2));
    auto const ids = Neuralyzer::Entity::ensureTimeEntityIds(*session.dm, tk, TimeFrameIndex{s}, TimeFrameIndex{e});
    auto const expected_len = static_cast<std::size_t>(e - s + 1);
    if (ids.size() != expected_len) {
        throw std::logic_error("DataManager::ensureTimeEntityIds returned unexpected vector length");
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
        (void) recordAndCheckMint(clk_sv, s + static_cast<std::int64_t>(i), ids[i]);
    }
    return ContractTargetScope::forClock(
            std::string(clk_sv),
            "DataManager::ensureTimeEntityIds(" + std::string(clk_sv) + ")");
}

std::optional<std::string> MultiClockTimeEntityTracker::verifyInvariants(
        MethodFuzzSession const & session) const {
    DataManager const & dm = *session.dm;
    EntityRegistry const * reg = dm.getEntityRegistry();
    IdentitySnapshot const & snap = session.current_snapshot;

    auto verify_clock_map = [&](std::string_view clk_name,
                                std::map<std::int64_t, EntityId> const & expected_map)
            -> std::optional<std::string> {
        TimeKey const expected_tk{std::string(clk_name)};
        for (auto const & [frame_val, id]: expected_map) {
            if (reg != nullptr && !reg->isAlive(id)) {
                std::ostringstream oss;
                oss << "Multi-clock TimeEntity invariant violated: TimeEntity " << id.id
                    << " on clock '" << clk_name << "' (frame=" << frame_val
                    << ") was unexpectedly tombstoned";
                return oss.str();
            }
            if (std::ranges::binary_search(snap.sorted_owning_container_live_ids, id)) {
                std::ostringstream oss;
                oss << "Multi-clock TimeEntity invariant violated: TimeEntity " << id.id
                    << " on clock '" << clk_name << "' collided with an owning container EntityId";
                return oss.str();
            }
            auto const resolved = Neuralyzer::Entity::resolveTimeEntity(dm, id);
            if (!resolved.has_value() ||
                resolved->first != expected_tk ||
                resolved->second != TimeFrameIndex{frame_val}) {
                std::ostringstream oss;
                oss << "Multi-clock TimeEntity invariant violated: resolveTimeEntity(" << id.id
                    << ") failed round-trip for (" << clk_name << ", " << frame_val << ")";
                return oss.str();
            }
        }
        return std::nullopt;
    };

    if (auto err = verify_clock_map("time", m_primary_time_entities)) {
        return err;
    }
    if (auto err = verify_clock_map("fast_clk", m_secondary_time_entities)) {
        return err;
    }

    // Non-TimeEntity discrete element IDs and tombstoned IDs must never resolve as TimeEntity
    if (!snap.sorted_owning_container_live_ids.empty()) {
        EntityId const sample_elem = snap.sorted_owning_container_live_ids.front();
        if (Neuralyzer::Entity::resolveTimeEntity(dm, sample_elem).has_value()) {
            std::ostringstream oss;
            oss << "Multi-clock TimeEntity invariant violated: resolveTimeEntity(" << sample_elem.id
                << ") accepted a discrete container element EntityId";
            return oss.str();
        }
    }
    if (!snap.sorted_registry_tombstoned_ids.empty()) {
        EntityId const sample_dead = snap.sorted_registry_tombstoned_ids.front();
        if (Neuralyzer::Entity::resolveTimeEntity(dm, sample_dead).has_value()) {
            std::ostringstream oss;
            oss << "Multi-clock TimeEntity invariant violated: resolveTimeEntity(" << sample_dead.id
                << ") accepted a tombstoned EntityId";
            return oss.str();
        }
    }

    // Verify mixed-group per-clock filtering & cross-clock conversion against convert_time_index()
    auto verify_group_clocks = [&](GroupId gid,
                                   std::vector<EntityId> const & expected_time_ids)
            -> std::optional<std::string> {
        if (!gid.isValid() || !session.primary_clock || !session.secondary_clock) {
            return std::nullopt;
        }
        std::vector<TimeFrameIndex> exp_primary;
        std::vector<TimeFrameIndex> exp_secondary;
        std::vector<TimeFrameIndex> exp_conv_to_primary;
        std::vector<TimeFrameIndex> exp_conv_to_secondary;

        for (EntityId const tid: expected_time_ids) {
            auto const resolved = Neuralyzer::Entity::resolveTimeEntity(dm, tid);
            if (!resolved.has_value()) {
                return "Mixed-group TimeEntity missing from resolveTimeEntity()";
            }
            if (resolved->first == TimeKey("time")) {
                exp_primary.push_back(resolved->second);
                exp_conv_to_primary.push_back(resolved->second);
                exp_conv_to_secondary.push_back(convert_time_index(
                        resolved->second,
                        session.primary_clock.get(),
                        session.secondary_clock.get()));
            } else if (resolved->first == TimeKey("fast_clk")) {
                exp_secondary.push_back(resolved->second);
                exp_conv_to_secondary.push_back(resolved->second);
                exp_conv_to_primary.push_back(convert_time_index(
                        resolved->second,
                        session.secondary_clock.get(),
                        session.primary_clock.get()));
            }
        }

        auto got_primary = Neuralyzer::Entity::getTimeIndicesInGroup(dm, gid, TimeKey("time"));
        auto got_secondary = Neuralyzer::Entity::getTimeIndicesInGroup(dm, gid, TimeKey("fast_clk"));
        auto got_conv_primary = Neuralyzer::Entity::getTimeIndicesInGroupConverted(dm, gid, TimeKey("time"));
        auto got_conv_secondary = Neuralyzer::Entity::getTimeIndicesInGroupConverted(dm, gid, TimeKey("fast_clk"));

        std::ranges::sort(exp_primary);
        std::ranges::sort(got_primary);
        std::ranges::sort(exp_secondary);
        std::ranges::sort(got_secondary);
        std::ranges::sort(exp_conv_to_primary);
        std::ranges::sort(got_conv_primary);
        std::ranges::sort(exp_conv_to_secondary);
        std::ranges::sort(got_conv_secondary);

        if (got_primary != exp_primary || got_secondary != exp_secondary) {
            return "getTimeIndicesInGroup() mismatch on mixed discrete/TimeEntity group";
        }
        if (got_conv_primary != exp_conv_to_primary || got_conv_secondary != exp_conv_to_secondary) {
            return "getTimeIndicesInGroupConverted() cross-clock conversion mismatch";
        }
        return std::nullopt;
    };

    if (auto err = verify_group_clocks(session.group_alpha, m_group_alpha_time_entities)) {
        return err;
    }
    if (auto err = verify_group_clocks(session.group_beta, m_group_beta_time_entities)) {
        return err;
    }

    return std::nullopt;
}

}// namespace Neuralyzer::Entity::OracleV2
