/**
 * @file IndexMappings.cpp
 * @brief Implementation of compact bidirectional flat-index lineage mappings.
 */
#include "Entity/Lineage/IndexMappings.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <iterator>
#include <numeric>

namespace Neuralyzer::Entity::Lineage {

namespace {

constexpr std::size_t kBitsPerWord = 64U;
constexpr std::size_t kWordsPerBlock = 8U;// 512 bits per rank checkpoint

void sortAndUniqueIndices(std::vector<std::size_t> & indices) {
    if (indices.size() <= 1U) {
        return;
    }
    std::ranges::sort(indices);
    auto const [dup_begin, dup_end] = std::ranges::unique(indices);
    indices.erase(dup_begin, dup_end);
}

}// namespace

// =============================================================================
// BitmaskSurvivor1To1 & BitmaskSurvivorBuilder
// =============================================================================

BitmaskSurvivor1To1::BitmaskSurvivor1To1(
        std::vector<std::uint64_t> survivor_words,
        std::size_t const source_count)
    : _source_count(source_count) {
    assert(source_count <= static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) &&
           "BitmaskSurvivor1To1: source_count exceeds 32-bit block rank counter range");

    if (_source_count == 0U) {
        return;
    }

    std::size_t const required_words = (_source_count + (kBitsPerWord - 1U)) / kBitsPerWord;
    survivor_words.resize(required_words, 0ULL);

    unsigned const trailing_valid_bits = static_cast<unsigned>(_source_count & (kBitsPerWord - 1U));
    if (trailing_valid_bits != 0U) {
        std::uint64_t const valid_mask = (1ULL << trailing_valid_bits) - 1ULL;
        survivor_words.back() &= valid_mask;
    }

    _words = std::move(survivor_words);
    _words.shrink_to_fit();

    std::size_t const num_blocks = (_words.size() + (kWordsPerBlock - 1U)) / kWordsPerBlock;
    _block512_rank_sums.resize(num_blocks, 0U);

    std::size_t running_popcount = 0U;
    for (std::size_t b = 0U; b < num_blocks; ++b) {
        _block512_rank_sums[b] = static_cast<std::uint32_t>(running_popcount);
        std::size_t const word_begin = b * kWordsPerBlock;
        std::size_t const word_end = std::min(_words.size(), word_begin + kWordsPerBlock);
        for (std::size_t w = word_begin; w < word_end; ++w) {
            running_popcount += static_cast<std::size_t>(std::popcount(_words[w]));
        }
    }
    _block512_rank_sums.shrink_to_fit();
    _survivor_count = running_popcount;
}

BitmaskSurvivor1To1 BitmaskSurvivor1To1::fromSurvivorIndices(
        std::size_t const source_count,
        std::span<std::size_t const> const survivor_src_indices) {
    if (source_count == 0U) {
        return {};
    }
    std::size_t const required_words = (source_count + (kBitsPerWord - 1U)) / kBitsPerWord;
    std::vector<std::uint64_t> words(required_words, 0ULL);
    for (std::size_t const src_idx: survivor_src_indices) {
        if (src_idx < source_count) {
            words[src_idx >> 6U] |= (1ULL << (src_idx & 63U));
        }
    }
    return BitmaskSurvivor1To1(std::move(words), source_count);
}

BitmaskSurvivor1To1 BitmaskSurvivor1To1::fromByteFlags(
        std::span<std::uint8_t const> const survived_flags) {
    std::size_t const source_count = survived_flags.size();
    if (source_count == 0U) {
        return {};
    }
    std::size_t const required_words = (source_count + (kBitsPerWord - 1U)) / kBitsPerWord;
    std::vector<std::uint64_t> words(required_words, 0ULL);
    for (std::size_t i = 0U; i < source_count; ++i) {
        if (survived_flags[i] != 0U) {
            words[i >> 6U] |= (1ULL << (i & 63U));
        }
    }
    return BitmaskSurvivor1To1(std::move(words), source_count);
}

BitmaskSurvivor1To1 BitmaskSurvivor1To1::fromErasedIndices(
        std::size_t const source_count,
        std::span<std::size_t const> const erased_src_indices) {
    if (source_count == 0U) {
        return {};
    }
    std::size_t const required_words = (source_count + (kBitsPerWord - 1U)) / kBitsPerWord;
    std::vector<std::uint64_t> words(required_words, ~0ULL);
    for (std::size_t const src_idx: erased_src_indices) {
        if (src_idx < source_count) {
            words[src_idx >> 6U] &= ~(1ULL << (src_idx & 63U));
        }
    }
    return BitmaskSurvivor1To1(std::move(words), source_count);
}

BitmaskSurvivor1To1 BitmaskSurvivor1To1::fromErasedContiguousRange(
        std::size_t const source_count,
        std::size_t const erase_start,
        std::size_t const erase_count) {
    if (source_count == 0U) {
        return {};
    }
    std::size_t const required_words = (source_count + (kBitsPerWord - 1U)) / kBitsPerWord;
    std::vector<std::uint64_t> words(required_words, ~0ULL);
    if (erase_start < source_count && erase_count > 0U) {
        std::size_t const clamped_count = std::min(erase_count, source_count - erase_start);
        std::size_t const erase_end = erase_start + clamped_count;
        std::size_t const first_word = erase_start >> 6U;
        std::size_t const last_word = (erase_end - 1U) >> 6U;
        unsigned const first_bit = static_cast<unsigned>(erase_start & 63U);
        unsigned const end_bit = static_cast<unsigned>(erase_end & 63U);

        if (first_word == last_word) {
            std::uint64_t const lo_keep = (first_bit == 0U) ? 0ULL : ((1ULL << first_bit) - 1ULL);
            std::uint64_t const hi_keep = (end_bit == 0U) ? 0ULL : (~0ULL << end_bit);
            words[first_word] &= (lo_keep | hi_keep);
        } else {
            if (first_bit == 0U) {
                words[first_word] = 0ULL;
            } else {
                words[first_word] &= ((1ULL << first_bit) - 1ULL);
            }
            for (std::size_t w = first_word + 1U; w < last_word; ++w) {
                words[w] = 0ULL;
            }
            if (end_bit == 0U) {
                words[last_word] = 0ULL;
            } else {
                words[last_word] &= (~0ULL << end_bit);
            }
        }
    }
    return BitmaskSurvivor1To1(std::move(words), source_count);
}

