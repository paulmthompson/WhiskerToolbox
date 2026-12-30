/**
 * @file CompiledDesignCore.cpp
 * @brief Implementation of `CompiledDesignCore` table compilation, lazy wiring, and materialized evaluation
 */
#include "TensorDesign/detail/CompiledDesignCore.hpp"

#include "DataManager/DataManager.hpp"
#include "DataManager/detail/IPayloadProvider.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "TransformsV2/core/TensorColumnInvalidation.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace Neuralyzer::TensorDesign::detail {

namespace {

using Entity::Lineage::CouplingStencil;
using Entity::Lineage::OpInputEdge;
using Entity::Lineage::OpNode;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;

struct LazyBlockCache {
    std::mutex mtx;
    std::shared_ptr<TensorData> block;
    std::vector<bool> fetched;

    explicit LazyBlockCache(std::size_t const width)
        : fetched(width, false) {}

    void invalidate() {
        std::scoped_lock const lock(mtx);
        block.reset();
        std::ranges::fill(fetched, false);
    }
};

[[nodiscard]] std::expected<void, PipelineError> validateColumnSpecNames(
        std::span<ColumnSpec const> const columns) {
    if (columns.empty()) {
        return makeDesignError(
                PipelineErrorCode::EmptyPipeline, "DesignSpec must define at least one column");
    }
    std::unordered_set<std::string> names;
    for (auto const & c: columns) {
        if (c.name.empty() || !names.insert(c.name).second) {
            return makeDesignError(
                    PipelineErrorCode::ParameterParseError,
                    "Column names must be non-empty and unique",
                    c.name);
        }
    }
    return {};
}

[[nodiscard]] std::expected<void, PipelineError> validateUniqueExpandedNames(
        std::span<CompiledColumn const> const columns) {
    std::unordered_set<std::string> seen;
    for (auto const & col: columns) {
        for (auto const & ename: col.expandedNames()) {
            if (ename.empty() || !seen.insert(ename).second) {
                return makeDesignError(
                        PipelineErrorCode::ParameterParseError,
                        "Duplicate expanded output column name: " + ename,
                        col.name());
            }
        }
    }
    return {};
}

[[nodiscard]] ColumnProviderFn makeLazyBlockSubColumnProvider(
        std::shared_ptr<CompiledDesignCore const> const & core,
        std::size_t const col_idx,
        std::size_t const sub_col_idx,
        std::size_t const num_rows,
        std::shared_ptr<LazyBlockCache> const & cell,
        IPayloadProvider const & payloads) {
    return [core, col_idx, sub_col_idx, num_rows, cell, &payloads]() -> std::vector<float> {
        float constexpr kNaN = std::numeric_limits<float>::quiet_NaN();
        auto const & col = core->columns[col_idx];
        std::shared_ptr<TensorData> blk;
        {
            std::scoped_lock const lock(cell->mtx);
            if (!cell->block || cell->fetched[sub_col_idx]) {
                auto res = col.evaluateBlock(
                        core->row_source, num_rows, payloads, PayloadResolutionMode::LiveLatest);
                if (!res.has_value()) {
                    spdlog::warn("TensorDesign lazy block '{}' failed; returning NaN", col.name());
                    cell->block.reset();
                    std::ranges::fill(cell->fetched, false);
                    return std::vector<float>(num_rows, kNaN);
                }
                cell->block = std::move(*res);
                std::ranges::fill(cell->fetched, false);
            }
            cell->fetched[sub_col_idx] = true;
            blk = cell->block;
        }
        return blk->getColumn(sub_col_idx);
    };
}

[[nodiscard]] ColumnProviderFn makeLazyScalarColumnProvider(
        std::shared_ptr<CompiledDesignCore const> const & core,
        std::size_t const col_idx,
        std::size_t const num_rows,
        IPayloadProvider const & payloads) {
    return [core, col_idx, num_rows, &payloads]() -> std::vector<float> {
        float constexpr kNaN = std::numeric_limits<float>::quiet_NaN();
        auto live_rows = core->row_source.extractRows(payloads, PayloadResolutionMode::LiveLatest);
        if (!live_rows.has_value() || live_rows->num_rows != num_rows) {
            return std::vector<float>(num_rows, kNaN);
        }
        auto const & col = core->columns[col_idx];
        auto res = col.evaluateScalar(
                core->row_source, *live_rows, payloads, PayloadResolutionMode::LiveLatest, nullptr);
        if (!res.has_value() || res->size() != num_rows) {
            spdlog::warn("TensorDesign lazy column '{}' failed; returning NaN", col.name());
            return std::vector<float>(num_rows, kNaN);
        }
        return std::move(*res);
    };
}

[[nodiscard]] ColumnProviderFn makeDirtyRowScalarColumnProvider(
        std::shared_ptr<CompiledDesignCore const> const & core,
        std::size_t const col_idx,
        std::shared_ptr<DirtyRowColumnCache> const & row_cache,
        IPayloadProvider const & payloads,
        EntityRegistry const & registry) {
    return [core, col_idx, row_cache, &payloads, &registry]() -> std::vector<float> {
        return row_cache->evaluate(
                registry,
                [&](std::span<EntityId const> const dirty_ids, bool const is_full_table)
                        -> std::expected<std::vector<float>, PipelineError> {
                    auto const & col = core->columns[col_idx];
                    if (is_full_table) {
                        auto live_rows = core->row_source.extractRows(
                                payloads, PayloadResolutionMode::LiveLatest);
                        if (live_rows.has_value() && live_rows->entity_ids != nullptr &&
                            std::ranges::equal(*live_rows->entity_ids, dirty_ids)) {
                            return col.evaluateScalar(
                                    core->row_source, *live_rows, payloads,
                                    PayloadResolutionMode::LiveLatest, nullptr);
                        }
                    }
                    return col.evaluateScalarSubset(core->row_source, dirty_ids, payloads);
                });
    };
}

}// namespace

