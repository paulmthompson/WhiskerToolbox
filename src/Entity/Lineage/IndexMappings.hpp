/**
 * @file IndexMappings.hpp
 * @brief Compact bidirectional flat-index mappings between source and derived ordered containers.
 * @ingroup Entity
 *
 * Ordered structure-of-arrays containers store elements in deterministic flat sequences `0 .. N-1`.
 * Rather than materializing per-element `EntityId -> EntityId` hash tables on provenance edges,
 * these descriptors represent the bidirectional index relation (`src_idx <-> dst_idx`) directly:
 * a 16-byte affine offset for total 1:1 maps, a ~0.13-byte/element 512-bit rank/select survivor
 * bitmask for filtered 1:0/1:1 maps, contiguous index runs with sparse merge/split outliers, or
 * frame/window group descriptors with optional run-length frame-cardinality summaries.
 *
 * @note Pure index algebra: types in this header store zero `EntityId`s and inspect no container
 *       payloads; callers join resolved flat indices against owning containers on demand.
 */
#ifndef NEURALYZER_ENTITY_LINEAGE_INDEX_MAPPINGS_HPP
#define NEURALYZER_ENTITY_LINEAGE_INDEX_MAPPINGS_HPP

#include "TimeFrame/TimeFrameIndex.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Entity::Lineage {

/**
 * @brief Constant-space (`16 B`), $O(1)$ bidirectional index bijection for total 1:1 mappings.
 *
 * Models operations where every output position `dst_idx` in `[0, element_count)` corresponds to
 * a single source position `src_idx = dst_idx + src_offset` (typically `src_offset == 0` for
 * whole-container 1:1 maps, or `src_offset > 0` for a single contiguous sub-range slice).
 */
struct AffineBijection1To1 {
    std::size_t element_count = 0;///< Number of valid output elements `dst_idx in [0, element_count)`
    std::ptrdiff_t src_offset = 0;///< Signed offset added to `dst_idx` to obtain `src_idx`

    /**
     * @brief Map an output flat index `dst_idx` to its unique source flat index `src_idx`.
     * @return `dst_idx + src_offset` when `dst_idx < element_count` and within `[0, SIZE_MAX]`, else `std::nullopt`.
     */
    [[nodiscard]] constexpr std::optional<std::size_t> mapDstToSrc(
            std::size_t dst_idx) const noexcept {
        if (dst_idx >= element_count) {
            return std::nullopt;
        }
        if (src_offset >= 0) {
            auto const u_off = static_cast<std::size_t>(src_offset);
            if (dst_idx > std::numeric_limits<std::size_t>::max() - u_off) {
                return std::nullopt;
            }
            return dst_idx + u_off;
        }
        std::size_t const mag = 0U - static_cast<std::size_t>(src_offset);
        if (dst_idx < mag) {
            return std::nullopt;
        }
        return dst_idx - mag;
    }

    /**
     * @brief Map a source flat index `src_idx` to its unique output flat index `dst_idx`.
     * @return `src_idx - src_offset` when it falls inside `[0, element_count)`, else `std::nullopt`.
     */
    [[nodiscard]] constexpr std::optional<std::size_t> mapSrcToDst(
            std::size_t src_idx) const noexcept {
        std::size_t dst = 0U;
        if (src_offset >= 0) {
            auto const u_off = static_cast<std::size_t>(src_offset);
            if (src_idx < u_off) {
                return std::nullopt;
            }
            dst = src_idx - u_off;
        } else {
            std::size_t const mag = 0U - static_cast<std::size_t>(src_offset);
            if (src_idx > std::numeric_limits<std::size_t>::max() - mag) {
                return std::nullopt;
            }
            dst = src_idx + mag;
        }
        return dst < element_count ? std::optional<std::size_t>{dst} : std::nullopt;
    }

    [[nodiscard]] constexpr bool operator==(
            AffineBijection1To1 const & other) const noexcept = default;
};