bool BitmaskSurvivor1To1::survived(std::size_t const src_idx) const noexcept {
    if (src_idx >= _source_count) {
        return false;
    }
    return ((_words[src_idx >> 6U] >> (src_idx & 63U)) & 1ULL) != 0ULL;
}

std::optional<std::size_t> BitmaskSurvivor1To1::mapSrcToDst(
        std::size_t const src_idx) const noexcept {
    if (src_idx >= _source_count) {
        return std::nullopt;
    }
    std::size_t const word_idx = src_idx >> 6U;
    std::uint64_t const word = _words[word_idx];
    unsigned const bit_pos = static_cast<unsigned>(src_idx & 63U);
    if (((word >> bit_pos) & 1ULL) == 0ULL) {
        return std::nullopt;
    }

    std::size_t const block_idx = word_idx >> 3U;
    std::size_t rank = static_cast<std::size_t>(_block512_rank_sums[block_idx]);
    std::size_t const block_first_word = block_idx << 3U;
    for (std::size_t w = block_first_word; w < word_idx; ++w) {
        rank += static_cast<std::size_t>(std::popcount(_words[w]));
    }
    std::uint64_t const low_mask = (bit_pos == 0U) ? 0ULL : ((1ULL << bit_pos) - 1ULL);
    rank += static_cast<std::size_t>(std::popcount(word & low_mask));
    return rank;
}

std::optional<std::size_t> BitmaskSurvivor1To1::mapDstToSrc(
        std::size_t const dst_idx) const noexcept {
    if (dst_idx >= _survivor_count) {
        return std::nullopt;
    }

    // Locate last 512-bit block whose exclusive prefix sum is <= dst_idx
    auto const upper = std::ranges::upper_bound(
            _block512_rank_sums,
            static_cast<std::uint32_t>(dst_idx));
    assert(upper != _block512_rank_sums.begin());
    std::size_t const block_idx =
            static_cast<std::size_t>(std::distance(_block512_rank_sums.begin(), upper) - 1);

    std::size_t remaining = dst_idx - static_cast<std::size_t>(_block512_rank_sums[block_idx]);
    std::size_t const word_begin = block_idx << 3U;
    std::size_t const word_end = std::min(_words.size(), word_begin + kWordsPerBlock);

    for (std::size_t w = word_begin; w < word_end; ++w) {
        std::uint64_t v = _words[w];
        auto const wc = static_cast<std::size_t>(std::popcount(v));
        if (remaining >= wc) {
            remaining -= wc;
            continue;
        }
        for (std::size_t k = 0U; k < remaining; ++k) {
            v &= (v - 1ULL);
        }
        return (w << 6U) + static_cast<std::size_t>(std::countr_zero(v));
    }

    return std::nullopt;
}

BitmaskSurvivorBuilder::BitmaskSurvivorBuilder(std::size_t const expected_source_count) {
    if (expected_source_count > 0U) {
        _words.reserve((expected_source_count + (kBitsPerWord - 1U)) / kBitsPerWord);
    }
}

void BitmaskSurvivorBuilder::push(bool const survived) {
    std::size_t const word_idx = _source_count >> 6U;
    unsigned const bit_pos = static_cast<unsigned>(_source_count & 63U);
    if (word_idx >= _words.size()) {
        _words.push_back(0ULL);
    }
    if (survived) {
        _words[word_idx] |= (1ULL << bit_pos);
    }
    ++_source_count;
}

BitmaskSurvivor1To1 BitmaskSurvivorBuilder::finish() && {
    return BitmaskSurvivor1To1(std::move(_words), _source_count);
}

// =============================================================================
// PiecewiseRunMap
// =============================================================================

