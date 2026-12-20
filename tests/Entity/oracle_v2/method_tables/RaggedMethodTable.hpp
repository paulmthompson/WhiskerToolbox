/**
 * @file RaggedMethodTable.hpp
 * @brief Shared RaggedTimeSeries<TData> declarative method-contract catalog for PointData, LineData, and MaskData
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_RAGGED_METHOD_TABLE_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_RAGGED_METHOD_TABLE_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "DataManager.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"
#include "oracle_v2/DataObjectMethodTable.hpp"
#include "oracle_v2/method_tables/MethodTableHelpers.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/StochasticDataBuilders.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <array>
#include <cstddef>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Neuralyzer::Entity::OracleV2::MethodTables {

/**
 * @brief Templated method-contract catalog for any RaggedTimeSeries-derived DataObject
 *        (`PointData`, `LineData`, `MaskData`).
 */
template<Neuralyzer::TypeTraits::RaggedContainer DerivedT>
struct RaggedMethodCatalog {
    using TData = Neuralyzer::TypeTraits::element_type_t<DerivedT>;
    static constexpr std::string_view kType =
            Neuralyzer::TypeTraits::containerToString<DerivedT>();

    static MethodInvocationOutcome invokeQueryAtTime(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        TimeFrameIndex const t = TestStochastic::randomFrame(rng);
        std::size_t data_cnt = 0;
        for (auto const & elem: primary.getAtTime(t)) {
            (void) elem;
            ++data_cnt;
        }
        std::size_t id_cnt = 0;
        for (EntityId const eid: primary.getEntityIdsAtTime(t)) {
            if (eid == EntityId{0}) {
                throw std::logic_error("Registered RaggedTimeSeries yielded sentinel EntityId{0}");
            }
            ++id_cnt;
        }
        if (data_cnt != id_cnt) {
            throw std::logic_error("RaggedTimeSeries getAtTime vs getEntityIdsAtTime count mismatch");
        }
        std::uint32_t const frame_ver = primary.versionAtTime(t);
        if ((data_cnt == 0U && frame_ver != 0U) || (data_cnt > 0U && frame_ver == 0U)) {
            throw std::logic_error("RaggedTimeSeries versionAtTime empty vs non-empty invariant violated");
        }
        if (session.secondary_clock) {
            for (auto const & elem: primary.getAtTime(t, *session.secondary_clock)) {
                (void) elem;
            }
        }
        (void) primary.getTimeCount();
        (void) primary.getMaxEntriesAtAnyTime();
        (void) primary.getTotalEntryCount();
        (void) primary.getImageSize();
        (void) primary.isStorageContiguous();
        (void) primary.isLazy();
        (void) primary.version();

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "getAtTime_and_getEntityIdsAtTime"};
    }

    static MethodInvocationOutcome invokeLookupByEntityId(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto const live_ids = currentContainerIds(session, key);
        std::vector<EntityId> query_ids;
        query_ids.reserve(2U);
        if (!live_ids.empty()) {
            EntityId const live_id =
                    live_ids[TestStochastic::randomIndex(rng, live_ids.size())];
            auto const by_get_time = primary.getTimeByEntityId(live_id);
            auto const by_find_time = primary.findTimeByEntityId(live_id);
            if (!primary.getDataByEntityId(live_id).has_value() ||
                !by_get_time.has_value() ||
                by_find_time != by_get_time) {
                throw std::logic_error("RaggedTimeSeries failed reverse lookup for live EntityId");
            }
            query_ids.push_back(live_id);
        }
        EntityId const missing_id{session.current_snapshot.max_allocated_entity_id.id + 5ULL};
        if (primary.getDataByEntityId(missing_id).has_value() ||
            primary.findTimeByEntityId(missing_id).has_value() ||
            primary.findTimeByEntityId(EntityId{0}).has_value()) {
            throw std::logic_error("RaggedTimeSeries returned value for unallocated or sentinel EntityId");
        }
        query_ids.push_back(missing_id);

        std::size_t found_batch = 0;
        for (auto const & [eid, data_ref]: primary.getDataByEntityIds(query_ids)) {
            (void) eid;
            (void) data_ref;
            ++found_batch;
        }
        if (!live_ids.empty() && found_batch != 1U) {
            throw std::logic_error("RaggedTimeSeries getDataByEntityIds batch mismatch");
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "getDataByEntityId_and_getTimeByEntityId"};
    }

    static MethodInvocationOutcome invokeRangeIteration(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        std::size_t flat_count = 0;
        for (auto const elem: primary.elementsView()) {
            (void) elem.time();
            (void) elem.id();
            (void) elem.data();
            ++flat_count;
        }
        if (flat_count != primary.getTotalEntryCount()) {
            throw std::logic_error("RaggedTimeSeries elementsView count != getTotalEntryCount");
        }
        std::size_t view_count = 0;
        for (auto const elem: primary.view()) {
            (void) elem.time();
            (void) elem.id();
            (void) elem.data();
            ++view_count;
        }
        if (view_count != flat_count) {
            throw std::logic_error("RaggedTimeSeries view() count mismatch");
        }
        TimeFrame const & query_tf =
                ((rng() & 1ULL) != 0ULL && session.secondary_clock)
                        ? *session.secondary_clock
                        : *session.primary_clock;
        for (auto const & tup: primary.getElementsInRange(TimeFrameInterval{t0, t1}, query_tf)) {
            (void) tup;
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "elementsView_view_and_getElementsInRange"};
    }

    static MethodInvocationOutcome invokeDetachedCopiesAndMaterialize(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        switch (rng() % 3ULL) {
            case 0ULL: {
                auto const live_ids = currentContainerIds(session, key);
                auto const subset = TestStochastic::pickRandomEntityIdSubset(
                        live_ids, session.current_snapshot.max_allocated_entity_id, rng);
                auto filtered = primary.createFilteredCopy(subset);
                (void) filtered.getTotalEntryCount();
                break;
            }
            case 1ULL: {
                auto range_copy = primary.createTimeRangeCopy(t0, t1);
                (void) range_copy.getTotalEntryCount();
                break;
            }
            default: {
                auto materialized = primary.materialize();
                materialized->addAtTime(
                        t0,
                        TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++),
                        NotifyObservers::No);
                break;
            }
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "createFilteredCopy_createTimeRangeCopy_and_materialize"};
    }

    static MethodInvocationOutcome invokeGetMutableData(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto const live_ids = currentContainerIds(session, key);
        if (!live_ids.empty()) {
            EntityId const target_id =
                    live_ids[TestStochastic::randomIndex(rng, live_ids.size())];
            auto const target_time = primary.findTimeByEntityId(target_id);
            if (!target_time.has_value()) {
                throw std::logic_error("findTimeByEntityId returned nullopt for live EntityId");
            }
            TimeFrameIndex const t_mod = *target_time;
            std::uint32_t const ver_before = primary.versionAtTime(t_mod);

            std::optional<TimeFrameIndex> bystander_time;
            std::uint32_t bystander_ver_before = 0U;
            for (TimeFrameIndex const t_other: primary.getTimesWithData()) {
                if (t_other != t_mod) {
                    bystander_time = t_other;
                    bystander_ver_before = primary.versionAtTime(t_other);
                    break;
                }
            }

            {
                auto handle = primary.getMutableData(target_id, TestStochastic::randomNotify(rng));
                if (!handle.has_value()) {
                    throw std::logic_error("getMutableData returned nullopt for live EntityId");
                }
                TestStochastic::mutateRaggedPayloadInPlace(**handle, session.next_payload_serial++);
            }

            if (primary.versionAtTime(t_mod) <= ver_before) {
                throw std::logic_error("getMutableData failed to advance versionAtTime on modified frame");
            }
            if (bystander_time.has_value() &&
                primary.versionAtTime(*bystander_time) != bystander_ver_before) {
                throw std::logic_error("getMutableData spuriously modified bystander frame versionAtTime");
            }
        } else {
            (void) primary.getMutableData(EntityId{999999ULL}, NotifyObservers::No);
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::InPlaceValueMutation,
                .scope = makeTargetScope(key, /*require_ver_inc=*/!live_ids.empty()),
                .type_name = kType,
                .method_name = "getMutableData"};
    }

    static MethodInvocationOutcome invokeChangeImageSize(
            MethodFuzzSession & /*session*/,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & /*rng*/) {
        ImageSize const cur = primary.getImageSize();
        if (cur.width <= 0 || cur.height <= 0) {
            primary.setImageSize(ImageSize{.width = 8, .height = 8});
        }
        std::vector<std::pair<TimeFrameIndex, std::uint32_t>> before_stamps;
        before_stamps.reserve(primary.getTimeCount());
        for (TimeFrameIndex const t: primary.getTimesWithData()) {
            before_stamps.emplace_back(t, primary.versionAtTime(t));
        }

        ImageSize const next_size =
                (primary.getImageSize().width == 8)
                        ? ImageSize{.width = 12, .height = 12}
                        : ImageSize{.width = 8, .height = 8};
        primary.changeImageSize(next_size);

        for (auto const & [t, prev_ver]: before_stamps) {
            if (primary.versionAtTime(t) <= prev_ver) {
                throw std::logic_error("changeImageSize failed to advance versionAtTime on active frame");
            }
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::InPlaceValueMutation,
                .scope = makeTargetScope(key, /*require_ver_inc=*/true),
                .type_name = kType,
                .method_name = "changeImageSize"};
    }

    static MethodInvocationOutcome invokeAddAtTimeCopy(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        TimeFrameIndex t = TestStochastic::randomFrame(rng);
        auto const & snap = session.current_snapshot.containers_by_key.at(key);
        if (!snap.elements.empty() && (rng() & 1ULL) != 0ULL) {
            t = TimeFrameIndex{
                    snap.elements[TestStochastic::randomIndex(rng, snap.elements.size())].time_value};
        }
        auto const payload =
                TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++);
        if ((rng() & 3ULL) == 0ULL && session.secondary_clock) {
            (void) primary.addAtTime(
                    TimeIndexAndFrame{t, session.secondary_clock.get()},
                    payload,
                    TestStochastic::randomNotify(rng));
        } else {
            (void) primary.addAtTime(t, payload, TestStochastic::randomNotify(rng));
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "addAtTime_copy"};
    }

    static MethodInvocationOutcome invokeAddAtTimeMoveOrEmplace(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        TimeFrameIndex const t = TestStochastic::randomFrame(rng);
        auto payload =
                TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++);
        if ((rng() & 1ULL) != 0ULL) {
            (void) primary.addAtTime(t, std::move(payload), TestStochastic::randomNotify(rng));
        } else {
            primary.emplaceAtTime(t, std::move(payload));
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "addAtTime_move_or_emplaceAtTime"};
    }

    static MethodInvocationOutcome invokeAddAtTimeBatchVector(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        TimeFrameIndex const t = TestStochastic::randomFrame(rng);
        std::size_t const batch_n = 1U + TestStochastic::randomIndex(rng, 3U);
        std::vector<TData> batch;
        batch.reserve(batch_n);
        for (std::size_t i = 0; i < batch_n; ++i) {
            batch.push_back(
                    TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++));
        }
        if ((rng() & 1ULL) != 0ULL) {
            primary.addAtTime(t, batch, TestStochastic::randomNotify(rng));
        } else {
            primary.addAtTime(t, std::move(batch), TestStochastic::randomNotify(rng));
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "addAtTime_vector_batch"};
    }

    static MethodInvocationOutcome invokeCopyByEntityIds(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        std::string const dst_key = TestStochastic::siblingDiscreteContainerKey(key);
        auto dst_ptr = session.dm->getData<DerivedT>(dst_key);
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
        (void) primary.copyByEntityIds(*dst_ptr, subset, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = makeCopyScope(dst_key, key),
                .type_name = kType,
                .method_name = "copyByEntityIds"};
    }

    static MethodInvocationOutcome invokeClearByEntityId(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto const & snap = session.current_snapshot.containers_by_key.at(key);
        EntityId target_id{session.current_snapshot.max_allocated_entity_id.id + 1ULL};
        if (!snap.elements.empty() && (rng() % 5ULL) != 0ULL) {
            target_id =
                    snap.elements[TestStochastic::randomIndex(rng, snap.elements.size())].id;
        }
        (void) primary.clearByEntityId(target_id, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "clearByEntityId"};
    }

    static MethodInvocationOutcome invokeClearByEntityIds(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
        (void) primary.clearByEntityIds(subset, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "clearByEntityIds"};
    }

    static MethodInvocationOutcome invokeClearAtTime(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        TimeFrameIndex t = TestStochastic::randomFrame(rng);
        auto const & snap = session.current_snapshot.containers_by_key.at(key);
        if (!snap.elements.empty() && (rng() & 1ULL) != 0ULL) {
            t = TimeFrameIndex{
                    snap.elements[TestStochastic::randomIndex(rng, snap.elements.size())].time_value};
        }
        TimeFrame const * tf = primary.getTimeFrame().get();
        (void) primary.clearAtTime(TimeIndexAndFrame{t, tf}, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "clearAtTime"};
    }

    static MethodInvocationOutcome invokeMoveByEntityIds(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        std::string const dst_key =
                ((rng() % 8ULL) == 0ULL) ? key : TestStochastic::siblingDiscreteContainerKey(key);
        auto dst_ptr = session.dm->getData<DerivedT>(dst_key);
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
        (void) primary.moveByEntityIds(*dst_ptr, subset, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PartitionTransfer,
                .scope = makeTransferScope(key, dst_key),
                .type_name = kType,
                .method_name = "moveByEntityIds"};
    }

    static MethodInvocationOutcome invokeMergeOverwriteTo(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        DerivedT transient;
        transient.setTimeFrame(primary.getTimeFrame());
        transient.setImageSize(primary.getImageSize());

        std::size_t const num_entries = TestStochastic::randomIndex(rng, 4U);
        auto const & snap = session.current_snapshot.containers_by_key.at(key);
        for (std::size_t i = 0; i < num_entries; ++i) {
            TimeFrameIndex t = TestStochastic::randomFrame(rng);
            if (!snap.elements.empty() && (rng() & 1ULL) != 0ULL) {
                t = TimeFrameIndex{
                        snap.elements[TestStochastic::randomIndex(rng, snap.elements.size())].time_value};
            }
            transient.addAtTime(
                    t,
                    TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++),
                    NotifyObservers::No);
        }
        transient.setIdentityContext(key, session.dm->getEntityRegistry());
        transient.rebuildAllEntityIds();

        auto const merged = transient.mergeOverwriteTo(primary, TestStochastic::randomNotify(rng));
        if (!merged.has_value()) {
            throw std::logic_error("RaggedTimeSeries::mergeOverwriteTo unexpectedly failed preconditions");
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::CoalesceOrBranch,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "mergeOverwriteTo"};
    }

    static constexpr std::array<DataObjectMethodEntry<DerivedT>, 15> kEntries = {{
            {.type_name = kType, .method_name = "getAtTime_and_getEntityIdsAtTime", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeQueryAtTime},
            {.type_name = kType, .method_name = "getDataByEntityId_and_getTimeByEntityId", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeLookupByEntityId},
            {.type_name = kType, .method_name = "elementsView_view_and_getElementsInRange", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeRangeIteration},
            {.type_name = kType, .method_name = "createFilteredCopy_createTimeRangeCopy_and_materialize", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeDetachedCopiesAndMaterialize},
            {.type_name = kType, .method_name = "getMutableData", .declared_contract = IdentityContract::InPlaceValueMutation, .invoke = &invokeGetMutableData},
            {.type_name = kType, .method_name = "changeImageSize", .declared_contract = IdentityContract::InPlaceValueMutation, .invoke = &invokeChangeImageSize},
            {.type_name = kType, .method_name = "addAtTime_copy", .declared_contract = IdentityContract::PureMint, .invoke = &invokeAddAtTimeCopy},
            {.type_name = kType, .method_name = "addAtTime_move_or_emplaceAtTime", .declared_contract = IdentityContract::PureMint, .invoke = &invokeAddAtTimeMoveOrEmplace},
            {.type_name = kType, .method_name = "addAtTime_vector_batch", .declared_contract = IdentityContract::PureMint, .invoke = &invokeAddAtTimeBatchVector},
            {.type_name = kType, .method_name = "copyByEntityIds", .declared_contract = IdentityContract::PureMint, .invoke = &invokeCopyByEntityIds},
            {.type_name = kType, .method_name = "clearByEntityId", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeClearByEntityId},
            {.type_name = kType, .method_name = "clearByEntityIds", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeClearByEntityIds},
            {.type_name = kType, .method_name = "clearAtTime", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeClearAtTime},
            {.type_name = kType, .method_name = "moveByEntityIds", .declared_contract = IdentityContract::PartitionTransfer, .invoke = &invokeMoveByEntityIds},
            {.type_name = kType, .method_name = "mergeOverwriteTo", .declared_contract = IdentityContract::CoalesceOrBranch, .invoke = &invokeMergeOverwriteTo},
    }};
};

}// namespace Neuralyzer::Entity::OracleV2::MethodTables

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_RAGGED_METHOD_TABLE_HPP