/**
 * @brief Order-preserving 1:0 / 1:1 survivor bitmask (~0.13 B/source element) with 512-bit rank/select index.
 *
 * Encodes monotonic filtering or partial conversion over `sourceCount()` input elements where bit
 * `1` means input `src_idx` survived into the output sequence (in relative order) and bit `0`
 * means input `src_idx` produced no output:
 * - `mapSrcToDst(src_idx)` (`rank1`): $O(1)$ hardware popcount from the enclosing 512-bit block checkpoint.
 * - `mapDstToSrc(dst_idx)` (`select1`): binary search over 512-bit block prefix sums followed by at most
 *   8 64-bit word popcounts (`~26.5 KB` total footprint at `source_count = 200,000`).
 */
class BitmaskSurvivor1To1 {
public:
    BitmaskSurvivor1To1() = default;

    /**
     * @brief Construct from packed 64-bit little-endian bitset words (`bit (src_idx & 63)` of `words[src_idx >> 6]`).
     *
     * Words beyond `ceil(source_count / 64)` are truncated, missing words default to `0`, and any
     * trailing bits at positions `>= source_count` in the final word are masked to `0`.
     *
     * @pre `source_count <= std::numeric_limits<std::uint32_t>::max()`
     */
    BitmaskSurvivor1To1(std::vector<std::uint64_t> survivor_words, std::size_t source_count);

    /**
     * @brief Build a survivor bitmask from a list of surviving `src_idx` positions (`< source_count`).
     *
     * Out-of-bounds indices (`>= source_count`) are ignored; duplicate indices are idempotent.
     */
    [[nodiscard]] static BitmaskSurvivor1To1 fromSurvivorIndices(
            std::size_t source_count,
            std::span<std::size_t const> survivor_src_indices);

    /**
     * @brief Build a survivor bitmask from a dense byte flag span (`non-zero` = survived, `0` = dropped).
     */
    [[nodiscard]] static BitmaskSurvivor1To1 fromByteFlags(
            std::span<std::uint8_t const> survived_flags);

    /**
     * @brief Build a survivor bitmask in $O(N/64 + K)$ by starting with all @p source_count bits
     *        set to `1` and clearing @p erased_src_indices.
     *
     * Out-of-bounds indices (`>= source_count`) are ignored; duplicate indices are idempotent.
     */
    [[nodiscard]] static BitmaskSurvivor1To1 fromErasedIndices(
            std::size_t source_count,
            std::span<std::size_t const> erased_src_indices);

    /**
     * @brief Build a survivor bitmask in $O(N/64)$ word fills by clearing the contiguous slice
     *        `[erase_start, min(source_count, erase_start + erase_count))`.
     */
    [[nodiscard]] static BitmaskSurvivor1To1 fromErasedContiguousRange(
            std::size_t source_count,
            std::size_t erase_start,
            std::size_t erase_count);

    [[nodiscard]] std::size_t sourceCount() const noexcept { return _source_count; }
    [[nodiscard]] std::size_t survivorCount() const noexcept { return _survivor_count; }
    [[nodiscard]] bool empty() const noexcept { return _survivor_count == 0U; }

    /**
     * @brief Select the source flat index `src_idx` that produced output position `dst_idx` (`select1`).
     * @return `src_idx` when `dst_idx < survivorCount()`, else `std::nullopt`.
     */
    [[nodiscard]] std::optional<std::size_t> mapDstToSrc(std::size_t dst_idx) const noexcept;

    /**
     * @brief Rank a surviving source flat index `src_idx` to its output position `dst_idx` (`rank1`).
     * @return `dst_idx` when `src_idx < sourceCount()` and bit `src_idx` is set, else `std::nullopt`.
     */
    [[nodiscard]] std::optional<std::size_t> mapSrcToDst(std::size_t src_idx) const noexcept;

    /**
     * @brief Test whether source element `src_idx` survived without computing its rank.
     */
    [[nodiscard]] bool survived(std::size_t src_idx) const noexcept;

    [[nodiscard]] std::span<std::uint64_t const> words() const noexcept { return _words; }