PiecewiseRunMap::PiecewiseRunMap(
        std::vector<ContiguousIndexRun> runs,
        std::vector<SparseIndexOutlier> outliers) {
    std::erase_if(runs, [](ContiguousIndexRun const & r) { return r.count == 0U; });
    std::ranges::sort(runs, [](ContiguousIndexRun const & a, ContiguousIndexRun const & b) {
        if (a.dst_start != b.dst_start) {
            return a.dst_start < b.dst_start;
        }
        if (a.src_start != b.src_start) {
            return a.src_start < b.src_start;
        }
        return a.count < b.count;
    });
    auto const [r_dup_begin, r_dup_end] = std::ranges::unique(runs);
    runs.erase(r_dup_begin, r_dup_end);
    _runs_by_dst = std::move(runs);

    if (_runs_by_dst.size() > 1U) {
        bool src_monotonic = true;
        for (std::size_t i = 1U; i < _runs_by_dst.size(); ++i) {
            ContiguousIndexRun const & prev = _runs_by_dst[i - 1U];
            ContiguousIndexRun const & curr = _runs_by_dst[i];
            if (prev.dst_start + prev.count > curr.dst_start) {
                _dst_runs_disjoint = false;
            }
            if (prev.src_start > curr.src_start) {
                src_monotonic = false;
            } else if (prev.src_start + prev.count > curr.src_start) {
                _src_runs_disjoint = false;
            }
        }

        if (!_dst_runs_disjoint) {
            _dst_prefix_max_end.resize(_runs_by_dst.size(), 0U);
            std::size_t running_max = 0U;
            for (std::size_t i = 0U; i < _runs_by_dst.size(); ++i) {
                running_max = std::max(
                        running_max, _runs_by_dst[i].dst_start + _runs_by_dst[i].count);
                _dst_prefix_max_end[i] = running_max;
            }
        }

        if (!src_monotonic) {
            _src_run_order.resize(_runs_by_dst.size());
            std::ranges::iota(_src_run_order, std::size_t{0U});
            std::ranges::sort(_src_run_order, [this](std::size_t const a, std::size_t const b) {
                ContiguousIndexRun const & ra = _runs_by_dst[a];
                ContiguousIndexRun const & rb = _runs_by_dst[b];
                if (ra.src_start != rb.src_start) {
                    return ra.src_start < rb.src_start;
                }
                return ra.dst_start < rb.dst_start;
            });
            _src_runs_disjoint = true;
            for (std::size_t i = 1U; i < _src_run_order.size(); ++i) {
                ContiguousIndexRun const & prev = _runs_by_dst[_src_run_order[i - 1U]];
                ContiguousIndexRun const & curr = _runs_by_dst[_src_run_order[i]];
                if (prev.src_start + prev.count > curr.src_start) {
                    _src_runs_disjoint = false;
                    break;
                }
            }
        }

        if (!_src_runs_disjoint) {
            _src_prefix_max_end.resize(_runs_by_dst.size(), 0U);
            std::size_t running_max = 0U;
            for (std::size_t i = 0U; i < _runs_by_dst.size(); ++i) {
                std::size_t const r_idx = _src_run_order.empty() ? i : _src_run_order[i];
                running_max = std::max(
                        running_max, _runs_by_dst[r_idx].src_start + _runs_by_dst[r_idx].count);
                _src_prefix_max_end[i] = running_max;
            }
        }
    }

    if (!outliers.empty()) {
        std::ranges::sort(
                outliers,
                [](SparseIndexOutlier const & a, SparseIndexOutlier const & b) {
                    if (a.dst_idx != b.dst_idx) {
                        return a.dst_idx < b.dst_idx;
                    }
                    return a.src_idx < b.src_idx;
                });
        auto const [o_dup_begin, o_dup_end] = std::ranges::unique(outliers);
        outliers.erase(o_dup_begin, o_dup_end);
        _outliers_by_dst = outliers;

        _outliers_by_src = std::move(outliers);
        std::ranges::sort(
                _outliers_by_src,
                [](SparseIndexOutlier const & a, SparseIndexOutlier const & b) {
                    if (a.src_idx != b.src_idx) {
                        return a.src_idx < b.src_idx;
                    }
                    return a.dst_idx < b.dst_idx;
                });
    }
}

void PiecewiseRunMap::mapDstToSrc(
        std::size_t const dst_idx,
        std::vector<std::size_t> & out_src_indices) const {
    out_src_indices.clear();

    if (!_runs_by_dst.empty()) {
        // Upper limit: only runs with dst_start <= dst_idx can contain dst_idx
        auto const upper = std::ranges::upper_bound(
                _runs_by_dst,
                dst_idx,
                std::less<>{},
                &ContiguousIndexRun::dst_start);
        auto const end_pos = static_cast<std::size_t>(std::distance(_runs_by_dst.begin(), upper));

        if (end_pos > 0U) {
            if (_dst_runs_disjoint) {
                ContiguousIndexRun const & cand = _runs_by_dst[end_pos - 1U];
                std::size_t const offset = dst_idx - cand.dst_start;
                if (offset < cand.count) {
                    out_src_indices.push_back(cand.src_start + offset);
                }
            } else {
                // Lower limit via _dst_prefix_max_end: first index i with prefix_max_end[i] > dst_idx
                auto const low_it = std::ranges::upper_bound(
                        _dst_prefix_max_end.begin(),
                        _dst_prefix_max_end.begin() + static_cast<std::ptrdiff_t>(end_pos),
                        dst_idx);
                auto const start_pos =
                        static_cast<std::size_t>(std::distance(_dst_prefix_max_end.begin(), low_it));
                for (std::size_t i = start_pos; i < end_pos; ++i) {
                    ContiguousIndexRun const & cand = _runs_by_dst[i];
                    std::size_t const offset = dst_idx - cand.dst_start;
                    if (offset < cand.count) {
                        out_src_indices.push_back(cand.src_start + offset);
                    }
                }
            }
        }
    }

    if (!_outliers_by_dst.empty()) {
        auto it = std::ranges::lower_bound(
                _outliers_by_dst,
                dst_idx,
                std::less<>{},
                &SparseIndexOutlier::dst_idx);
        while (it != _outliers_by_dst.end() && it->dst_idx == dst_idx) {
            out_src_indices.push_back(it->src_idx);
            ++it;
        }
    }

    sortAndUniqueIndices(out_src_indices);
}