std::vector<std::string> CompiledDesignCore::expandedColumnNames() const {
    std::vector<std::string> out;
    for (auto const & col: columns) {
        auto const names = col.expandedNames();
        out.insert(out.end(), names.begin(), names.end());
    }
    return out;
}

std::expected<std::shared_ptr<CompiledDesignCore const>, PipelineError> CompiledDesignCore::compile(
        DesignSpec const & spec,
        IPayloadProvider const & payloads,
        EntityGroupManager const * const groups,
        std::span<OpInputEdge const> const slot_edges) {
    EntityRegistry const * const registry = payloads.entityRegistry();
    if (registry == nullptr) {
        return makeDesignError(
                PipelineErrorCode::MissingInputSource,
                "EntityRegistry is required to compile DesignSpec");
    }
    if (auto ok = validateColumnSpecNames(spec.columns); !ok.has_value()) {
        return std::unexpected(std::move(ok.error()));
    }
    if (auto rs_ok = validateRowSourceSpec(spec.row_source); !rs_ok.has_value()) {
        return std::unexpected(std::move(rs_ok.error()));
    }

    auto core = std::make_shared<CompiledDesignCore>();
    core->design_spec = spec;
    auto & prov = core->provenance;
    CompileSlotResolver resolver{
            .payloads = payloads,
            .registry = *registry,
            .slot_edges = slot_edges,
            .mode = slot_edges.empty() ? PayloadResolutionMode::LiveLatest
                                       : PayloadResolutionMode::PinnedRevision,
            .out_edges = prov.input_edges};

    auto row_bundle = compileRowSource(spec.row_source, groups, resolver);
    if (!row_bundle.has_value()) {
        return std::unexpected(std::move(row_bundle.error()));
    }
    core->row_source = std::move(row_bundle->source);
    prov.row_mapping = std::move(row_bundle->row_mapping);

    bool const single_spec = (spec.columns.size() == 1U);
    core->columns.reserve(spec.columns.size());
    for (std::size_t c = 0U; c < spec.columns.size(); ++c) {
        auto compiled_col = compileOneColumn(
                spec.columns[c], static_cast<std::uint16_t>(c + 1U), single_spec,
                core->row_source, row_bundle->num_rows, resolver);
        if (!compiled_col.has_value()) {
            return std::unexpected(std::move(compiled_col.error()));
        }

        CouplingStencil const col_stencil = Entity::Lineage::composeCouplingStencils(
                row_bundle->row_stencil, compiled_col->stencil);
        prov.composed_stencil = (c == 0U)
                                        ? col_stencil
                                        : Entity::Lineage::unionCouplingStencils(
                                                  prov.composed_stencil, col_stencil);

        std::vector<EntityId> const observed = core->row_source.collectObservedEntities(
                compiled_col->column.externalObservedId());
        for (std::size_t k = 0U; k < compiled_col->column.width(); ++k) {
            prov.per_column_observed_entities.push_back(observed);
        }
        core->columns.push_back(std::move(compiled_col->column));
    }

    if (auto unique_ok = validateUniqueExpandedNames(core->columns); !unique_ok.has_value()) {
        return std::unexpected(std::move(unique_ok.error()));
    }
    return core;
}