    /**
     * @brief Dynamic heap capacity in bytes owned by the bitset words and 512-bit rank checkpoints.
     */
    [[nodiscard]] std::size_t allocatedBytes() const noexcept {
        return _words.capacity() * sizeof(std::uint64_t) +
               _block512_rank_sums.capacity() * sizeof(std::uint32_t);
    }

    [[nodiscard]] bool operator==(BitmaskSurvivor1To1 const & other) const noexcept {
        return _source_count == other._source_count &&
               _survivor_count == other._survivor_count &&
               _words == other._words;
    }

private:
    std::size_t _source_count = 0;
    std::size_t _survivor_count = 0;
    std::vector<std::uint64_t> _words;             ///< 1 bit per source element (`ceil(_source_count / 64)` words)
    std::vector<std::uint32_t> _block512_rank_sums;///< Exclusive prefix popcount at each 8-word (512-bit) boundary
};

/**
 * @brief Streaming single-pass builder for @ref BitmaskSurvivor1To1 (`0` intermediate per-element allocations).
 */
class BitmaskSurvivorBuilder {
public:
    explicit BitmaskSurvivorBuilder(std::size_t expected_source_count = 0);

    /// Append one source element's survival flag (`true` = survived, `false` = dropped).
    void push(bool survived);

    [[nodiscard]] std::size_t size() const noexcept { return _source_count; }

    /// Finalize into an immutable indexed @ref BitmaskSurvivor1To1 (`O(N / 64)`).
    [[nodiscard]] BitmaskSurvivor1To1 finish() &&;

private:
    std::size_t _source_count = 0;
    std::vector<std::uint64_t> _words;
};

/**
 * @brief Contiguous flat-index correspondence `[dst_start, dst_start + count) <-> [src_start, src_start + count)`.
 */
struct ContiguousIndexRun {
    std::size_t dst_start = 0;
    std::size_t src_start = 0;
    std::size_t count = 0;

    [[nodiscard]] constexpr bool operator==(ContiguousIndexRun const &) const noexcept = default;
};

/**
 * @brief Explicit `(dst_idx, src_idx)` pair for non-run merge (`N:1`) or split (`1:N`) edges.
 */
struct SparseIndexOutlier {
    std::size_t dst_idx = 0;
    std::size_t src_idx = 0;

    [[nodiscard]] constexpr bool operator==(SparseIndexOutlier const &) const noexcept = default;
};

/**
 * @brief Multi-run flat-index mapping (`24 * R` bytes) augmented by optional sparse `N:1` / `1:N` outlier pairs.
 *
 * Models range copies/transfers (`R` contiguous runs, `0` outliers) and local interval coalescing
 * or splitting (unchanged prefix/suffix runs + `K` explicit merge/split pairs) with
 * $O(\log R + \log K + \text{matches})$ lookup in both directions.
 */
class PiecewiseRunMap {
public:
    PiecewiseRunMap() = default;
    explicit PiecewiseRunMap(
            std::vector<ContiguousIndexRun> runs,
            std::vector<SparseIndexOutlier> outliers = {});

    /**
     * @brief Build a @ref PiecewiseRunMap by sorting and coalescing arbitrary `(dst_idx, src_idx)` pairs.
     *
     * Consecutive `1:1` diagonal runs `(run_dst + k, run_src + k)` coalesce into
     * @ref ContiguousIndexRun entries, while multiple `src_idx` values mapping into the same
     * `dst_idx` are stored as @ref SparseIndexOutlier pairs.
     */
    [[nodiscard]] static PiecewiseRunMap fromIndexPairs(
            std::span<std::pair<std::size_t, std::size_t> const> dst_src_pairs);

    /**
     * @brief Resolve all source flat indices contributing to `dst_idx`.
     * @post `out_src_indices` is cleared and populated with sorted, duplicate-free `src_idx` values.
     */
    void mapDstToSrc(std::size_t dst_idx, std::vector<std::size_t> & out_src_indices) const;

    /**
     * @brief Resolve all output flat indices derived from `src_idx`.
     * @post `out_dst_indices` is cleared and populated with sorted, duplicate-free `dst_idx` values.
     */
    void mapSrcToDst(std::size_t src_idx, std::vector<std::size_t> & out_dst_indices) const;