void PiecewiseRunMap::mapSrcToDst(
        std::size_t const src_idx,
        std::vector<std::size_t> & out_dst_indices) const {
    out_dst_indices.clear();

    if (!_runs_by_dst.empty()) {
        std::size_t end_pos = 0U;
        if (_src_run_order.empty()) {
            auto const upper = std::ranges::upper_bound(
                    _runs_by_dst,
                    src_idx,
                    std::less<>{},
                    &ContiguousIndexRun::src_start);
            end_pos = static_cast<std::size_t>(std::distance(_runs_by_dst.begin(), upper));
        } else {
            auto const upper = std::ranges::upper_bound(
                    _src_run_order,
                    src_idx,
                    std::less<>{},
                    [this](std::size_t const r_idx) { return _runs_by_dst[r_idx].src_start; });
            end_pos = static_cast<std::size_t>(std::distance(_src_run_order.begin(), upper));
        }

        if (end_pos > 0U) {
            if (_src_runs_disjoint) {
                std::size_t const r_idx =
                        _src_run_order.empty() ? (end_pos - 1U) : _src_run_order[end_pos - 1U];
                ContiguousIndexRun const & cand = _runs_by_dst[r_idx];
                std::size_t const offset = src_idx - cand.src_start;
                if (offset < cand.count) {
                    out_dst_indices.push_back(cand.dst_start + offset);
                }
            } else {
                auto const low_it = std::ranges::upper_bound(
                        _src_prefix_max_end.begin(),
                        _src_prefix_max_end.begin() + static_cast<std::ptrdiff_t>(end_pos),
                        src_idx);
                auto const start_pos =
                        static_cast<std::size_t>(std::distance(_src_prefix_max_end.begin(), low_it));
                for (std::size_t i = start_pos; i < end_pos; ++i) {
                    std::size_t const r_idx = _src_run_order.empty() ? i : _src_run_order[i];
                    ContiguousIndexRun const & cand = _runs_by_dst[r_idx];
                    std::size_t const offset = src_idx - cand.src_start;
                    if (offset < cand.count) {
                        out_dst_indices.push_back(cand.dst_start + offset);
                    }
                }
            }
        }
    }

    if (!_outliers_by_src.empty()) {
        auto it = std::ranges::lower_bound(
                _outliers_by_src,
                src_idx,
                std::less<>{},
                &SparseIndexOutlier::src_idx);
        while (it != _outliers_by_src.end() && it->src_idx == src_idx) {
            out_dst_indices.push_back(it->dst_idx);
            ++it;
        }
    }

    sortAndUniqueIndices(out_dst_indices);
}

// =============================================================================
// TimeGroupedMapping RLE Helpers
// =============================================================================

std::vector<RleFrameBoundary> TimeGroupedMapping::encodeFrameCountsRle(
        std::span<std::pair<TimeFrameIndex, std::uint32_t> const> const ordered_frame_counts) {
    std::vector<RleFrameBoundary> rle;
    for (auto const & [frame, count]: ordered_frame_counts) {
        if (count == 0U) {
            continue;
        }
        if (!rle.empty()) {
            RleFrameBoundary & tail = rle.back();
            std::int64_t const next_contiguous_frame =
                    tail.start_frame.getValue() + static_cast<std::int64_t>(tail.frame_run_length);
            if (frame.getValue() == next_contiguous_frame &&
                tail.elements_per_frame == count &&
                tail.frame_run_length < std::numeric_limits<std::uint32_t>::max()) {
                ++tail.frame_run_length;
                continue;
            }
        }
        rle.push_back(RleFrameBoundary{
                .start_frame = frame,
                .frame_run_length = 1U,
                .elements_per_frame = count});
    }
    rle.shrink_to_fit();
    return rle;
}

std::optional<std::pair<std::size_t, std::size_t>>
TimeGroupedMapping::resolveRetainedSrcFlatRangeAtFrame(TimeFrameIndex const frame) const noexcept {
    if (retained_src_frame_rle.empty()) {
        return std::nullopt;
    }

    std::size_t flat_cursor = 0U;
    std::int64_t const target = frame.getValue();
    for (RleFrameBoundary const & run: retained_src_frame_rle) {
        if (run.frame_run_length == 0U || run.elements_per_frame == 0U) {
            continue;
        }
        std::int64_t const run_start = run.start_frame.getValue();
        if (target < run_start) {
            return std::nullopt;
        }
        std::int64_t const run_end = run_start + static_cast<std::int64_t>(run.frame_run_length);
        auto const per_frame = static_cast<std::size_t>(run.elements_per_frame);
        if (target < run_end) {
            auto const frame_offset = static_cast<std::size_t>(target - run_start);
            std::size_t const begin_idx = flat_cursor + frame_offset * per_frame;
            return std::pair<std::size_t, std::size_t>{begin_idx, begin_idx + per_frame};
        }
        flat_cursor += static_cast<std::size_t>(run.frame_run_length) * per_frame;
    }
    return std::nullopt;
}

std::optional<TimeFrameIndex>
TimeGroupedMapping::resolveRetainedFrameForSrcFlatIndex(
        std::size_t const src_flat_idx) const noexcept {
    if (retained_src_frame_rle.empty()) {
        return std::nullopt;
    }

    std::size_t flat_cursor = 0U;
    for (RleFrameBoundary const & run: retained_src_frame_rle) {
        if (run.frame_run_length == 0U || run.elements_per_frame == 0U) {
            continue;
        }
        auto const per_frame = static_cast<std::size_t>(run.elements_per_frame);
        std::size_t const run_elements =
                static_cast<std::size_t>(run.frame_run_length) * per_frame;
        if (src_flat_idx < flat_cursor + run_elements) {
            std::size_t const local = src_flat_idx - flat_cursor;
            auto const frame_offset = static_cast<std::int64_t>(local / per_frame);
            return TimeFrameIndex{run.start_frame.getValue() + frame_offset};
        }
        flat_cursor += run_elements;
    }
    return std::nullopt;
}

// =============================================================================
// Variant Dispatch Helpers
// =============================================================================

