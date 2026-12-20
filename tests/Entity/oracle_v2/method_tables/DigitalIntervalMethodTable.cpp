/**
 * @file DigitalIntervalMethodTable.cpp
 * @brief Declarative DataObjectMethodTable<DigitalIntervalSeries> bindings (Disjoint & Overlapping)
 */
#include "oracle_v2/DataObjectMethodTable.hpp"

#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"
#include "oracle_v2/method_tables/MethodTableHelpers.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

using MethodTables::currentContainerIds;
using MethodTables::makeCopyScope;
using MethodTables::makeReadOnlyScope;
using MethodTables::makeTargetScope;

struct IntervalMethodCatalog {
    static constexpr std::string_view kType =
            Neuralyzer::TypeTraits::containerToString<DigitalIntervalSeries>();

    static MethodInvocationOutcome invokeViewAndStoredGetters(
            MethodFuzzSession & /*session*/,
            std::string const & /*key*/,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & /*rng*/) {
        std::size_t count = 0;
        for (auto const iv: primary.view()) {
            if (iv.id() == EntityId{0}) {
                throw std::logic_error("Registered DigitalIntervalSeries yielded sentinel EntityId{0}");
            }
            ++count;
        }
        if (count != primary.size()) {
            throw std::logic_error("DigitalIntervalSeries view() count != size()");
        }
        if (count > 0U) {
            TimeFrameInterval const iv0 = primary.getStoredInterval(0U);
            EntityId const eid0 = primary.getStoredEntityId(0U);
            if (primary.findStoredIntervalByEntityId(eid0) != iv0) {
                throw std::logic_error("DigitalIntervalSeries findStoredIntervalByEntityId mismatch on stored interval");
            }
            if (primary.findStartTimeByEntityId(eid0) != iv0.start) {
                throw std::logic_error("DigitalIntervalSeries findStartTimeByEntityId mismatch on stored interval");
            }
        }
        (void) primary.layout();
        (void) primary.version();
        (void) primary.getStorageCache();

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "view_and_getStoredInterval"};
    }

    static MethodInvocationOutcome invokeRangeQueries(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        TimeFrame const & tf =
                ((rng() & 1ULL) != 0ULL && session.secondary_clock)
                        ? *session.secondary_clock
                        : *session.primary_clock;
        std::size_t c1 = 0;
        for (auto const iv: primary.viewInRange(t0, t1, tf)) {
            (void) iv;
            ++c1;
        }
        std::size_t c2 = 0;
        for (auto const iv: primary.viewIntervalsInRange(t0, t1, tf)) {
            (void) iv;
            ++c2;
        }
        if (c1 != c2) {
            throw std::logic_error("DigitalIntervalSeries viewInRange vs viewIntervalsInRange mismatch");
        }
        for (auto const iv: primary.getIntervalsInRange<DigitalIntervalSeries::RangeMode::CONTAINED>(t0, t1, tf)) {
            (void) iv;
        }
        auto const clipped =
                primary.getIntervalsInRange<DigitalIntervalSeries::RangeMode::CLIP>(t0, t1, tf);
        (void) clipped.size();
        (void) primary.hasIntervalAtTime(t0, tf);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "viewInRange_getIntervalsInRange_and_hasIntervalAtTime"};
    }

    static MethodInvocationOutcome invokeLookupByEntityId(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        auto const live_ids = currentContainerIds(session, key);
        std::vector<EntityId> batch_query;
        batch_query.reserve(2U);
        if (!live_ids.empty()) {
            EntityId const live_id =
                    live_ids[TestStochastic::randomIndex(rng, live_ids.size())];
            if (!primary.getIntervalByEntityId(live_id).has_value()) {
                throw std::logic_error("DigitalIntervalSeries::getIntervalByEntityId missed live ID");
            }
            batch_query.push_back(live_id);
        }
        EntityId const missing_id{session.current_snapshot.max_allocated_entity_id.id + 3ULL};
        if (primary.getIntervalByEntityId(missing_id).has_value()) {
            throw std::logic_error("DigitalIntervalSeries::getIntervalByEntityId found missing ID");
        }
        batch_query.push_back(missing_id);
        auto const batch_found = primary.getIntervalsByEntityIds(batch_query);
        if (!live_ids.empty() && batch_found.size() != 1U) {
            throw std::logic_error("DigitalIntervalSeries::getIntervalsByEntityIds count mismatch");
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "getIntervalByEntityId_and_getIntervalsByEntityIds"};
    }

    static MethodInvocationOutcome invokeCreateViewsAndMaterialize(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        auto const src_ptr = session.dm->getData<DigitalIntervalSeries>(key);
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        auto range_view = DigitalIntervalSeries::createView(src_ptr, t0, t1);
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng);
        auto id_view = DigitalIntervalSeries::createView(src_ptr, subset);
        auto full_view = DigitalIntervalSeries::createFullView(src_ptr);
        if (full_view->size() != primary.size()) {
            throw std::logic_error("DigitalIntervalSeries::createFullView size mismatch");
        }
        if (range_view->size() > 0U) {
            (void) range_view->removeInterval(range_view->getStoredInterval(0U));
        }
        auto detached = primary.materialize();
        detached->addEvent(TimeFrameInterval{TimeFrameIndex{50}, TimeFrameIndex{55}});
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
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        TimeFrameInterval const iv = TestStochastic::randomShortInterval(rng);
        if ((rng() & 1ULL) != 0ULL) {
            primary.addEvent(iv);
        } else {
            primary.addEvent(iv.start, iv.end);
        }

        IdentityContract const effective =
                (primary.layout() == IntervalLayout::Overlapping)
                        ? IdentityContract::PureMint
                        : IdentityContract::CoalesceOrBranch;
        return MethodInvocationOutcome{
                .effective_contract = effective,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "addEvent"};
    }

    static MethodInvocationOutcome invokeCopyByEntityIds(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        std::string const dst_key = TestStochastic::siblingIntervalContainerKey(key, rng);
        auto dst_ptr = session.dm->getData<DigitalIntervalSeries>(dst_key);
        auto const live_ids = currentContainerIds(session, key);
        auto const subset = TestStochastic::pickRandomEntityIdSubset(
                live_ids, session.current_snapshot.max_allocated_entity_id, rng, 3U);
        (void) primary.copyByEntityIds(*dst_ptr, subset, TestStochastic::randomNotify(rng));

        if (dst_ptr->layout() == IntervalLayout::Overlapping) {
            return MethodInvocationOutcome{
                    .effective_contract = IdentityContract::PureMint,
                    .scope = makeCopyScope(dst_key, key),
                    .type_name = kType,
                    .method_name = "copyByEntityIds"};
        }
        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::CoalesceOrBranch,
                .scope = makeTargetScope(dst_key),
                .type_name = kType,
                .method_name = "copyByEntityIds"};
    }

    static MethodInvocationOutcome invokeRemoveInterval(
            MethodFuzzSession & /*session*/,
            std::string const & key,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        TimeFrameInterval target_iv = TestStochastic::randomShortInterval(rng);
        if (primary.size() > 0U && (rng() % 5ULL) != 0ULL) {
            target_iv = primary.getStoredInterval(
                    TestStochastic::randomIndex(rng, primary.size()));
        }
        (void) primary.removeInterval(target_iv);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "removeInterval"};
    }

    static MethodInvocationOutcome invokeRemoveIntervalsBatch(
            MethodFuzzSession & /*session*/,
            std::string const & key,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        std::vector<TimeFrameInterval> batch;
        std::size_t const k = TestStochastic::randomIndex(rng, 3U);
        batch.reserve(k);
        for (std::size_t i = 0; i < k; ++i) {
            if (primary.size() > 0U && (rng() & 1ULL) != 0ULL) {
                batch.push_back(primary.getStoredInterval(
                        TestStochastic::randomIndex(rng, primary.size())));
            } else {
                batch.push_back(TestStochastic::randomShortInterval(rng));
            }
        }
        (void) primary.removeIntervals(batch);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::MonotonicTombstone,
                .scope = makeTargetScope(key),
                .type_name = kType,
                .method_name = "removeIntervals"};
    }

    static MethodInvocationOutcome invokeSetEventAtTimeTrue(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        std::string target_key = key;
        DigitalIntervalSeries * target = &primary;
        if (target->layout() != IntervalLayout::Disjoint) {
            target_key = "iv_dis_a";
            target = session.dm->getData<DigitalIntervalSeries>(target_key).get();
        }
        target->setEventAtTime(TestStochastic::randomFrame(rng), true);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::CoalesceOrBranch,
                .scope = makeTargetScope(target_key),
                .type_name = kType,
                .method_name = "setEventAtTime_true"};
    }

    static MethodInvocationOutcome invokeSetEventAtTimeFalse(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        std::string target_key = key;
        DigitalIntervalSeries * target = &primary;
        if (target->layout() != IntervalLayout::Disjoint) {
            target_key = "iv_dis_b";
            target = session.dm->getData<DigitalIntervalSeries>(target_key).get();
        }

        TimeFrameIndex t = TestStochastic::randomFrame(rng);
        if (target->size() > 0U && (rng() & 1ULL) != 0ULL) {
            TimeFrameInterval const iv = target->getStoredInterval(
                    TestStochastic::randomIndex(rng, target->size()));
            t = TimeFrameIndex{
                    TestStochastic::randomInt64(rng, iv.start.getValue(), iv.end.getValue())};
        }
        target->setEventAtTime(t, false);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::CoalesceOrBranch,
                .scope = makeTargetScope(target_key),
                .type_name = kType,
                .method_name = "setEventAtTime_false"};
    }

    static MethodInvocationOutcome invokeSetEventsAtTimesBatch(
            MethodFuzzSession & session,
            std::string const & key,
            DigitalIntervalSeries & primary,
            std::mt19937_64 & rng) {
        std::string target_key = key;
        DigitalIntervalSeries * target = &primary;
        if (target->layout() != IntervalLayout::Disjoint) {
            target_key = "iv_dis_a";
            target = session.dm->getData<DigitalIntervalSeries>(target_key).get();
        }

        std::size_t const n = 1U + TestStochastic::randomIndex(rng, 4U);
        std::vector<std::int64_t> times;
        std::vector<bool> flags;
        times.reserve(n);
        flags.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            times.push_back(
                    TestStochastic::randomInt64(rng, 0, TestStochastic::kDefaultMaxFrameIndex));
            flags.push_back((rng() & 1ULL) != 0ULL);
        }
        target->setEventsAtTimes(std::move(times), std::move(flags));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::CoalesceOrBranch,
                .scope = makeTargetScope(target_key),
                .type_name = kType,
                .method_name = "setEventsAtTimes"};
    }

    static constexpr std::array<DataObjectMethodEntry<DigitalIntervalSeries>, 11> kEntries = {{
            {.type_name = kType, .method_name = "view_and_getStoredInterval", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeViewAndStoredGetters},
            {.type_name = kType, .method_name = "viewInRange_getIntervalsInRange_and_hasIntervalAtTime", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeRangeQueries},
            {.type_name = kType, .method_name = "getIntervalByEntityId_and_getIntervalsByEntityIds", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeLookupByEntityId},
            {.type_name = kType, .method_name = "createView_createFullView_and_materialize", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeCreateViewsAndMaterialize},
            {.type_name = kType, .method_name = "addEvent", .declared_contract = IdentityContract::CoalesceOrBranch, .invoke = &invokeAddEvent},
            {.type_name = kType, .method_name = "copyByEntityIds", .declared_contract = IdentityContract::CoalesceOrBranch, .invoke = &invokeCopyByEntityIds},
            {.type_name = kType, .method_name = "removeInterval", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeRemoveInterval},
            {.type_name = kType, .method_name = "removeIntervals", .declared_contract = IdentityContract::MonotonicTombstone, .invoke = &invokeRemoveIntervalsBatch},
            {.type_name = kType, .method_name = "setEventAtTime_true", .declared_contract = IdentityContract::CoalesceOrBranch, .invoke = &invokeSetEventAtTimeTrue},
            {.type_name = kType, .method_name = "setEventAtTime_false", .declared_contract = IdentityContract::CoalesceOrBranch, .invoke = &invokeSetEventAtTimeFalse},
            {.type_name = kType, .method_name = "setEventsAtTimes", .declared_contract = IdentityContract::CoalesceOrBranch, .invoke = &invokeSetEventsAtTimesBatch},
    }};
};

}// namespace

std::span<DataObjectMethodEntry<DigitalIntervalSeries> const>
DataObjectMethodTable<DigitalIntervalSeries>::entries() noexcept {
    return IntervalMethodCatalog::kEntries;
}

}// namespace Neuralyzer::Entity::OracleV2
