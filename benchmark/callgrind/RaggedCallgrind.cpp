/**
 * @file RaggedCallgrind.cpp
 * @brief Single-shot deterministic Callgrind benchmarks for RaggedTimeSeries bulk operations.
 *
 * Run under Valgrind Callgrind with:
 *   valgrind --tool=callgrind --collect-atstart=no \
 *            --toggle-collect="bench_ragged_*" --cache-sim=yes \
 *            ./benchmark_callgrind <case>
 *
 * Each entrypoint is marked `noinline` with C-visible linkage so Callgrind's
 * `--toggle-collect` measures ONLY the operation under test (zero setup or
 * teardown instructions) and records exact callee call counts and simulated
 * cache misses.
 */

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Lines/Line_Data.hpp"
#include "RaggedTimeSeries/storage/RaggedStorage.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

template<typename T>
void doNotOptimize(T const & value) {
    asm volatile("" : : "r,m"(value) : "memory");
}

}// namespace

extern "C" {

__attribute__((noinline)) std::size_t bench_ragged_bulk_move_construct(
        std::vector<std::pair<TimeFrameIndex, Line2D>> && raw_lines) {
    LineData const lines(std::move(raw_lines));
    auto const count = lines.getTotalEntryCount();
    doNotOptimize(count);
    return count;
}

__attribute__((noinline)) std::size_t bench_ragged_bulk_transfer(
        LineData & source,
        LineData & target,
        std::unordered_set<EntityId> const & to_move) {
    auto const moved = source.moveByEntityIdsWithReceipt(target, to_move, NotifyObservers::No).moved_count;
    doNotOptimize(moved);
    return moved;
}

__attribute__((noinline)) std::size_t bench_ragged_bulk_remove(
        OwningRaggedStorage<Line2D> & storage,
        std::unordered_set<EntityId> const & to_remove) {
    auto const removed = storage.removeByEntityIds(to_remove);
    doNotOptimize(removed);
    return removed;
}

__attribute__((noinline)) std::size_t bench_ragged_rebuild_entity_ids(LineData & lines) {
    lines.rebuildAllEntityIds();
    auto const count = lines.getTotalEntryCount();
    doNotOptimize(count);
    return count;
}

}// extern "C"

int main(int argc, char ** argv) {
    try {
        if (argc < 2) {
            std::cerr << "Usage: benchmark_callgrind <bulk_move_construct|bulk_transfer|bulk_remove|rebuild_entity_ids>\n";
            return 1;
        }

        std::string_view const mode{argv[1]};
        constexpr std::size_t kPointsPerLine = 100;

        if (mode == "bulk_move_construct") {
            constexpr std::size_t kLines = 500;
            std::vector<std::pair<TimeFrameIndex, Line2D>> raw_lines;
            raw_lines.reserve(kLines);
            for (std::size_t i = 0; i < kLines; ++i) {
                std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
                raw_lines.emplace_back(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)));
            }
            auto const count = bench_ragged_bulk_move_construct(std::move(raw_lines));
            if (count != kLines) {
                return 2;
            }
            return 0;
        }

        if (mode == "bulk_transfer") {
            constexpr std::size_t kTotalLines = 1000;
            constexpr std::size_t kMoveCount = 500;

            EntityRegistry registry;
            LineData source;
            source.setIdentityContext("cg_src_lines", &registry);
            LineData target;
            target.setIdentityContext("cg_dst_lines", &registry);

            for (std::size_t i = 0; i < kTotalLines; ++i) {
                std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
                source.addAtTime(ClockTicks{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)), NotifyObservers::No);
            }

            std::unordered_set<EntityId> to_move;
            to_move.reserve(kMoveCount);
            std::size_t seen = 0;
            for (auto const elem: source.elements()) {
                if (seen++ < kMoveCount) {
                    to_move.insert(elem.id());
                }
            }

            auto const moved = bench_ragged_bulk_transfer(source, target, to_move);
            if (moved != kMoveCount) {
                return 2;
            }
            return 0;
        }

        if (mode == "bulk_remove") {
            constexpr std::size_t kTotalLines = 1000;
            OwningRaggedStorage<Line2D> storage;
            std::unordered_set<EntityId> to_remove;
            to_remove.reserve(kTotalLines / 2);

            for (std::size_t i = 0; i < kTotalLines; ++i) {
                EntityId const eid{static_cast<std::uint64_t>(i + 1)};
                std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
                storage.append(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)), eid);
                if ((i % 2) == 0) {
                    to_remove.insert(eid);
                }
            }

            auto const removed = bench_ragged_bulk_remove(storage, to_remove);
            if (removed != to_remove.size()) {
                return 2;
            }
            return 0;
        }

        if (mode == "rebuild_entity_ids") {
            constexpr std::size_t kLines = 500;
            std::vector<std::pair<TimeFrameIndex, Line2D>> raw_lines;
            raw_lines.reserve(kLines);
            for (std::size_t i = 0; i < kLines; ++i) {
                std::vector<Point2D<float>> pts(kPointsPerLine, Point2D<float>{1.0f, 2.0f});
                raw_lines.emplace_back(TimeFrameIndex{static_cast<std::int64_t>(i)}, Line2D(std::move(pts)));
            }

            LineData lines(std::move(raw_lines));
            EntityRegistry registry;
            lines.setIdentityContext("cg_rebuild_lines", &registry);

            auto const count = bench_ragged_rebuild_entity_ids(lines);
            if (count != kLines) {
                return 2;
            }
            return 0;
        }

        std::cerr << "Unknown benchmark case: " << mode << "\n";
        return 1;
    } catch (std::exception const & e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 3;
    }
}
