/**
 * @file DataObjectMethodTable.hpp
 * @brief Declarative DataObjectMethodTable<T> binding DataObject C++ methods to IdentityContract buckets
 *
 * Implements the declarative catalog contract for Phase S2 Step S2.1 of the ShadowOracle v2 roadmap:
 * - DataObjectMethodTable<ContainerT>: compact declarative tables binding every public C++
 *   query and mutator on PointData, LineData, MaskData, DigitalEventSeries,
 *   DigitalIntervalSeries, AnalogTimeSeries, and TensorData to its IdentityContract bucket
 *   (Buckets 0-5).
 * - Per-type definitions live in `oracle_v2/method_tables/<Type>MethodTable.cpp`; execution runners
 *   live in `oracle_v2/MethodTableFuzzer.hpp`.
 *
 * Forward-Compatibility Boundary (C++26 P2996 + P3394):
 * Once compiler baselines support member-function reflection (`std::meta::members_of(^^T)`)
 * and reflection annotations (`[[= entity::contract(...)]]`), `method_tables/` and
 * `DataObjectMethodTable<T>` are replaced directly by compile-time splice invocation
 * (`obj.[:fn:](args...)`) with zero changes to IdentitySnapshot or IdentityContractVerifier.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_DATA_OBJECT_METHOD_TABLE_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_DATA_OBJECT_METHOD_TABLE_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "oracle_v2/IdentityContractVerifier.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"

#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class AnalogTimeSeries;
class DataManager;
class DigitalEventSeries;
class DigitalIntervalSeries;
class LineData;
class MaskData;
class PointData;
class TensorData;
class TimeFrame;

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Live multi-container DataManager session passed to DataObjectMethodTable<T> entries.
 *
 * Hosts pairs of discrete DataObjects (for cross-container move/copy operations), both Disjoint
 * and Overlapping DigitalIntervalSeries layouts, dense and sparse AnalogTimeSeries, four
 * TensorData row/storage configurations (Ordinal, Interval, TimeFrameIndex, LazyColumn),
 * two TimeFrame clocks, and EntityGroupManager groups.
 */
struct MethodFuzzSession {
    std::unique_ptr<DataManager> dm;
    std::shared_ptr<TimeFrame> primary_clock;
    std::shared_ptr<TimeFrame> secondary_clock;
    GroupId group_alpha{0};
    GroupId group_beta{0};
    TombstoneLedger ledger;
    IdentitySnapshot current_snapshot;
    std::uint64_t next_payload_serial{1};

    MethodFuzzSession();
    ~MethodFuzzSession();
    MethodFuzzSession(MethodFuzzSession &&) noexcept;
    MethodFuzzSession & operator=(MethodFuzzSession &&) noexcept;
    MethodFuzzSession(MethodFuzzSession const &) = delete;
    MethodFuzzSession & operator=(MethodFuzzSession const &) = delete;
};

/**
 * @brief Outcome returned by invoking one DataObjectMethodEntry on a MethodFuzzSession.
 *
 * Note: An operation whose declared bucket depends dynamically on container configuration
 * (e.g. DigitalIntervalSeries::addEvent on Overlapping [PureMint] vs. Disjoint
 * [CoalesceOrBranch]) reports its effective runtime contract in `effective_contract`.
 */
struct MethodInvocationOutcome {
    IdentityContract effective_contract{IdentityContract::IdentityInvariant};
    ContractTargetScope scope{};
    std::string_view type_name{};
    std::string_view method_name{};
};

/**
 * @brief Declarative row binding a public C++ method on ContainerT to its IdentityContract bucket.
 */
template<typename ContainerT>
struct DataObjectMethodEntry {
    std::string_view type_name{};
    std::string_view method_name{};
    IdentityContract declared_contract{IdentityContract::IdentityInvariant};
    MethodInvocationOutcome (*invoke)(
            MethodFuzzSession & session,
            std::string const & primary_key,
            ContainerT & primary,
            std::mt19937_64 & rng){nullptr};
};

/**
 * @brief Trait table returning the declarative method-contract catalog for ContainerT.
 */
template<typename ContainerT>
struct DataObjectMethodTable {
    [[nodiscard]] static std::span<DataObjectMethodEntry<ContainerT> const> entries() noexcept;
};

template<>
struct DataObjectMethodTable<PointData> {
    [[nodiscard]] static std::span<DataObjectMethodEntry<PointData> const> entries() noexcept;
};

template<>
struct DataObjectMethodTable<LineData> {
    [[nodiscard]] static std::span<DataObjectMethodEntry<LineData> const> entries() noexcept;
};

template<>
struct DataObjectMethodTable<MaskData> {
    [[nodiscard]] static std::span<DataObjectMethodEntry<MaskData> const> entries() noexcept;
};

template<>
struct DataObjectMethodTable<DigitalEventSeries> {
    [[nodiscard]] static std::span<DataObjectMethodEntry<DigitalEventSeries> const> entries() noexcept;
};

template<>
struct DataObjectMethodTable<DigitalIntervalSeries> {
    [[nodiscard]] static std::span<DataObjectMethodEntry<DigitalIntervalSeries> const> entries() noexcept;
};

template<>
struct DataObjectMethodTable<AnalogTimeSeries> {
    [[nodiscard]] static std::span<DataObjectMethodEntry<AnalogTimeSeries> const> entries() noexcept;
};

template<>
struct DataObjectMethodTable<TensorData> {
    [[nodiscard]] static std::span<DataObjectMethodEntry<TensorData> const> entries() noexcept;
};

/**
 * @brief Summary descriptor for inspecting all registered DataObjectMethodTable entries uniformly.
 */
struct ErasedMethodDescriptor {
    DM_DataType data_type{DM_DataType::Unknown};
    std::string_view type_name{};
    std::string_view method_name{};
    IdentityContract declared_contract{IdentityContract::IdentityInvariant};
};

/**
 * @brief Return a flattened catalog of every registered method entry across all 7 DataObject tables.
 */
[[nodiscard]] std::vector<ErasedMethodDescriptor> listAllDataObjectMethods();

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_DATA_OBJECT_METHOD_TABLE_HPP
