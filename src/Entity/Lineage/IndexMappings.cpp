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

}// namespace Neuralyzer::Entity::Lineage