std::expected<TensorData, PipelineError> CompiledDesignCore::assembleLazy(
        std::shared_ptr<CompiledDesignCore const> const & core,
        IPayloadProvider const & payloads,
        DataManager * const dm_for_observers,
        TensorData const * const previous_tensor,
        OpNode const * const previous_op) {
    EntityRegistry const * const registry = payloads.entityRegistry();
    if (registry == nullptr) {
        return makeDesignError(
                PipelineErrorCode::MissingInputSource,
                "EntityRegistry unavailable for lazy tensor assembly");
    }

    auto initial_rows = core->row_source.extractRows(payloads, PayloadResolutionMode::LiveLatest);
    if (!initial_rows.has_value()) {
        return std::unexpected(std::move(initial_rows.error()));
    }

    std::size_t const num_rows = initial_rows->num_rows;
    std::vector<ColumnSource> sources;
    std::vector<std::shared_ptr<LazyBlockCache>> block_caches;

    std::shared_ptr<TableDirtyRowState> dirty_table_state;
    if (initial_rows->entity_ids != nullptr) {
        dirty_table_state = std::make_shared<TableDirtyRowState>();
        dirty_table_state->row_entity_ids = initial_rows->entity_ids;
        dirty_table_state->column_caches.reserve(core->columns.size());
    }

    for (std::size_t c = 0U; c < core->columns.size(); ++c) {
        auto const & col = core->columns[c];
        if (col.isBlock()) {
            if (dirty_table_state) {
                dirty_table_state->column_caches.push_back(nullptr);
            }
            auto cell = std::make_shared<LazyBlockCache>(col.width());
            block_caches.push_back(cell);
            auto const names = col.expandedNames();
            for (std::size_t k = 0U; k < col.width(); ++k) {
                sources.push_back(ColumnSource{
                        .name = names[k],
                        .provider = makeLazyBlockSubColumnProvider(core, c, k, num_rows, cell, payloads),
                        .cache = {}});
            }
            continue;
        }

        if (dirty_table_state && col.supportsDirtyRowCache(core->row_source)) {
            auto row_cache = std::make_shared<DirtyRowColumnCache>(
                    initial_rows->entity_ids, col.buildDirtyRowDeps(core->row_source));
            dirty_table_state->column_caches.push_back(row_cache);
            sources.push_back(ColumnSource{
                    .name = col.name(),
                    .provider = makeDirtyRowScalarColumnProvider(core, c, row_cache, payloads, *registry),
                    .cache = {}});
        } else {
            if (dirty_table_state) {
                dirty_table_state->column_caches.push_back(nullptr);
            }
            sources.push_back(ColumnSource{
                    .name = col.name(),
                    .provider = makeLazyScalarColumnProvider(core, c, num_rows, payloads),
                    .cache = {}});
        }
    }

    if (dirty_table_state && previous_tensor != nullptr) {
        seedTableStateFromPrevious(*dirty_table_state, *registry, *previous_tensor, previous_op);
    }

    InvalidationWiringFn base_wiring;
    if (dm_for_observers != nullptr) {
        base_wiring = TensorBuilders::buildInvalidationWiringFnForColumnEntities(
                *dm_for_observers, core->provenance.per_column_observed_entities);
    }
    InvalidationWiringFn wiring;
    if (base_wiring || !block_caches.empty() || dirty_table_state) {
        wiring = [bw = std::move(base_wiring),
                  caches = std::move(block_caches),
                  table_state = std::move(dirty_table_state)](
                         LazyColumnTensorStorage & storage, TensorData & tensor) {
            if (table_state) {
                registerTableDirtyRowState(&storage, table_state);
                if (auto relay = tensor.ensureLazyInvalidationRelay()) {
                    LazyColumnTensorStorage const * const key = &storage;
                    relay->addCleanup([key, table_state]() noexcept {
                        unregisterTableDirtyRowState(key);
                    });
                }
            }
            if (!caches.empty()) {
                static_cast<void>(tensor.addObserver([caches]() {
                    for (auto const & bc: caches) {
                        bc->invalidate();
                    }
                }));
            }
            if (bw) {
                bw(storage, tensor);
            }
        };
    }
    return TensorData::createFromLazyColumns(
            num_rows, std::move(sources), std::move(initial_rows->row_descriptor), wiring);
}