bool tryMapDstToSrcIndices(
        MappingDescriptor const & mapping,
        std::size_t const dst_idx,
        std::vector<std::size_t> & out_src_indices) {
    return std::visit(
            [dst_idx, &out_src_indices](auto const & m) -> bool {
                using T = std::decay_t<decltype(m)>;
                if constexpr (std::is_same_v<T, AffineBijection1To1> ||
                              std::is_same_v<T, BitmaskSurvivor1To1>) {
                    out_src_indices.clear();
                    if (auto const src = m.mapDstToSrc(dst_idx)) {
                        out_src_indices.push_back(*src);
                    }
                    return true;
                } else if constexpr (std::is_same_v<T, PiecewiseRunMap>) {
                    m.mapDstToSrc(dst_idx, out_src_indices);
                    return true;
                } else {
                    out_src_indices.clear();
                    return false;
                }
            },
            mapping);
}

bool tryMapSrcToDstIndices(
        MappingDescriptor const & mapping,
        std::size_t const src_idx,
        std::vector<std::size_t> & out_dst_indices) {
    return std::visit(
            [src_idx, &out_dst_indices](auto const & m) -> bool {
                using T = std::decay_t<decltype(m)>;
                if constexpr (std::is_same_v<T, AffineBijection1To1> ||
                              std::is_same_v<T, BitmaskSurvivor1To1>) {
                    out_dst_indices.clear();
                    if (auto const dst = m.mapSrcToDst(src_idx)) {
                        out_dst_indices.push_back(*dst);
                    }
                    return true;
                } else if constexpr (std::is_same_v<T, PiecewiseRunMap>) {
                    m.mapSrcToDst(src_idx, out_dst_indices);
                    return true;
                } else {
                    out_dst_indices.clear();
                    return false;
                }
            },
            mapping);
}

// =============================================================================
// SortedSpliceReceipt & Flat-Index Mapping Composition
// =============================================================================

MappingDescriptor SortedSpliceReceipt::toMappingDescriptor() const {
    if (!changed) {
        return AffineBijection1To1{.element_count = n_before, .src_offset = 0};
    }
    std::size_t const clamped_pos = std::min(splice_pos, n_before);
    std::size_t const clamped_removed = std::min(removed_in, n_before - clamped_pos);
    if (clamped_removed == 1U && inserted_out == 1U) {
        return AffineBijection1To1{.element_count = n_before, .src_offset = 0};
    }

    std::vector<ContiguousIndexRun> runs;
    runs.reserve(2U);
    if (clamped_pos > 0U) {
        runs.push_back(ContiguousIndexRun{
                .dst_start = 0U,
                .src_start = 0U,
                .count = clamped_pos});
    }
    std::size_t const suffix_src = clamped_pos + clamped_removed;
    if (suffix_src < n_before) {
        runs.push_back(ContiguousIndexRun{
                .dst_start = clamped_pos + inserted_out,
                .src_start = suffix_src,
                .count = n_before - suffix_src});
    }

    std::vector<SparseIndexOutlier> outliers;
    if (clamped_removed > 0U && inserted_out > 0U) {
        outliers.reserve(clamped_removed * inserted_out);
        for (std::size_t d_off = 0U; d_off < inserted_out; ++d_off) {
            for (std::size_t s_off = 0U; s_off < clamped_removed; ++s_off) {
                outliers.push_back(SparseIndexOutlier{
                        .dst_idx = clamped_pos + d_off,
                        .src_idx = clamped_pos + s_off});
            }
        }
    }

    return PiecewiseRunMap(std::move(runs), std::move(outliers));
}

namespace {

void extractRunsAndOutliers(
        MappingDescriptor const & mapping,
        std::vector<ContiguousIndexRun> & out_runs,
        std::vector<SparseIndexOutlier> & out_outliers) {
    out_runs.clear();
    out_outliers.clear();

    if (auto const * aff = std::get_if<AffineBijection1To1>(&mapping)) {
        if (aff->element_count == 0U) {
            return;
        }
        if (aff->src_offset >= 0) {
            out_runs.push_back(ContiguousIndexRun{
                    .dst_start = 0U,
                    .src_start = static_cast<std::size_t>(aff->src_offset),
                    .count = aff->element_count});
        } else {
            std::size_t const mag = 0U - static_cast<std::size_t>(aff->src_offset);
            if (aff->element_count > mag) {
                out_runs.push_back(ContiguousIndexRun{
                        .dst_start = mag,
                        .src_start = 0U,
                        .count = aff->element_count - mag});
            }
        }
        return;
    }

    if (auto const * bm = std::get_if<BitmaskSurvivor1To1>(&mapping)) {
        std::size_t const total = bm->sourceCount();
        auto const words = bm->words();
        std::size_t dst_cursor = 0U;
        std::size_t src_pos = 0U;
        while (src_pos < total) {
            std::size_t const word_idx = src_pos >> 6U;
            if (word_idx >= words.size()) {
                break;
            }
            unsigned const bit_off = static_cast<unsigned>(src_pos & 63U);
            std::uint64_t const shifted = words[word_idx] >> bit_off;
            if (shifted == 0ULL) {
                src_pos = (word_idx + 1U) << 6U;
                continue;
            }
            if ((shifted & 1ULL) == 0ULL) {
                src_pos += static_cast<std::size_t>(std::countr_zero(shifted));
                continue;
            }
            // Start of a contiguous 1-bit run at src_pos
            std::size_t const run_start = src_pos;
            while (src_pos < total) {
                std::size_t const wi = src_pos >> 6U;
                if (wi >= words.size()) {
                    break;
                }
                unsigned const bo = static_cast<unsigned>(src_pos & 63U);
                std::uint64_t const sh = words[wi] >> bo;
                unsigned const ones = static_cast<unsigned>(std::countr_one(sh));
                if (ones == 0U) {
                    break;
                }
                std::size_t const max_in_word = std::min<std::size_t>(64U - bo, total - src_pos);
                std::size_t const step = std::min<std::size_t>(ones, max_in_word);
                src_pos += step;
                if (step < max_in_word) {
                    break;
                }
            }
            std::size_t const run_len = src_pos - run_start;
            if (run_len > 0U) {
                out_runs.push_back(ContiguousIndexRun{
                        .dst_start = dst_cursor,
                        .src_start = run_start,
                        .count = run_len});
                dst_cursor += run_len;
            }
        }
        return;
    }

    if (auto const * pm = std::get_if<PiecewiseRunMap>(&mapping)) {
        out_runs.assign(pm->runs().begin(), pm->runs().end());
        out_outliers.assign(pm->outliers().begin(), pm->outliers().end());
    }
}

void coalesceAbuttingRuns(std::vector<ContiguousIndexRun> & runs) {
    if (runs.size() <= 1U) {
        return;
    }
    std::ranges::sort(runs, [](ContiguousIndexRun const & a, ContiguousIndexRun const & b) {
        if (a.dst_start != b.dst_start) {
            return a.dst_start < b.dst_start;
        }
        if (a.src_start != b.src_start) {
            return a.src_start < b.src_start;
        }
        return a.count < b.count;
    });
    std::size_t write = 0U;
    for (std::size_t read = 1U; read < runs.size(); ++read) {
        ContiguousIndexRun & prev = runs[write];
        ContiguousIndexRun const & curr = runs[read];
        if (prev.dst_start + prev.count == curr.dst_start &&
            prev.src_start + prev.count == curr.src_start) {
            prev.count += curr.count;
        } else if (prev != curr) {
            ++write;
            runs[write] = curr;
        }
    }
    runs.resize(write + 1U);
}

}// namespace

