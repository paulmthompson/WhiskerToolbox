/**
 * @file DigitalEventMethodTable.cpp
 * @brief Declarative DataObjectMethodTable<DigitalEventSeries> bindings
 */
#include "oracle_v2/DataObjectMethodTable.hpp"

#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TypeTraits/DataTypeTraits.hpp"
#include "oracle_v2/method_tables/MethodTableHelpers.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

using MethodTables::currentContainerIds;
using MethodTables::makeCopyScope;
using MethodTables::makeReadOnlyScope;
using MethodTables::makeTargetScope;
using MethodTables::makeTransferScope;

struct EventMethodCatalog {
    static constexpr std::string_view kType =
            Neuralyzer::TypeTraits::containerToString<DigitalEventSeries>();

    static ClockTicks resolveFrameToTicks(DigitalEventSeries const & series, TimeFrameIndex t) {
        TimeFrame const * tf = series.getTimeFrame().get();
        return (tf != nullptr && tf->getTotalFrameCount() > 0)
                       ? tf->getTimeAtIndex(t)
                       : ClockTicks{t.getValue()};
    }

    static MethodInvocationOutcome invokeViewAndStoredGetters(
            MethodFuzzSession & /*session*/,
            std::string const & /*key*/,
            DigitalEventSeries & primary,
            std::mt19937_64 & /*rng*/) {
        std::size_t count = 0;
        for (auto const ev: primary.view()) {
            if (ev.id() == EntityId{0}) {
                throw std::logic_error("Registered DigitalEventSeries yielded sentinel EntityId{0}");
            }
            ++count;
        }
        if (count != primary.size()) {
            throw std::logic_error("DigitalEventSeries view() count != size()");
        }
        if (count > 0U) {
            TimeFrameIndex const t0 = primary.getStoredEvent(0U);
            EntityId const eid0 = primary.getStoredEntityId(0U);
            if (primary.findTimeByEntityId(eid0) != t0) {
                throw std::logic_error("DigitalEventSeries findTimeByEntityId mismatch on stored event");
            }
            if (primary.getTimeFrame() && !primary.getEventByEntityId(eid0).has_value()) {
                throw std::logic_error("DigitalEventSeries getEventByEntityId returned nullopt on live event");
            }
        }
        (void) primary.version();
        (void) primary.isView();
        (void) primary.isLazy();
        (void) primary.storesRelativeTimes();

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "view_and_getStoredEvent"};
    }

    static MethodInvocationOutcome invokeViewInRange(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            DigitalEventSeries & primary,
            std::mt19937_64 & rng) {
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        TimeFrame const & tf =
                ((rng() & 1ULL) != 0ULL && session.secondary_clock)
                        ? *session.secondary_clock
                        : *session.primary_clock;
        ClockTicksInterval const ticks_range{tf.getTimeAtIndex(t0), tf.getTimeAtIndex(t1)};
        std::size_t n1 = 0;
        for (auto const ev: primary.viewInRange(ticks_range)) {
            (void) ev;
            ++n1;
        }
        std::size_t n2 = 0;
        for (auto const tick: primary.viewTimesInRange(ticks_range)) {
            (void) tick;
            ++n2;
        }
        if (n1 != n2) {
            throw std::logic_error("DigitalEventSeries viewInRange vs viewTimesInRange mismatch");
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "viewInRange_and_viewTimesInRange"};
    }

    static MethodInvocationOutcome invokeCreateViewsAndMaterialize(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalEventSeries & primary,
            std::mt19937_64 & rng) {
        auto const src_ptr = session.dm->getData<DigitalEventSeries>(key);
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        auto range_view = DigitalEventSeries::createView(
                src_ptr, resolveFrameToTicks(*src_ptr, t0), resolveFrameToTicks(*src_ptr, t1));
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng);
        auto id_view = DigitalEventSeries::createView(src_ptr, subset);
        auto full_view = DigitalEventSeries::createFullView(src_ptr);
        if (full_view->size() != primary.size()) {
            throw std::logic_error("DigitalEventSeries::createFullView size mismatch");
        }
        auto detached = primary.materialize();
        detached->addEvent(resolveFrameToTicks(*detached, TimeFrameIndex{TestStochastic::kDefaultMaxFrameIndex}));
        (void) range_view->size();
        (void) id_view->size();

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "createView_createFullView_and_materialize"};
    }

    static MethodInvocationOutcome invokeAddEvent(
            MethodFuzzSession & /*session*/,
            std::string const & key,
            DigitalEventSeries & primary,
            std::mt19937_64 & rng) {
        primary.addEvent(resolveFrameToTicks(primary, TestStochastic::randomFrame(rng)));
        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "addEvent"};
    }

    static MethodInvocationOutcome invokeCopyByEntityIds(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalEventSeries & primary,
            std::mt19937_64 & rng) {
        std::string const dst_key = TestStochastic::siblingDiscreteContainerKey(key);
        auto dst_ptr = session.dm->getData<DigitalEventSeries>(dst_key);
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
        (void) primary.copyByEntityIdsWithReceipt(*dst_ptr, subset, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = makeCopyScope(dst_key, key),
                .type_name = kType,
                .method_name = "copyByEntityIdsWithReceipt"};
    }

    static MethodInvocationOutcome invokeRemoveEvent(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalEventSeries & primary,
            std::mt19937_64 & rng) {
        TimeFrameIndex t = TestStochastic::randomFrame(rng);
        auto const & snap = session.current_snapshot.containers_by_key.at(key);
        if (!snap.elements.empty() && (rng() & 1ULL) != 0ULL) {
            t = TimeFrameIndex{
                    snap.elements[TestStochastic::randomIndex(rng, snap.elements.size())].time_value};
        }
        (void) primary.removeEvent(resolveFrameToTicks(primary, t));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "removeEvent"};
    }

    static MethodInvocationOutcome invokeDeleteByEntityIds(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalEventSeries & primary,
            std::mt19937_64 & rng) {
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
        (void) primary.deleteByEntityIdsWithReceipt(subset, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "deleteByEntityIdsWithReceipt"};
    }

    static MethodInvocationOutcome invokeClear(
            MethodFuzzSession & /*session*/,
            std::string const & key,
            DigitalEventSeries & primary,
            std::mt19937_64 & /*rng*/) {
        primary.clear();
        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "clear"};
    }

    static MethodInvocationOutcome invokeMoveByEntityIds(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalEventSeries & primary,
            std::mt19937_64 & rng) {
        std::string const dst_key =
                ((rng() % 8ULL) == 0ULL) ? key : TestStochastic::siblingDiscreteContainerKey(key);
        auto dst_ptr = session.dm->getData<DigitalEventSeries>(dst_key);
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
        (void) primary.moveByEntityIdsWithReceipt(*dst_ptr, subset, TestStochastic::randomNotify(rng));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PartitionTransfer,
                .scope = makeTransferScope(key, dst_key),
                .type_name = kType,
                .method_name = "moveByEntityIdsWithReceipt"};
    }

    static constexpr std::array<DataObjectMethodEntry<DigitalEventSeries>, 9> kEntries = {{
            {.type_name = kType, .method_name = "view_and_getStoredEvent", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeViewAndStoredGetters},
            {.type_name = kType, .method_name = "viewInRange_and_viewTimesInRange", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeViewInRange},
            {.type_name = kType, .method_name = "createView_createFullView_and_materialize", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeCreateViewsAndMaterialize},
            {.type_name = kType, .method_name = "addEvent", .declared_contract = IdentityContract::PureMint, .invoke = &invokeAddEvent},
            {.type_name = kType, .method_name = "copyByEntityIdsWithReceipt", .declared_contract = IdentityContract::PureMint, .invoke = &invokeCopyByEntityIds},
            {.type_name = kType, .method_name = "removeEvent", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeRemoveEvent},
            {.type_name = kType, .method_name = "deleteByEntityIdsWithReceipt", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeDeleteByEntityIds},
            {.type_name = kType, .method_name = "clear", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeClear},
            {.type_name = kType, .method_name = "moveByEntityIdsWithReceipt", .declared_contract = IdentityContract::PartitionTransfer, .invoke = &invokeMoveByEntityIds},
    }};
};

}// namespace

std::span<DataObjectMethodEntry<DigitalEventSeries> const>
DataObjectMethodTable<DigitalEventSeries>::entries() noexcept {
    return EventMethodCatalog::kEntries;
}

}// namespace Neuralyzer::Entity::OracleV2
