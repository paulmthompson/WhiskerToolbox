/**
 * @file CowViewIsolationVerifier.hpp
 * @brief Rolling Copy-on-Write view isolation verifier (Law A3) and multi-clock TimeEntity tracker
 *
 * Copy-on-Write view isolation and multi-clock TimeEntity verification primitives:
 * - FrozenCowViewPool (Law A3): maintains a bounded rolling ring buffer of live Copy-on-Write
 *   views (`DigitalEventSeries::createView` / `createFullView`, `DigitalIntervalSeries::createView`
 *   / `createFullView`, `AnalogTimeSeries::createView`, `TensorColumnAnalogStorage` column slices,
 *   nested views-of-views, and shallow-copied CoW `TensorData` snapshots) captured mid-trace,
 *   asserting bit-for-bit invariance across all subsequent Bucket 1-5 mutations on their owning
 *   parent containers.
 * - MultiClockTimeEntityTracker: exercises multi-clock `TimeEntity` registration, idempotency,
 *   namespace isolation, mixed-kind `EntityGroupManager` membership, and cross-clock
 *   `getTimeIndicesInGroupConverted()` equivalence during randomized fuzz traces.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_COW_VIEW_ISOLATION_VERIFIER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_COW_VIEW_ISOLATION_VERIFIER_HPP

#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityId.hpp"
#include "oracle_v2/DataObjectMethodTable.hpp"
#include "oracle_v2/IdentityContractVerifier.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

class AnalogTimeSeries;
class DataManager;
class DigitalEventSeries;
class DigitalIntervalSeries;
class LineData;
class MaskData;
class PointData;
class RaggedAnalogTimeSeries;
class TensorData;
class TimeFrame;

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Rolling pool of live Copy-on-Write views audited for bit-for-bit invariance (Law A3).
 */
class FrozenCowViewPool {
public:
    using ViewHandleVariant = std::variant<
            std::shared_ptr<DigitalEventSeries const>,
            std::shared_ptr<DigitalIntervalSeries const>,
            std::shared_ptr<AnalogTimeSeries const>,
            std::shared_ptr<TensorData const>,
            std::shared_ptr<PointData const>,
            std::shared_ptr<LineData const>,
            std::shared_ptr<MaskData const>,
            std::shared_ptr<RaggedAnalogTimeSeries const>>;

    struct PinnedEntry {
        std::size_t pinned_at_step{0};
        std::string source_key{};
        std::string_view view_kind{};
        std::size_t expected_primary_count{0};
        std::size_t expected_secondary_count{0};
        std::uint64_t expected_bit_digest{0};
        ViewHandleVariant handle;
    };

    explicit FrozenCowViewPool(std::size_t max_pinned_views = 8U);

    void clear() noexcept;

    [[nodiscard]] std::size_t size() const noexcept { return m_entries.size(); }
    [[nodiscard]] std::size_t maxViews() const noexcept { return m_max_views; }
    [[nodiscard]] std::size_t totalPinnedCount() const noexcept { return m_total_pinned; }
    [[nodiscard]] std::span<PinnedEntry const> entries() const noexcept { return m_entries; }

    /// Pin an explicit DigitalEventSeries CoW view at @p step.
    void pinEventView(
            std::shared_ptr<DigitalEventSeries const> view,
            std::string source_key,
            std::string_view view_kind,
            std::size_t step);

    /// Pin an explicit DigitalIntervalSeries CoW view at @p step.
    void pinIntervalView(
            std::shared_ptr<DigitalIntervalSeries const> view,
            std::string source_key,
            std::string_view view_kind,
            std::size_t step);

    /// Pin an explicit AnalogTimeSeries CoW view (including TensorColumnAnalogStorage slices) at @p step.
    void pinAnalogView(
            std::shared_ptr<AnalogTimeSeries const> view,
            std::string source_key,
            std::string_view view_kind,
            std::size_t step);

    /// Pin an explicit shallow-copied CoW TensorData snapshot at @p step.
    void pinTensorSnapshot(
            std::shared_ptr<TensorData const> snapshot,
            std::string source_key,
            std::string_view view_kind,
            std::size_t step);