MappingDescriptor composeFlatIndexMappings(
        MappingDescriptor const & first,
        MappingDescriptor const & second) {
    auto const * a1 = std::get_if<AffineBijection1To1>(&first);
    auto const * a2 = std::get_if<AffineBijection1To1>(&second);

    if (std::holds_alternative<TimeGroupedMapping>(first) ||
        std::holds_alternative<TimeGroupedMapping>(second)) {
        if (a1 != nullptr && a1->src_offset == 0) {
            if (auto const * tg2 = std::get_if<TimeGroupedMapping>(&second)) {
                return *tg2;
            }
        }
        if (a2 != nullptr && a2->src_offset == 0) {
            if (auto const * tg1 = std::get_if<TimeGroupedMapping>(&first);
                tg1 != nullptr && !tg1->retained_src_frame_rle.empty()) {
                std::size_t total_frames = 0U;
                for (auto const & run: tg1->retained_src_frame_rle) {
                    total_frames += static_cast<std::size_t>(run.frame_run_length);
                }
                if (total_frames == a2->element_count) {
                    return *tg1;
                }
            }
        }
        return TimeGroupedMapping{.kind = TimeGroupKind::AllToOneByTime};
    }

    if (a1 != nullptr && a2 != nullptr) {
        if (a2->element_count == 0U || a1->element_count == 0U) {
            return AffineBijection1To1{.element_count = 0U, .src_offset = 0};
        }
        if (a2->src_offset >= 0 &&
            static_cast<std::size_t>(a2->src_offset) + a2->element_count <= a1->element_count) {
            return AffineBijection1To1{
                    .element_count = a2->element_count,
                    .src_offset = a1->src_offset + a2->src_offset};
        }
    }
    if (auto const * bm1 = std::get_if<BitmaskSurvivor1To1>(&first)) {
        if (auto const * bm2 = std::get_if<BitmaskSurvivor1To1>(&second)) {
            if (bm2->sourceCount() != bm1->survivorCount()) {
                return TimeGroupedMapping{.kind = TimeGroupKind::AllToOneByTime};
            }
            std::vector<std::size_t> composed_survivors;
            composed_survivors.reserve(bm2->survivorCount());
            for (std::size_t dst_idx = 0U; dst_idx < bm2->survivorCount(); ++dst_idx) {
                if (auto const mid_idx = bm2->mapDstToSrc(dst_idx)) {
                    if (auto const src_idx = bm1->mapDstToSrc(*mid_idx)) {
                        composed_survivors.push_back(*src_idx);
                    }
                }
            }
            return BitmaskSurvivor1To1::fromSurvivorIndices(bm1->sourceCount(), composed_survivors);
        }
    }
    if (a2 != nullptr && a2->src_offset == 0) {
        if (auto const * bm1 = std::get_if<BitmaskSurvivor1To1>(&first);
            bm1 != nullptr && bm1->survivorCount() == a2->element_count) {
            return *bm1;
        }
        if (auto const * pm1 = std::get_if<PiecewiseRunMap>(&first)) {
            bool all_in_range = true;
            for (ContiguousIndexRun const & r: pm1->runs()) {
                if (r.dst_start + r.count > a2->element_count) {
                    all_in_range = false;
                    break;
                }
            }
            if (all_in_range) {
                for (SparseIndexOutlier const & o: pm1->outliers()) {
                    if (o.dst_idx >= a2->element_count) {
                        all_in_range = false;
                        break;
                    }
                }
            }
            if (all_in_range) {
                return *pm1;
            }
        }
    }
    if (a1 != nullptr && a1->src_offset == 0) {
        if (auto const * bm2 = std::get_if<BitmaskSurvivor1To1>(&second);
            bm2 != nullptr && bm2->sourceCount() == a1->element_count) {
            return *bm2;
        }
    }

    std::vector<ContiguousIndexRun> runs1;
    std::vector<SparseIndexOutlier> outliers1;
    std::vector<ContiguousIndexRun> runs2;
    std::vector<SparseIndexOutlier> outliers2;
    extractRunsAndOutliers(first, runs1, outliers1);
    extractRunsAndOutliers(second, runs2, outliers2);

    std::vector<ContiguousIndexRun> composed_runs;
    if (!runs1.empty() && !runs2.empty()) {
        // Compute max dst end prefix over runs1 (which is sorted by dst_start)
        std::vector<std::size_t> r1_max_end(runs1.size(), 0U);
        std::size_t running_max = 0U;
        for (std::size_t i = 0U; i < runs1.size(); ++i) {
            running_max = std::max(running_max, runs1[i].dst_start + runs1[i].count);
            r1_max_end[i] = running_max;
        }

        for (ContiguousIndexRun const & r2: runs2) {
            std::size_t const r2_mid_lo = r2.src_start;
            std::size_t const r2_mid_hi = r2.src_start + r2.count;
            auto const upper_it = std::ranges::lower_bound(
                    runs1, r2_mid_hi, std::less<>{}, &ContiguousIndexRun::dst_start);
            auto const end_idx = static_cast<std::size_t>(std::distance(runs1.begin(), upper_it));
            if (end_idx == 0U) {
                continue;
            }
            auto const low_it = std::ranges::upper_bound(
                    r1_max_end.begin(),
                    r1_max_end.begin() + static_cast<std::ptrdiff_t>(end_idx),
                    r2_mid_lo);
            auto const start_idx =
                    static_cast<std::size_t>(std::distance(r1_max_end.begin(), low_it));
            for (std::size_t i = start_idx; i < end_idx; ++i) {
                ContiguousIndexRun const & r1 = runs1[i];
                std::size_t const mid_lo = std::max(r1.dst_start, r2_mid_lo);
                std::size_t const mid_hi = std::min(r1.dst_start + r1.count, r2_mid_hi);
                if (mid_lo < mid_hi) {
                    composed_runs.push_back(ContiguousIndexRun{
                            .dst_start = r2.dst_start + (mid_lo - r2.src_start),
                            .src_start = r1.src_start + (mid_lo - r1.dst_start),
                            .count = mid_hi - mid_lo});
                }
            }
        }
        coalesceAbuttingRuns(composed_runs);
    }

    std::vector<SparseIndexOutlier> composed_outliers;
    std::vector<std::size_t> scratch;
    for (SparseIndexOutlier const & o1: outliers1) {
        if (tryMapSrcToDstIndices(second, o1.dst_idx, scratch)) {
            for (std::size_t const d: scratch) {
                composed_outliers.push_back(SparseIndexOutlier{.dst_idx = d, .src_idx = o1.src_idx});
            }
        }
    }
    for (SparseIndexOutlier const & o2: outliers2) {
        if (tryMapDstToSrcIndices(first, o2.src_idx, scratch)) {
            for (std::size_t const s: scratch) {
                composed_outliers.push_back(SparseIndexOutlier{.dst_idx = o2.dst_idx, .src_idx = s});
            }
        }
    }

    if (composed_outliers.empty() && composed_runs.size() == 1U &&
        composed_runs[0].dst_start == 0U) {
        return AffineBijection1To1{
                .element_count = composed_runs[0].count,
                .src_offset = static_cast<std::ptrdiff_t>(composed_runs[0].src_start)};
    }

    return PiecewiseRunMap(std::move(composed_runs), std::move(composed_outliers));
}