    [[nodiscard]] std::size_t runCount() const noexcept { return _runs_by_dst.size(); }
    [[nodiscard]] std::size_t outlierCount() const noexcept { return _outliers_by_dst.size(); }

    [[nodiscard]] std::span<ContiguousIndexRun const> runs() const noexcept { return _runs_by_dst; }
    [[nodiscard]] std::span<SparseIndexOutlier const> outliers() const noexcept {
        return _outliers_by_dst;
    }

    [[nodiscard]] bool operator==(PiecewiseRunMap const & other) const noexcept {
        return _runs_by_dst == other._runs_by_dst &&
               _outliers_by_dst == other._outliers_by_dst;
    }

private:
    std::vector<ContiguousIndexRun> _runs_by_dst;
    std::vector<std::size_t> _dst_prefix_max_end;///< Populated only if `_runs_by_dst` has overlapping dst ranges
    std::vector<std::size_t> _src_run_order;     ///< Permutation sorted by `src_start`; empty if `_runs_by_dst` is already src-sorted
    std::vector<std::size_t> _src_prefix_max_end;///< Populated only if src ranges overlap
    bool _dst_runs_disjoint = true;
    bool _src_runs_disjoint = true;

    std::vector<SparseIndexOutlier> _outliers_by_dst;///< Sorted & unique by `(dst_idx, src_idx)`
    std::vector<SparseIndexOutlier> _outliers_by_src;///< Sorted & unique by `(src_idx, dst_idx)`
};

/**
 * @brief Run-length encoded frame-cardinality entry (`[start_frame, start_frame + frame_run_length)`
 *        each holding `elements_per_frame` items) retained when an intermediate ragged container is unloaded.
 */
struct RleFrameBoundary {
    TimeFrameIndex start_frame{0};
    std::uint32_t frame_run_length = 1;
    std::uint32_t elements_per_frame = 1;

    [[nodiscard]] constexpr bool operator==(RleFrameBoundary const &) const noexcept = default;
};

/**
 * @brief Temporal grouping relation for frame-level or interval-window aggregations.
 */
enum class TimeGroupKind : std::uint8_t {
    AllToOneByTime = 0,     ///< All source elements at frame `t` reduce into the output element at frame `t`
    OneToAllByTime = 1,     ///< Single source element at frame `t` broadcasts to all output elements at frame `t`
    IntervalWindowGather = 2///< Source elements falling within an alignment window contribute to the output row
};

/**
 * @brief Frame- or window-grouped mapping with optional RLE source frame-cardinality summary.
 */
struct TimeGroupedMapping {
    TimeGroupKind kind = TimeGroupKind::AllToOneByTime;
    std::vector<RleFrameBoundary> retained_src_frame_rle{};///< Non-empty only when an intermediate ragged source was unloaded

    /**
     * @brief Compress strictly ascending `(TimeFrameIndex, element_count)` pairs into minimal contiguous
     *        @ref RleFrameBoundary runs (omitting zero-count frames).
     */
    [[nodiscard]] static std::vector<RleFrameBoundary> encodeFrameCountsRle(
            std::span<std::pair<TimeFrameIndex, std::uint32_t> const> ordered_frame_counts);

    /**
     * @brief Resolve the source flat-index half-open interval `[flat_begin, flat_end)` at @p frame
     *        using @ref retained_src_frame_rle in $O(R)$ / prefix-sum arithmetic (`std::nullopt` if absent).
     */
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>>
    resolveRetainedSrcFlatRangeAtFrame(TimeFrameIndex frame) const noexcept;

    /**
     * @brief Resolve which `TimeFrameIndex` owns @p src_flat_idx from @ref retained_src_frame_rle
     *        (`std::nullopt` if @p retained_src_frame_rle is empty or @p src_flat_idx is out of range).
     */
    [[nodiscard]] std::optional<TimeFrameIndex>
    resolveRetainedFrameForSrcFlatIndex(std::size_t src_flat_idx) const noexcept;