    /// Pin an explicit PointData CoW view at @p step.
    void pinPointView(
            std::shared_ptr<PointData const> view,
            std::string source_key,
            std::string_view view_kind,
            std::size_t step);

    /// Pin an explicit LineData CoW view at @p step.
    void pinLineView(
            std::shared_ptr<LineData const> view,
            std::string source_key,
            std::string_view view_kind,
            std::size_t step);

    /// Pin an explicit MaskData CoW view at @p step.
    void pinMaskView(
            std::shared_ptr<MaskData const> view,
            std::string source_key,
            std::string_view view_kind,
            std::size_t step);

    /// Pin an explicit RaggedAnalogTimeSeries CoW view at @p step.
    void pinRaggedAnalogView(
            std::shared_ptr<RaggedAnalogTimeSeries const> view,
            std::string source_key,
            std::string_view view_kind,
            std::size_t step);

    /**
     * @brief Randomly sample a CoW-capable active container in @p session, pin a new view
     *        (range view, EntityId-subset view, full view, nested view-of-view, TensorColumn
     *        slice, or shallow TensorData CoW copy), and also exercise view-to-parent isolation.
     * @return true if a view was pinned into the pool; false if no active target supports CoW views.
     */
    bool pinRandomViewFromSession(
            MethodFuzzSession const & session,
            std::span<TestStochastic::HostedDataSlot const> active_targets,
            std::size_t step,
            std::mt19937_64 & rng);

    /**
     * @brief Verify bit-for-bit invariance of every currently pinned view in the pool (Law A3).
     *
     * Performs zero heap allocations when all views match their frozen snapshots.
     *
     * @param current_step Current trace step index (reported in failure diagnostics).
     * @return std::nullopt if all pinned views are bit-for-bit unchanged; otherwise a detailed
     *         Law A3 failure message.
     */
    [[nodiscard]] std::optional<std::string> verifyAllPinnedViews(std::size_t current_step) const;

private:
    void insertOrEvict(PinnedEntry entry);

    std::size_t m_max_views{8U};
    std::size_t m_write_cursor{0U};
    std::size_t m_total_pinned{0U};
    std::vector<PinnedEntry> m_entries;
};

/**
 * @brief Ground-truth tracker and auditor for multi-clock TimeEntity invariants across fuzz steps.
 */
class MultiClockTimeEntityTracker {
public:
    void reset() noexcept;

    /**
     * @brief Seed initial overlapping TimeFrameIndex TimeEntities on both "time" and "fast_clk"
     *        clocks and enroll a mixed subset into @p session.group_alpha and @p session.group_beta
     *        alongside discrete DataObject entities.
     */
    void seedSessionTimeEntities(MethodFuzzSession & session, std::mt19937_64 & rng);

    /**
     * @brief Execute a randomized single or range ensureTimeEntityId(s) operation on "time" or
     *        "fast_clk", updating internal ground truth and returning the Bucket 2 PureMint scope.
     *
     * @throws std::logic_error if idempotent re-query or cross-clock namespace uniqueness fails.
     */
    [[nodiscard]] ContractTargetScope executeRandomClockMintStep(
            MethodFuzzSession & session,
            std::mt19937_64 & rng);

    /**
     * @brief Audit resolveTimeEntity(), cross-clock uniqueness, container/tombstone rejection,
     *        getTimeIndicesInGroup(), and cross-clock getTimeIndicesInGroupConverted() against
     *        exact convert_time_index() ground truth.
     *
     * @return std::nullopt when valid; human-readable violation description on mismatch.
     */
    [[nodiscard]] std::optional<std::string> verifyInvariants(
            MethodFuzzSession const & session) const;

private:
    EntityId recordAndCheckMint(
            std::string_view clock_key,
            std::int64_t frame_value,
            EntityId minted_id);

    std::map<std::int64_t, EntityId> m_primary_time_entities;
    std::map<std::int64_t, EntityId> m_secondary_time_entities;
    std::vector<EntityId> m_group_alpha_time_entities;
    std::vector<EntityId> m_group_beta_time_entities;
};

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_COW_VIEW_ISOLATION_VERIFIER_HPP