PiecewiseRunMap PiecewiseRunMap::fromIndexPairs(
        std::span<std::pair<std::size_t, std::size_t> const> const dst_src_pairs) {
    if (dst_src_pairs.empty()) {
        return {};
    }

    std::vector<std::pair<std::size_t, std::size_t>> sorted(
            dst_src_pairs.begin(), dst_src_pairs.end());
    std::ranges::sort(sorted);
    sorted.erase(std::ranges::unique(sorted).begin(), sorted.end());

    std::vector<std::pair<std::size_t, std::size_t>> single_dst_pairs;
    std::vector<SparseIndexOutlier> outliers;
    single_dst_pairs.reserve(sorted.size());

    std::size_t i = 0U;
    while (i < sorted.size()) {
        std::size_t j = i + 1U;
        while (j < sorted.size() && sorted[j].first == sorted[i].first) {
            ++j;
        }
        if (j - i == 1U) {
            single_dst_pairs.push_back(sorted[i]);
        } else {
            for (std::size_t k = i; k < j; ++k) {
                outliers.push_back(SparseIndexOutlier{
                        .dst_idx = sorted[k].first,
                        .src_idx = sorted[k].second});
            }
        }
        i = j;
    }

    std::vector<ContiguousIndexRun> runs;
    std::size_t cursor = 0U;
    while (cursor < single_dst_pairs.size()) {
        std::size_t const run_dst = single_dst_pairs[cursor].first;
        std::size_t const run_src = single_dst_pairs[cursor].second;
        std::size_t count = 1U;
        while (cursor + count < single_dst_pairs.size() &&
               single_dst_pairs[cursor + count].first == run_dst + count &&
               single_dst_pairs[cursor + count].second == run_src + count) {
            ++count;
        }
        runs.push_back(ContiguousIndexRun{
                .dst_start = run_dst,
                .src_start = run_src,
                .count = count});
        cursor += count;
    }

    return PiecewiseRunMap(std::move(runs), std::move(outliers));
}