    [[nodiscard]] bool operator==(TimeGroupedMapping const &) const = default;
};

/**
 * @brief Closed sum type over all flat-index and time-grouped provenance edge mappings.
 */
using MappingDescriptor = std::variant<
        AffineBijection1To1,
        BitmaskSurvivor1To1,
        PiecewiseRunMap,
        TimeGroupedMapping>;

/**
 * @defgroup EntityMutationReceipts Container Mutation Receipts
 * @ingroup Entity
 * @brief Lightweight structural index-transition receipts returned directly by entity-bearing containers.
 *
 * When an ordered container mutates its storage in place (insert, splice, coalesce, split,
 * compaction, partition transfer, or subset copy), only the container's own storage pass observes
 * the exact pre- to post-mutation flat-index transition in $O(1)$ or single-pass $O(N)$.
 *
 * Receipt types in this group share three contracts:
 * 1. **Single-pass container authority:** Produced inside the container's mutating method alongside
 *    element `EntityId` minting/tombstoning and `ContainerIdentity::edit_version` advancement, so
 *    callers never clone containers or snapshot before/after `EntityId` vectors to infer diffs.
 * 2. **Exact version-advance signal (`explicit operator bool()`):** Evaluates to `true` if and only
 *    if container storage (and `edit_version`) actually changed; no-op calls return `false` with
 *    zero heap allocations.
 * 3. **Zero-cost discardability:** Local or unbound callers ignoring the return value pay zero
 *    `MappingDescriptor` construction cost (and zero heap allocations for stack receipts such as
 *    @ref SortedSpliceReceipt); provenance-recording callers materialize @ref MappingDescriptor
 *    edges on demand.
 * @{
 */

/**
 * @brief Stack-allocated $O(1)$ structural receipt for a single sorted-container splice (`0` heap allocations when discarded).
 *
 * Models replacing a contiguous pre-edit slice `[splice_pos, splice_pos + removed_in)` in an ordered
 * container of length `n_before` with a contiguous post-edit slice `[splice_pos, splice_pos + inserted_out)`
 * while leaving `[0, splice_pos)` fixed and shifting `[splice_pos + removed_in, n_before)` by
 * `inserted_out - removed_in`:
 * - Pure insert (`removed_in == 0, inserted_out == 1`): newly inserted element has `0` upstream parents.
 * - In-place resize (`removed_in == 1, inserted_out == 1`): collapses to `16 B` @ref AffineBijection1To1.
 * - $K:1$ coalesce (`removed_in == K, inserted_out == 1`): merged slot connects to all $K$ absorbed parents.
 * - $1:2$ split (`removed_in == 1, inserted_out == 2`): both split children connect to `splice_pos`.
 * - Single delete (`removed_in == 1, inserted_out == 0`): deleted slot maps to `0` children; suffix shifts left by `1`.
 */
struct SortedSpliceReceipt {
    std::size_t n_before = 0;    ///< Pre-edit container element count
    std::size_t splice_pos = 0;  ///< First affected flat storage index (`<= n_before`)
    std::size_t removed_in = 0;  ///< Count of contiguous pre-edit elements replaced (`splice_pos + removed_in <= n_before`)
    std::size_t inserted_out = 0;///< Count of contiguous post-edit elements written at `splice_pos`
    bool changed = false;        ///< `false` when the call was a no-op (e.g. duplicate or contained interval)

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return changed; }

    [[nodiscard]] constexpr bool operator==(SortedSpliceReceipt const &) const noexcept = default;

    /**
     * @brief Materialize the exact before->after flat-index @ref MappingDescriptor on demand.
     */
    [[nodiscard]] MappingDescriptor toMappingDescriptor() const;
};

/**
 * @brief Single-pass batch deletion receipt (`0` heap allocations when `removed_count == 0`).
 *
 * Captures the exact pre- to post-compaction survival bitmask (`0 .. n_before - 1`) produced
 * during order-preserving element removal in an ordered container. When `removed_count == 0`,
 * `survivors` remains default-constructed with zero heap capacity.
 */