std::expected<std::shared_ptr<TensorData>, PipelineError> CompiledDesignCore::evaluateMaterialized(
        IPayloadProvider const & payloads,
        PayloadResolutionMode const mode) const {
    auto rows = row_source.extractRows(payloads, mode);
    if (!rows.has_value()) {
        return std::unexpected(std::move(rows.error()));
    }

    std::size_t const num_rows = rows->num_rows;
    if (columns.size() == 1U && columns.front().isBlock()) {
        auto const & col0 = columns.front();
        auto blk = col0.evaluateBlock(row_source, num_rows, payloads, mode);
        if (!blk.has_value()) {
            return std::unexpected(std::move(blk.error()));
        }
        std::vector<std::string> names(
                col0.expandedNames().begin(), col0.expandedNames().end());
        if ((*blk)->rows() == rows->row_descriptor && (*blk)->columnNames() == names) {
            return *blk;
        }
        return std::make_shared<TensorData>(TensorData::create2D(
                (*blk)->materializeFlat(), num_rows, col0.width(),
                std::move(rows->row_descriptor), std::move(names)));
    }

    std::size_t total_cols = 0U;
    for (auto const & col: columns) {
        total_cols += col.width();
    }
    std::vector<float> flat_row_major(num_rows * total_cols, 0.0f);
    std::vector<std::string> col_names;
    col_names.reserve(total_cols);
    WindowMemoMap win_cache;

    std::size_t out_c = 0U;
    for (auto const & col: columns) {
        auto const names = col.expandedNames();
        col_names.insert(col_names.end(), names.begin(), names.end());
        if (col.isBlock()) {
            auto blk = col.evaluateBlock(row_source, num_rows, payloads, mode);
            if (!blk.has_value()) {
                return std::unexpected(std::move(blk.error()));
            }
            auto const blk_flat = (*blk)->materializeFlat();
            std::size_t const k = col.width();
            for (std::size_t r = 0U; r < num_rows; ++r) {
                std::copy_n(
                        blk_flat.begin() + static_cast<std::ptrdiff_t>(r * k),
                        k,
                        flat_row_major.begin() + static_cast<std::ptrdiff_t>(r * total_cols + out_c));
            }
            out_c += k;
        } else {
            auto vals = col.evaluateScalar(row_source, *rows, payloads, mode, &win_cache);
            if (!vals.has_value()) {
                return std::unexpected(std::move(vals.error()));
            }
            if (vals->size() != num_rows) {
                return makeDesignError(
                        PipelineErrorCode::ShapeMismatch,
                        "Column output row count mismatch",
                        col.name());
            }
            for (std::size_t r = 0U; r < num_rows; ++r) {
                flat_row_major[r * total_cols + out_c] = (*vals)[r];
            }
            ++out_c;
        }
    }
    return std::make_shared<TensorData>(TensorData::create2D(
            flat_row_major, num_rows, total_cols, std::move(rows->row_descriptor), std::move(col_names)));
}

}// namespace Neuralyzer::TensorDesign::detail
