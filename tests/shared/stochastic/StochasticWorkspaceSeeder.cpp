/**
 * @file StochasticWorkspaceSeeder.cpp
 * @brief Implementation of reusable DataManager multi-clock and multi-family workspace seeding
 */
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/StochasticDataBuilders.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace Neuralyzer::TestStochastic {

namespace {

template<typename DerivedT>
void seedRaggedPair(
        DataManager & dm,
        char const * key_a,
        char const * key_b,
        std::mt19937_64 & rng,
        std::uint64_t & next_payload_serial,
        std::vector<HostedDataSlot> & out_slots) {
    constexpr DM_DataType kDataType = Neuralyzer::TypeTraits::containerToDmDataType<DerivedT>();
    for (char const * key: {key_a, key_b}) {
        auto obj = makeRandomRaggedContainer<DerivedT>(rng, next_payload_serial);
        dm.setData(key, std::move(obj), TimeKey("time"));
        out_slots.push_back(HostedDataSlot{.key = key, .data_type = kDataType});
    }
}

}// namespace

TwoClockHandles seedTwoClockWorkspace(DataManager & dm) {
    TwoClockHandles handles;

    std::vector<int> primary_ticks(40);
    for (int i = 0; i < 40; ++i) {
        primary_ticks[static_cast<std::size_t>(i)] = i * 10;
    }
    handles.primary_clock = std::make_shared<TimeFrame>(primary_ticks);
    dm.removeTime(TimeKey("time"));
    dm.setTime(TimeKey("time"), handles.primary_clock);

    std::vector<int> secondary_ticks(80);
    for (int i = 0; i < 80; ++i) {
        secondary_ticks[static_cast<std::size_t>(i)] = i * 5;
    }
    handles.secondary_clock = std::make_shared<TimeFrame>(secondary_ticks);
    dm.setTime(TimeKey("fast_clk"), handles.secondary_clock);

    return handles;
}

void seedWorkspaceFamily(
        DataManager & dm,
        DM_DataType family,
        std::shared_ptr<TimeFrame> const & primary_clock,
        std::mt19937_64 & rng,
        std::uint64_t & next_payload_serial,
        std::vector<HostedDataSlot> & out_slots) {
    switch (family) {
        case DM_DataType::Points:
            seedRaggedPair<PointData>(
                    dm, "pts_a", "pts_b", rng, next_payload_serial, out_slots);
            break;
        case DM_DataType::Line:
            seedRaggedPair<LineData>(
                    dm, "line_a", "line_b", rng, next_payload_serial, out_slots);
            break;
        case DM_DataType::Mask:
            seedRaggedPair<MaskData>(
                    dm, "mask_a", "mask_b", rng, next_payload_serial, out_slots);
            break;
        case DM_DataType::DigitalEvent:
            for (char const * key: {"ev_a", "ev_b"}) {
                dm.setData(key, makeRandomDigitalEventSeries(rng), TimeKey("time"));
                out_slots.push_back(HostedDataSlot{.key = key, .data_type = family});
            }
            break;
        case DM_DataType::DigitalInterval:
            for (char const * key: {"iv_dis_a", "iv_dis_b"}) {
                dm.setData(key, makeRandomDisjointIntervalSeries(rng), TimeKey("time"));
                out_slots.push_back(HostedDataSlot{.key = key, .data_type = family});
            }
            for (char const * key: {"iv_ovl_a", "iv_ovl_b"}) {
                dm.setData(
                        key,
                        makeRandomOverlappingIntervalSeries(primary_clock, rng),
                        TimeKey("time"));
                out_slots.push_back(HostedDataSlot{.key = key, .data_type = family});
            }
            break;
        case DM_DataType::Analog:
            dm.setData("ana_dense", makeSampleDenseAnalogTimeSeries(), TimeKey("time"));
            out_slots.push_back(HostedDataSlot{.key = "ana_dense", .data_type = family});

            dm.setData("ana_sparse", makeSampleSparseAnalogTimeSeries(), TimeKey("time"));
            out_slots.push_back(HostedDataSlot{.key = "ana_sparse", .data_type = family});
            break;
        case DM_DataType::Tensor: {
            dm.setData("ten_ord", makeSampleOrdinalTensor(), TimeKey("time"));
            out_slots.push_back(HostedDataSlot{.key = "ten_ord", .data_type = family});

            dm.setData("ten_iv", makeSampleIntervalTensor(primary_clock), TimeKey("time"));
            out_slots.push_back(HostedDataSlot{.key = "ten_iv", .data_type = family});

            dm.setData("ten_time", makeSampleTimeIndexedTensor(primary_clock), TimeKey("time"));
            out_slots.push_back(HostedDataSlot{.key = "ten_time", .data_type = family});

            // Collect real live foreign-key EntityIds (both discrete element + ContainerEntity)
            // when available in dm so fuzzing verifies non-ownership across live entities.
            std::vector<EntityId> fk_ids;
            if (auto const line_a = dm.getData<LineData>("line_a")) {
                for (auto const elem: line_a->elementsView()) {
                    if (elem.id().isValid()) {
                        fk_ids.push_back(elem.id());
                        if (fk_ids.size() == 2U) {
                            break;
                        }
                    }
                }
                EntityId const cid = dm.resolveDataKey("line_a");
                if (cid.isValid()) {
                    fk_ids.push_back(cid);
                }
            }
            if (fk_ids.empty()) {
                fk_ids = {EntityId{1}, EntityId{2}, EntityId{3}};
            }
            dm.setData("ten_eid", makeSampleEntityIdTensor(std::move(fk_ids), primary_clock), TimeKey("time"));
            out_slots.push_back(HostedDataSlot{.key = "ten_eid", .data_type = family});

            dm.setData("ten_lazy", makeSampleLazyColumnTensor(), TimeKey("time"));
            out_slots.push_back(HostedDataSlot{.key = "ten_lazy", .data_type = family});
            break;
        }
        case DM_DataType::RaggedAnalog: {
            auto builder = RaggedAnalogTimeSeries::builder();
            for (std::int64_t f = 0; f < 10; f += 2) {
                builder.append(TimeFrameIndex{f}, static_cast<float>(f) * 0.5f + 1.0f);
                if ((f % 4) == 0) {
                    builder.append(TimeFrameIndex{f}, static_cast<float>(f) * 0.5f + 2.5f);
                }
            }
            dm.setData("rana_a", std::move(builder).build(primary_clock), TimeKey("time"));
            out_slots.push_back(HostedDataSlot{.key = "rana_a", .data_type = family});
            break;
        }
        case DM_DataType::Media:
        case DM_DataType::Time:
        case DM_DataType::Unknown:
            break;
    }
}

std::string siblingDiscreteContainerKey(std::string const & primary_key) {
    if (primary_key == "pts_a") {
        return "pts_b";
    }
    if (primary_key == "pts_b") {
        return "pts_a";
    }
    if (primary_key == "line_a") {
        return "line_b";
    }
    if (primary_key == "line_b") {
        return "line_a";
    }
    if (primary_key == "mask_a") {
        return "mask_b";
    }
    if (primary_key == "mask_b") {
        return "mask_a";
    }
    if (primary_key == "ev_a") {
        return "ev_b";
    }
    return "ev_a";
}

std::string siblingIntervalContainerKey(
        std::string const & primary_key,
        std::mt19937_64 & rng) {
    static constexpr std::array<std::string_view, 4> kIntervalKeys = {
            "iv_dis_a", "iv_dis_b", "iv_ovl_a", "iv_ovl_b"};
    std::string candidate{kIntervalKeys[randomIndex(rng, kIntervalKeys.size())]};
    if (candidate == primary_key) {
        candidate = (primary_key == "iv_dis_a") ? "iv_dis_b" : "iv_dis_a";
    }
    return candidate;
}

TwoClockHandles seedAllWorkspaceFamilies(
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_payload_serial,
        std::vector<HostedDataSlot> & out_slots) {
    auto clocks = seedTwoClockWorkspace(dm);
    for (DM_DataType const family: kSeededWorkspaceFamilies) {
        seedWorkspaceFamily(dm, family, clocks.primary_clock, rng, next_payload_serial, out_slots);
    }
    seedWorkspaceFamily(
            dm, DM_DataType::RaggedAnalog, clocks.primary_clock, rng, next_payload_serial, out_slots);
    return clocks;
}

std::vector<LiveContainerEntry> collectLiveContainers(DataManager & dm) {
    std::vector<LiveContainerEntry> out;
    EntityRegistry const * reg = dm.getEntityRegistry();
    if (reg == nullptr) {
        return out;
    }
    auto const cids = dm.getAllContainerIds();
    out.reserve(cids.size());
    for (EntityId const cid: cids) {
        std::string key = reg->containerName(cid);
        if (key.empty()) {
            continue;
        }
        out.push_back(LiveContainerEntry{
                .container_id = cid,
                .key = std::move(key),
                .data_type = dm.getType(cid),
                .clock_id = dm.getClockId(cid),
                .time_key = dm.getTimeKey(cid).str()});
    }
    std::ranges::sort(out, [](LiveContainerEntry const & a, LiveContainerEntry const & b) {
        return a.key < b.key;
    });
    return out;
}

std::vector<std::string> collectLiveClockKeys(DataManager & dm) {
    std::vector<std::string> out;
    for (TimeKey const & tk: dm.getTimeFrameKeys()) {
        if (!tk.empty()) {
            out.push_back(tk.str());
        }
    }
    std::ranges::sort(out);
    return out;
}

std::vector<EntityId> collectOwnedDiscreteElements(DataManager & dm, EntityId const container_id) {
    std::vector<EntityId> out;
    if (!container_id.isValid()) {
        return out;
    }
    if (auto const pts = dm.getData<PointData>(container_id)) {
        for (auto const elem: pts->elementsView()) {
            if (elem.id().isValid()) {
                out.push_back(elem.id());
            }
        }
    } else if (auto const lines = dm.getData<LineData>(container_id)) {
        for (auto const elem: lines->elementsView()) {
            if (elem.id().isValid()) {
                out.push_back(elem.id());
            }
        }
    } else if (auto const masks = dm.getData<MaskData>(container_id)) {
        for (auto const elem: masks->elementsView()) {
            if (elem.id().isValid()) {
                out.push_back(elem.id());
            }
        }
    } else if (auto const ev = dm.getData<DigitalEventSeries>(container_id)) {
        out.reserve(ev->size());
        for (std::size_t i = 0U; i < ev->size(); ++i) {
            EntityId const id = ev->getStoredEntityId(i);
            if (id.isValid()) {
                out.push_back(id);
            }
        }
    } else if (auto const iv = dm.getData<DigitalIntervalSeries>(container_id)) {
        out.reserve(iv->size());
        for (std::size_t i = 0U; i < iv->size(); ++i) {
            EntityId const id = iv->getStoredEntityId(i);
            if (id.isValid()) {
                out.push_back(id);
            }
        }
    }
    return out;
}

}// namespace Neuralyzer::TestStochastic
