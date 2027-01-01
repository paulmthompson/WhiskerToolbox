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
#include "oracle_v2/ContainerDigest.hpp"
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
        ClockTicks const ticks = frameIndexToClockTicks(t, primary.getTimeFrame().get());
        std::size_t data_cnt = 0;
        for (auto const & elem: primary.getAtTime(ticks)) {
            (void) elem;
            ++data_cnt;
        }
        std::size_t id_cnt = 0;
        for (EntityId const eid: primary.getEntityIdsAtTime(ticks)) {
            if (eid == EntityId{0}) {
                throw std::logic_error("Registered RaggedTimeSeries yielded sentinel EntityId{0}");
            }
            ++id_cnt;
        }
        if (data_cnt != id_cnt) {
            throw std::logic_error("RaggedTimeSeries getAtTime vs getEntityIdsAtTime count mismatch");
        }
        if (session.secondary_clock) {
            for (auto const & elem: primary.getAtTime(session.secondary_clock->getTimeAtIndex(t))) {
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
                .scope = ContractTargetScope::readOnly(),
                .type_name = kType,
                .method_name = "getAtTime_and_getEntityIdsAtTime"};
    }

    static MethodInvocationOutcome invokeLookupByEntityId(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto const live_ids = currentContainerIds(session, key);
        if (!live_ids.empty()) {
            EntityId const live_id =
                    live_ids[TestStochastic::randomIndex(rng, live_ids.size())];
            auto const by_find_time = primary.findTimeByEntityId(live_id);
            auto const by_clock_ticks = primary.getClockTicksByEntityId(live_id);
            if (!primary.getDataByEntityId(live_id).has_value() ||
                !by_find_time.has_value()) {
                throw std::logic_error("RaggedTimeSeries failed reverse lookup for live EntityId");
            }
            auto const tf = primary.getTimeFrame();
            bool const in_bounds =
                    !tf ||
                    (by_find_time->getValue() >= 0 &&
                     by_find_time->getValue() < static_cast<std::int64_t>(tf->getTotalFrameCount()));
            if (in_bounds != by_clock_ticks.has_value()) {
                throw std::logic_error(
                        "RaggedTimeSeries::getClockTicksByEntityId presence disagreed with TimeFrame bounds");
            }
            if (in_bounds) {
                ClockTicks const expected_ticks =
                        tf ? tf->getTimeAtIndex(*by_find_time)
                           : ClockTicks{by_find_time->getValue()};
                if (*by_clock_ticks != expected_ticks) {
                    throw std::logic_error(
                            "RaggedTimeSeries::getClockTicksByEntityId value mismatch");
                }
            }
        }
        EntityId const missing_id{session.current_snapshot.max_allocated_entity_id.id + 5ULL};
        if (primary.getDataByEntityId(missing_id).has_value() ||
            primary.findTimeByEntityId(missing_id).has_value() ||
            primary.findTimeByEntityId(EntityId{0}).has_value() ||
            primary.getClockTicksByEntityId(missing_id).has_value()) {
            throw std::logic_error("RaggedTimeSeries returned value for unallocated or sentinel EntityId");
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = ContractTargetScope::readOnly(),
                .type_name = kType,
                .method_name = "getDataByEntityId_and_findTimeByEntityId"};
    }

    static MethodInvocationOutcome invokeRangeIteration(
            MethodFuzzSession & session,
            std::string const & key,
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
        if (auto const src_ptr = session.dm->getData<DerivedT>(key)) {
            TimeFrame const & query_tf =
                    ((rng() & 1ULL) != 0ULL && session.secondary_clock)
                            ? *session.secondary_clock
                            : *session.primary_clock;
            auto const range_view = DerivedT::createView(
                    src_ptr,
                    ClockTicksInterval{query_tf.getTimeAtIndex(t0), query_tf.getTimeAtIndex(t1)});
            if (range_view) {
                for (auto const elem: range_view->elements()) {
                    (void) elem;
                }
            }
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = ContractTargetScope::readOnly(),
                .type_name = kType,
                .method_name = "elementsView_view_and_createView_ClockTicksInterval"};
    }

    static MethodInvocationOutcome invokeDetachedCopiesAndMaterialize(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        switch (rng() % 6ULL) {
            case 0ULL: {
                if (auto const src_ptr = session.dm->getData<DerivedT>(key)) {
                    auto const live_ids = currentContainerIds(session, key);
                    auto const subset = TestStochastic::pickRandomEntityIdSubset(
                            live_ids, session.current_snapshot.max_allocated_entity_id, rng);
                    auto filtered = DerivedT::createView(src_ptr, subset)->materialize();
                    (void) filtered->getTotalEntryCount();
                }
                break;
            }
            case 1ULL: {
                if (auto const src_ptr = session.dm->getData<DerivedT>(key)) {
                    TimeFrame const * const tf = src_ptr->getTimeFrame().get();
                    ClockTicks const c0 = frameIndexToClockTicks(t0, tf);
                    ClockTicks const c1 = frameIndexToClockTicks(t1, tf);
                    auto range_copy = DerivedT::createView(src_ptr, c0, c1)->materialize();
                    (void) range_copy->getTotalEntryCount();
                }
                break;
            }
            case 2ULL: {
                if (auto const src_ptr = session.dm->getData<DerivedT>(key)) {
                    auto cow_view = DerivedT::createView(src_ptr, t0, t1);
                    (void) cow_view->getTotalEntryCount();
                    (void) cow_view->getTimeCount();
                }
                break;
            }
            case 3ULL: {
                if (auto const src_ptr = session.dm->getData<DerivedT>(key)) {
                    auto full_view = DerivedT::createFullView(src_ptr);
                    (void) full_view->getTotalEntryCount();
                }
                break;
            }
            case 4ULL: {
                if (auto const src_ptr = session.dm->getData<DerivedT>(key)) {
                    auto const alt_tf = session.secondary_clock ? session.secondary_clock
                                                                : session.primary_clock;
                    auto tf_view = DerivedT::withTimeFrame(src_ptr, alt_tf);
                    (void) tf_view->getTotalEntryCount();
                }
                break;
            }
            default: {
                auto materialized = primary.materialize();
                materialized->addAtTime(
                        frameIndexToClockTicks(t0, materialized->getTimeFrame().get()),
                        TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++),
                        NotifyObservers::No);
                break;
            }
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = ContractTargetScope::readOnly(),
                .type_name = kType,
                .method_name = "createView_and_materialize"};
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
            auto handle = primary.getMutableData(target_id, TestStochastic::randomNotify(rng));
            if (!handle.has_value()) {
                throw std::logic_error("getMutableData returned nullopt for live EntityId");
            }
            TestStochastic::mutateRaggedPayloadInPlace(**handle, session.next_payload_serial++);
        } else {
            (void) primary.getMutableData(EntityId{999999ULL}, NotifyObservers::No);
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::InPlaceValueMutation,
                .scope = ContractTargetScope::forTarget(key, {}, /*require_ver_inc=*/!live_ids.empty()),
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
        ImageSize const next_size =
                (primary.getImageSize().width == 8)
                        ? ImageSize{.width = 12, .height = 12}
                        : ImageSize{.width = 8, .height = 8};
        primary.changeImageSize(next_size);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::InPlaceValueMutation,
                .scope = ContractTargetScope::forTarget(key, {}, /*require_ver_inc=*/true),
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
                    session.secondary_clock->getTimeAtIndex(t),
                    payload,
                    TestStochastic::randomNotify(rng));
        } else {
            (void) primary.addAtTime(
                    frameIndexToClockTicks(t, primary.getTimeFrame().get()),
                    payload,
                    TestStochastic::randomNotify(rng));
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = ContractTargetScope::forTarget(key),
                .type_name = kType,
                .method_name = "addAtTime_copy"};
    }

    static MethodInvocationOutcome invokeAddAtTimeMove(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        TimeFrameIndex const t = TestStochastic::randomFrame(rng);
        auto payload =
                TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++);
        ClockTicks const ticks =
                ((rng() & 3ULL) == 0ULL && session.secondary_clock)
                        ? session.secondary_clock->getTimeAtIndex(t)
                        : frameIndexToClockTicks(t, primary.getTimeFrame().get());
        (void) primary.addAtTime(ticks, std::move(payload), TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = ContractTargetScope::forTarget(key),
                .type_name = kType,
                .method_name = "addAtTime_move"};
    }

    static MethodInvocationOutcome invokeAddAtTimeBatchVector(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        TimeFrameIndex const t = TestStochastic::randomFrame(rng);
        ClockTicks const ticks = frameIndexToClockTicks(t, primary.getTimeFrame().get());
        std::size_t const batch_n = 1U + TestStochastic::randomIndex(rng, 3U);
        std::vector<TData> batch;
        batch.reserve(batch_n);
        for (std::size_t i = 0; i < batch_n; ++i) {
            batch.push_back(
                    TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++));
        }
        if ((rng() & 1ULL) != 0ULL) {
            primary.addAtTime(ticks, batch, TestStochastic::randomNotify(rng));
        } else {
            primary.addAtTime(ticks, std::move(batch), TestStochastic::randomNotify(rng));
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = ContractTargetScope::forTarget(key),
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
        (void) primary.copyByEntityIdsWithReceipt(*dst_ptr, subset, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = ContractTargetScope::forCopy(dst_key, key),
                .type_name = kType,
                .method_name = "copyByEntityIdsWithReceipt"};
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
                .scope = ContractTargetScope::forTarget(key),
                .type_name = kType,
                .method_name = "clearByEntityId"};
    }

    static MethodInvocationOutcome invokeClearByEntityIds(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        if ((rng() % 16ULL) == 0ULL) {
            primary.clearAll(TestStochastic::randomNotify(rng));
        } else {
            auto const live_ids = currentContainerIds(session, key);
            auto const subset = TestStochastic::pickRandomEntityIdSubset(
                    live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
            (void) primary.clearByEntityIdsWithReceipt(subset, TestStochastic::randomNotify(rng));
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = ContractTargetScope::forTarget(key),
                .type_name = kType,
                .method_name = "clearByEntityIdsWithReceipt"};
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
        ClockTicks const ticks = frameIndexToClockTicks(t, primary.getTimeFrame().get());
        (void) primary.clearAtTime(ticks, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = ContractTargetScope::forTarget(key),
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
        (void) primary.moveByEntityIdsWithReceipt(*dst_ptr, subset, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PartitionTransfer,
                .scope = ContractTargetScope::forTransfer(key, dst_key),
                .type_name = kType,
                .method_name = "moveByEntityIdsWithReceipt"};
    }

    static MethodInvocationOutcome invokeMergeOverwriteTo(
            MethodFuzzSession & session,
            std::string const & key,
            DerivedT & primary,
            std::mt19937_64 & rng) {
        auto builder = DerivedT::builder();

        std::size_t const num_entries = TestStochastic::randomIndex(rng, 4U);
        auto const & snap = session.current_snapshot.containers_by_key.at(key);
        for (std::size_t i = 0; i < num_entries; ++i) {
            TimeFrameIndex t = TestStochastic::randomFrame(rng);
            if (!snap.elements.empty() && (rng() & 1ULL) != 0ULL) {
                t = TimeFrameIndex{
                        snap.elements[TestStochastic::randomIndex(rng, snap.elements.size())].time_value};
            }
            builder.append(
                    t,
                    TestStochastic::synthesizeRaggedPayload<TData>(session.next_payload_serial++));
        }
        auto transient = std::move(builder).build(primary.getTimeFrame());
        transient->setImageSize(primary.getImageSize());
        transient->setIdentityContext(key, session.dm->getEntityRegistry());
        transient->rebuildAllEntityIds();

        auto const merged = transient->mergeOverwriteTo(primary, TestStochastic::randomNotify(rng));
        if (!merged.has_value()) {
            throw std::logic_error("RaggedTimeSeries::mergeOverwriteTo unexpectedly failed preconditions");
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::CoalesceOrBranch,
                .scope = ContractTargetScope::forTarget(key),
                .type_name = kType,
                .method_name = "mergeOverwriteTo"};
    }

    static constexpr std::array<DataObjectMethodEntry<DerivedT>, 15> kEntries = {{
            {.type_name = kType, .method_name = "getAtTime_and_getEntityIdsAtTime", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeQueryAtTime},
            {.type_name = kType, .method_name = "getDataByEntityId_and_findTimeByEntityId", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeLookupByEntityId},
            {.type_name = kType, .method_name = "elementsView_view_and_createView_ClockTicksInterval", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeRangeIteration},
            {.type_name = kType, .method_name = "createView_and_materialize", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeDetachedCopiesAndMaterialize},
            {.type_name = kType, .method_name = "getMutableData", .declared_contract = IdentityContract::InPlaceValueMutation, .invoke = &invokeGetMutableData},
            {.type_name = kType, .method_name = "changeImageSize", .declared_contract = IdentityContract::InPlaceValueMutation, .invoke = &invokeChangeImageSize},
            {.type_name = kType, .method_name = "addAtTime_copy", .declared_contract = IdentityContract::PureMint, .invoke = &invokeAddAtTimeCopy},
            {.type_name = kType, .method_name = "addAtTime_move", .declared_contract = IdentityContract::PureMint, .invoke = &invokeAddAtTimeMove},
            {.type_name = kType, .method_name = "addAtTime_vector_batch", .declared_contract = IdentityContract::PureMint, .invoke = &invokeAddAtTimeBatchVector},
            {.type_name = kType, .method_name = "copyByEntityIdsWithReceipt", .declared_contract = IdentityContract::PureMint, .invoke = &invokeCopyByEntityIds},
            {.type_name = kType, .method_name = "clearByEntityId", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeClearByEntityId},
            {.type_name = kType, .method_name = "clearByEntityIdsWithReceipt", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeClearByEntityIds},
            {.type_name = kType, .method_name = "clearAtTime", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeClearAtTime},
            {.type_name = kType, .method_name = "moveByEntityIdsWithReceipt", .declared_contract = IdentityContract::PartitionTransfer, .invoke = &invokeMoveByEntityIds},
            {.type_name = kType, .method_name = "mergeOverwriteTo", .declared_contract = IdentityContract::CoalesceOrBranch, .invoke = &invokeMergeOverwriteTo},
    }};
};

}// namespace Neuralyzer::Entity::OracleV2::MethodTables

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_RAGGED_METHOD_TABLE_HPP