TransferReceipt TransferReceipt::fromSortedInsertCuts(
        std::size_t const src_count_before,
        std::span<std::size_t const> const erased_src_indices,
        std::size_t const dst_count_before,
        std::span<std::size_t const> const dst_insert_cuts,
        std::span<std::size_t const> const src_idx_by_cut) {
    assert(erased_src_indices.size() == dst_insert_cuts.size());
    assert(dst_insert_cuts.size() == src_idx_by_cut.size());

    std::size_t const moved_count = dst_insert_cuts.size();
    if (moved_count == 0U) {
        return {};
    }

    std::vector<std::pair<std::size_t, std::size_t>> moved_pairs;
    moved_pairs.reserve(moved_count);

    std::vector<ContiguousIndexRun> retained_runs;
    retained_runs.reserve(moved_count + 1U);

    std::size_t prev_cut = 0U;
    for (std::size_t m = 0U; m < moved_count; ++m) {
        std::size_t const cut = dst_insert_cuts[m];
        assert(cut >= prev_cut && "TransferReceipt::fromSortedInsertCuts: cuts must be non-decreasing");
        assert(cut <= dst_count_before && "TransferReceipt::fromSortedInsertCuts: cut out of bounds");
        assert(src_idx_by_cut[m] < src_count_before &&
               "TransferReceipt::fromSortedInsertCuts: src_idx out of bounds");

        if (cut > prev_cut) {
            retained_runs.push_back(ContiguousIndexRun{
                    .dst_start = prev_cut + m,
                    .src_start = prev_cut,
                    .count = cut - prev_cut});
            prev_cut = cut;
        }
        moved_pairs.emplace_back(cut + m, src_idx_by_cut[m]);
    }

    if (dst_count_before > prev_cut) {
        retained_runs.push_back(ContiguousIndexRun{
                .dst_start = prev_cut + moved_count,
                .src_start = prev_cut,
                .count = dst_count_before - prev_cut});
    }

    return TransferReceipt{
            .moved_count = moved_count,
            .src_survivors = BitmaskSurvivor1To1::fromErasedIndices(
                    src_count_before, erased_src_indices),
            .dst_from_src = PiecewiseRunMap::fromIndexPairs(moved_pairs),
            .dst_retained = PiecewiseRunMap(std::move(retained_runs))};
}

PiecewiseRunMap CopyReceipt::toSelfCopyRunMap() const {
    std::vector<ContiguousIndexRun> runs;
    runs.reserve(dst_from_src.runCount() + dst_retained_or_absorbed.runCount());
    auto const r0 = dst_from_src.runs();
    auto const r1 = dst_retained_or_absorbed.runs();
    runs.insert(runs.end(), r0.begin(), r0.end());
    runs.insert(runs.end(), r1.begin(), r1.end());

    std::vector<SparseIndexOutlier> outliers;
    outliers.reserve(dst_from_src.outlierCount() + dst_retained_or_absorbed.outlierCount());
    auto const o0 = dst_from_src.outliers();
    auto const o1 = dst_retained_or_absorbed.outliers();
    outliers.insert(outliers.end(), o0.begin(), o0.end());
    outliers.insert(outliers.end(), o1.begin(), o1.end());

    return PiecewiseRunMap(std::move(runs), std::move(outliers));
}

PiecewiseRunMap CopyReceipt::retainedRunsFromSortedInsertCuts(
        std::size_t const dst_count_before,
        std::span<std::size_t const> const dst_insert_cuts) {
    std::size_t const insert_count = dst_insert_cuts.size();
    if (dst_count_before == 0U) {
        return {};
    }
    if (insert_count == 0U) {
        return PiecewiseRunMap(
                {ContiguousIndexRun{.dst_start = 0U, .src_start = 0U, .count = dst_count_before}});
    }

    std::vector<ContiguousIndexRun> retained_runs;
    retained_runs.reserve(insert_count + 1U);
    std::size_t prev_cut = 0U;
    for (std::size_t m = 0U; m < insert_count; ++m) {
        std::size_t const cut = dst_insert_cuts[m];
        assert(cut >= prev_cut &&
               "CopyReceipt::retainedRunsFromSortedInsertCuts: cuts must be non-decreasing");
        assert(cut <= dst_count_before &&
               "CopyReceipt::retainedRunsFromSortedInsertCuts: cut out of bounds");
        if (cut > prev_cut) {
            retained_runs.push_back(ContiguousIndexRun{
                    .dst_start = prev_cut + m,
                    .src_start = prev_cut,
                    .count = cut - prev_cut});
            prev_cut = cut;
        }
    }
    if (dst_count_before > prev_cut) {
        retained_runs.push_back(ContiguousIndexRun{
                .dst_start = prev_cut + insert_count,
                .src_start = prev_cut,
                .count = dst_count_before - prev_cut});
    }
    return PiecewiseRunMap(std::move(retained_runs));
}

CopyReceipt CopyReceipt::fromSortedInsertCuts(
        std::size_t const dst_count_before,
        std::span<std::size_t const> const dst_insert_cuts,
        std::span<std::size_t const> const src_idx_by_cut) {
    assert(dst_insert_cuts.size() == src_idx_by_cut.size());
    std::size_t const copied_count = dst_insert_cuts.size();
    if (copied_count == 0U) {
        return {};
    }

    std::vector<std::pair<std::size_t, std::size_t>> copied_pairs;
    copied_pairs.reserve(copied_count);
    for (std::size_t m = 0U; m < copied_count; ++m) {
        copied_pairs.emplace_back(dst_insert_cuts[m] + m, src_idx_by_cut[m]);
    }

    return CopyReceipt{
            .copied_count = copied_count,
            .dst_from_src = PiecewiseRunMap::fromIndexPairs(copied_pairs),
            .dst_retained_or_absorbed =
                    retainedRunsFromSortedInsertCuts(dst_count_before, dst_insert_cuts)};
}

}// namespace Neuralyzer::Entity::Lineage
