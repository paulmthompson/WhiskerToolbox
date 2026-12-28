/**
 * @file AnalogMethodTable.cpp
 * @brief Declarative DataObjectMethodTable<AnalogTimeSeries> bindings (dense & sparse layouts)
 */
#include "oracle_v2/DataObjectMethodTable.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"
#include "oracle_v2/method_tables/MethodTableHelpers.hpp"
#include "stochastic/FuzzRng.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

using MethodTables::makeReadOnlyScope;

struct AnalogMethodCatalog {
    static constexpr std::string_view kType =
            Neuralyzer::TypeTraits::containerToString<AnalogTimeSeries>();

    static ClockTicks resolveFrameToTicks(AnalogTimeSeries const & series, TimeFrameIndex t) {
        TimeFrame const * tf = series.getTimeFrame().get();
        return (tf != nullptr && tf->getTotalFrameCount() > 0)
                       ? tf->getTimeAtIndex(t)
                       : ClockTicks{t.getValue()};
    }

    static MethodInvocationOutcome invokeSpanAndMetadataQueries(
            MethodFuzzSession & /*session*/,
            std::string const & /*key*/,
            AnalogTimeSeries & primary,
            std::mt19937_64 & /*rng*/) {
        auto const span = primary.getAnalogTimeSeries();
        if (span.size() != primary.getNumSamples()) {
            throw std::logic_error("AnalogTimeSeries contiguous span size != getNumSamples");
        }
        (void) primary.version();
        (void) primary.getTimeStorage();
        (void) primary.getTimeFrame();

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "getNumSamples_and_getAnalogTimeSeries"};
    }

    static MethodInvocationOutcome invokeRangeAndPointQueries(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            AnalogTimeSeries & primary,
            std::mt19937_64 & rng) {
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        ClockTicks const c0 = resolveFrameToTicks(primary, t0);
        ClockTicks const c1 = resolveFrameToTicks(primary, t1);
        (void) primary.getDataInRange(c0, c1);
        if (session.secondary_clock && session.secondary_clock->getTotalFrameCount() > 0) {
            (void) primary.getDataInRange(ClockTicksInterval{
                    session.secondary_clock->getTimeAtIndex(t0),
                    session.secondary_clock->getTimeAtIndex(t1)});
        }
        (void) primary.getAtTime(c0);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "getDataInRange_and_getAtTime"};
    }

    static MethodInvocationOutcome invokeViewsAndElementRanges(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            AnalogTimeSeries & primary,
            std::mt19937_64 & rng) {
        std::size_t n = 0;
        for (auto const tv: primary.view()) {
            (void) tv.time();
            (void) tv.value();
            ++n;
        }
        if (n != primary.getNumSamples()) {
            throw std::logic_error("AnalogTimeSeries view() count mismatch");
        }
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        ClockTicksInterval const primary_ticks =
                (session.primary_clock && session.primary_clock->getTotalFrameCount() > 0)
                        ? ClockTicksInterval{
                                  session.primary_clock->getTimeAtIndex(t0),
                                  session.primary_clock->getTimeAtIndex(t1)}
                        : ClockTicksInterval{ClockTicks{t0.getValue()}, ClockTicks{t1.getValue()}};
        for (auto const tv: primary.viewInRange(primary_ticks)) {
            (void) tv.time();
            (void) tv.value();
        }
        auto const span_pair = primary.getTimeValueSpanInRange(
                resolveFrameToTicks(primary, t0), resolveFrameToTicks(primary, t1));
        (void) span_pair.values.size();

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "view_and_viewInRange"};
    }

    static MethodInvocationOutcome invokeCreateViewAndMaterialize(
            MethodFuzzSession & session,
            std::string const & key,
            AnalogTimeSeries & primary,
            std::mt19937_64 & rng) {
        auto const src_ptr = session.dm->getData<AnalogTimeSeries>(key);
        auto const [t0, t1] = TestStochastic::randomOrderedFrameRange(rng);
        ClockTicks const c0 = resolveFrameToTicks(*src_ptr, t0);
        ClockTicks const c1 = resolveFrameToTicks(*src_ptr, t1);
        auto sub_view = AnalogTimeSeries::createView(src_ptr, c0, c1);
        auto nested_view = AnalogTimeSeries::createView(sub_view, c0, c1);
        if (nested_view->getNumSamples() != sub_view->getNumSamples()) {
            throw std::logic_error("AnalogTimeSeries nested view-of-view sample count mismatch");
        }
        auto materialized = primary.materialize();
        if (materialized->getNumSamples() != primary.getNumSamples()) {
            throw std::logic_error("AnalogTimeSeries::materialize sample count mismatch");
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = makeReadOnlyScope(),
                .type_name = kType,
                .method_name = "createView_and_materialize"};
    }

    static constexpr std::array<DataObjectMethodEntry<AnalogTimeSeries>, 4> kEntries = {{
            {.type_name = kType, .method_name = "getNumSamples_and_getAnalogTimeSeries", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeSpanAndMetadataQueries},
            {.type_name = kType, .method_name = "getDataInRange_and_getAtTime", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeRangeAndPointQueries},
            {.type_name = kType, .method_name = "view_and_viewInRange", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeViewsAndElementRanges},
            {.type_name = kType, .method_name = "createView_and_materialize", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeCreateViewAndMaterialize},
    }};
};

}// namespace

std::span<DataObjectMethodEntry<AnalogTimeSeries> const>
DataObjectMethodTable<AnalogTimeSeries>::entries() noexcept {
    return AnalogMethodCatalog::kEntries;
}

}// namespace Neuralyzer::Entity::OracleV2