struct RemovalReceipt {
    std::size_t removed_count = 0;  ///< Number of elements removed (`0` on no-op)
    BitmaskSurvivor1To1 survivors{};///< Populated when `removed_count > 0`

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return removed_count > 0U; }

    [[nodiscard]] bool operator==(RemovalReceipt const &) const noexcept = default;

    /**
     * @brief Copy the survivor bitmask into a @ref MappingDescriptor.
     */
    [[nodiscard]] MappingDescriptor toMappingDescriptor() const & {
        return MappingDescriptor{survivors};
    }

    /**
     * @brief Move the survivor bitmask into a @ref MappingDescriptor without copying word buffers.
     */
    [[nodiscard]] MappingDescriptor toMappingDescriptor() && noexcept {
        return MappingDescriptor{std::move(survivors)};
    }
};

/**
 * @brief Same-type two-container partition transfer receipt (`src@v1 + dst@v1 -> src@v2 + dst@v2`).
 *
 * Captures the three flat-index mappings produced during an element transfer from a source
 * container (`input_slot_idx = 0`) into a destination container (`input_slot_idx = 1`) with zero
 * heap allocations when `moved_count == 0`:
 * - `src_survivors`: `src_before -> src_after` survival bitmask for remaining source elements.
 * - `dst_from_src`: `dst_after <-> src_before` run map for transferred elements (`slot 0`).
 * - `dst_retained`: `dst_after <-> dst_before` run map for pre-existing destination elements (`slot 1`).
 */
struct TransferReceipt {
    std::size_t moved_count = 0;        ///< Number of elements transferred (`0` on no-op)
    BitmaskSurvivor1To1 src_survivors{};///< Source survivor bitmask (`src_before -> src_after`)
    PiecewiseRunMap dst_from_src{};     ///< Transferred elements (`dst_after <-> src_before`, slot 0)
    PiecewiseRunMap dst_retained{};     ///< Pre-existing destination elements (`dst_after <-> dst_before`, slot 1)

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return moved_count > 0U; }

    [[nodiscard]] bool operator==(TransferReceipt const &) const noexcept = default;

    /**
     * @brief Construct a @ref TransferReceipt in $O(N_{\text{src}}/64 + K \log K)$ from sorted
     *        erased source indices and non-decreasing pre-insertion destination cut positions.
     *
     * Models inserting `K` moved elements at non-decreasing pre-edit destination offsets
     * `0 <= dst_insert_cuts[0] <= ... <= dst_insert_cuts[K - 1] <= dst_count_before`, where moved
     * item `m` originated at `src_idx_by_cut[m]` (`< src_count_before`) and lands at post-edit
     * destination index `dst_insert_cuts[m] + m`, shifting retained destination slices right.
     *
     * @pre `erased_src_indices.size() == dst_insert_cuts.size() == src_idx_by_cut.size()`
     * @pre `dst_insert_cuts` is non-decreasing with every entry `<= dst_count_before`
     */
    [[nodiscard]] static TransferReceipt fromSortedInsertCuts(
            std::size_t src_count_before,
            std::span<std::size_t const> erased_src_indices,
            std::size_t dst_count_before,
            std::span<std::size_t const> dst_insert_cuts,
            std::span<std::size_t const> src_idx_by_cut);
};

/**
 * @brief Same-type two-container (or self-copy) subset copy receipt (`src@v1 + dst@v1 -> dst@v2`).
 *
 * Captures the two flat-index mappings produced when copying a subset of elements from a source
 * container (`input_slot_idx = 0`) into a destination container (`input_slot_idx = 1`) with zero
 * heap allocations when `copied_count == 0`:
 * - `dst_from_src`: `dst_after <-> src_before` run/outlier map for copied or coalesced elements (`slot 0`).
 * - `dst_retained_or_absorbed`: `dst_after <-> dst_before` run/outlier map for pre-existing
 *   destination elements retained in place or absorbed during disjoint interval merging (`slot 1`).
 */
struct CopyReceipt {
    std::size_t copied_count = 0;              ///< Number of copied elements contributing to destination changes (`0` on no-op)
    PiecewiseRunMap dst_from_src{};            ///< Copied/coalesced source mapping (`slot 0`)
    PiecewiseRunMap dst_retained_or_absorbed{};///< Retained runs + absorbed disjoint outliers (`slot 1`)

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return copied_count > 0U; }

    [[nodiscard]] bool operator==(CopyReceipt const &) const noexcept = default;

    /**
     * @brief Combine `dst_from_src` and `dst_retained_or_absorbed` into a single `before -> after`
     *        @ref PiecewiseRunMap when `src` and `dst` refer to the same container (`self-copy`).
     */
    [[nodiscard]] PiecewiseRunMap toSelfCopyRunMap() const;

    /**
     * @brief Build only the shifted-retained destination @ref PiecewiseRunMap (`dst_before -> dst_after`)
     *        for `K` elements inserted at non-decreasing pre-edit cut offsets (`O(K)`).
     *
     * @pre `dst_insert_cuts` is non-decreasing with every entry `<= dst_count_before`
     */
    [[nodiscard]] static PiecewiseRunMap retainedRunsFromSortedInsertCuts(
            std::size_t dst_count_before,
            std::span<std::size_t const> dst_insert_cuts);

    /**
     * @brief Construct a @ref CopyReceipt in $O(K \log K)$ for non-coalescing insertions (`1:1`
     *        copied elements inserted at non-decreasing pre-edit destination cut offsets).
     *
     * @pre `dst_insert_cuts.size() == src_idx_by_cut.size()`
     * @pre `dst_insert_cuts` is non-decreasing with every entry `<= dst_count_before`
     */
    [[nodiscard]] static CopyReceipt fromSortedInsertCuts(
            std::size_t dst_count_before,
            std::span<std::size_t const> dst_insert_cuts,
            std::span<std::size_t const> src_idx_by_cut);
};

/**
 * @brief Compose two sequential mappings `first` (`V_0 -> V_1`) and `second` (`V_1 -> V_2`)
 *        into a single `V_0 -> V_2` @ref MappingDescriptor.
 *
 * Preserves $O(1)$ @ref AffineBijection1To1, chained @ref BitmaskSurvivor1To1, and identity-offset
 * @ref TimeGroupedMapping RLE fast paths, and intersects @ref ContiguousIndexRun intervals plus
 * propagates @ref SparseIndexOutlier pairs in $O((R_1 + R_2) \log R_1 + K_1 + K_2)$ (independent of
 * container element count $N$). Non-identity compositions involving @ref TimeGroupedMapping degrade
 * to an `AllToOneByTime` @ref TimeGroupedMapping.
 */
[[nodiscard]] MappingDescriptor composeFlatIndexMappings(
        MappingDescriptor const & first,
        MappingDescriptor const & second);

/** @} */

/**
 * @brief Dispatch `dst_idx -> src_idx` resolution across flat-index mapping variants
 *        (`AffineBijection1To1`, `BitmaskSurvivor1To1`, `PiecewiseRunMap`).
 *
 * @return `true` when @p mapping is a flat-index variant (`out_src_indices` cleared and populated
 *         with sorted unique matches); `false` when @p mapping is @ref TimeGroupedMapping.
 */
bool tryMapDstToSrcIndices(
        MappingDescriptor const & mapping,
        std::size_t dst_idx,
        std::vector<std::size_t> & out_src_indices);

/**
 * @brief Dispatch `src_idx -> dst_idx` resolution across flat-index mapping variants.
 *
 * @return `true` when @p mapping is a flat-index variant (`out_dst_indices` cleared and populated
 *         with sorted unique matches); `false` when @p mapping is @ref TimeGroupedMapping.
 */
bool tryMapSrcToDstIndices(
        MappingDescriptor const & mapping,
        std::size_t src_idx,
        std::vector<std::size_t> & out_dst_indices);

}// namespace Neuralyzer::Entity::Lineage

#endif// NEURALYZER_ENTITY_LINEAGE_INDEX_MAPPINGS_HPP
