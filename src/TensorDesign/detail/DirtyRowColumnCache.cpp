/**
 * @file DirtyRowColumnCache.cpp
 * @brief Implementation of 3-level dirty-row `edit_version` column caching and `rebuildLazy` carryover
 */
#include "TensorDesign/detail/DirtyRowColumnCache.hpp"

#include "Entity/EntityRegistry.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"

#include <rfl/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <limits>
#include <unordered_map>
#include <utility>

namespace Neuralyzer::TensorDesign::detail {

namespace {

float constexpr kQuietNaN = std::numeric_limits<float>::quiet_NaN();

[[nodiscard]] std::vector<VersionedEntityId> snapshotLiveVersions(
        EntityRegistry const & registry,
        std::span<EntityId const> const ids) {
    std::vector<VersionedEntityId> out;
    if (ids.empty()) {
        return out;
    }
    std::vector<std::uint32_t> live_vers(ids.size(), 0U);
    registry.resolveBatchEditVersions(ids, live_vers);
    out.reserve(ids.size());
    for (std::size_t i = 0U; i < ids.size(); ++i) {
        out.push_back(live_vers[i] != 0U
                              ? VersionedEntityId{.id = ids[i], .version = live_vers[i]}
                              : VersionedEntityId{});
    }
    return out;
}

[[nodiscard]] std::string canonicalColumnRecipeSignature(ColumnSpec spec_copy) {
    spec_copy.name.clear();
    return rfl::json::write(spec_copy);
}

struct SidecarRegistry {
    std::mutex mtx;
    std::unordered_map<LazyColumnTensorStorage const *, std::weak_ptr<TableDirtyRowState>> map;
};

[[nodiscard]] SidecarRegistry & sidecarRegistry() {
    static SidecarRegistry instance;
    return instance;
}

void seedFromMaterializedFallback(
        TableDirtyRowState & new_state,
        EntityRegistry const & registry,
        TensorData const & previous_tensor,
        Entity::Lineage::OpNode const & previous_op) {
    if (previous_tensor.rowType() != ::RowType::EntityId || previous_op.steps.empty() ||
        previous_op.steps.front().operation_name != "TensorDesign") {
        return;
    }
    auto const prev_spec = parseDesignSpecJson(previous_op.steps.front().params_json);
    if (!prev_spec.has_value()) {
        return;
    }

    // Verify all slot-0 row-source container/clock edges on previous_op still match live revisions
    for (auto const & edge: previous_op.inputs) {
        if (edge.input_slot_idx == 0U && edge.source.id.isValid() &&
            (!registry.isAlive(edge.source.id) ||
             registry.versionedId(edge.source.id) != edge.source)) {
            return;
        }
    }

    auto const prev_ids = previous_tensor.rows().entityIds();
    std::vector<std::uint32_t> prev_live_versions(prev_ids.size(), 0U);
    registry.resolveBatchEditVersions(prev_ids, prev_live_versions);

    auto const & prev_col_names = previous_tensor.columnNames();
    for (auto const & dst_cache: new_state.column_caches) {
        if (!dst_cache) continue;
        for (std::size_t pc = 0U; pc < prev_spec->columns.size(); ++pc) {
            auto const & pcs = prev_spec->columns[pc];
            if (canonicalColumnRecipeSignature(pcs) != dst_cache->deps().recipe_signature) {
                continue;
            }
            auto const slot_idx = static_cast<std::uint16_t>(pc + 1U);
            bool slot_matches = true;
            for (auto const & edge: previous_op.inputs) {
                if (edge.input_slot_idx == slot_idx && edge.source.id.isValid() &&
                    (!registry.isAlive(edge.source.id) ||
                     registry.versionedId(edge.source.id) != edge.source)) {
                    slot_matches = false;
                    break;
                }
            }
            if (!slot_matches) continue;
            auto const name_it = std::ranges::find(prev_col_names, pcs.name);
            if (name_it == prev_col_names.end()) continue;
            auto const col_pos =
                    static_cast<std::size_t>(std::distance(prev_col_names.begin(), name_it));
            auto const prev_vals = previous_tensor.getColumn(col_pos);
            if (prev_vals.size() != prev_ids.size()) continue;

            dst_cache->seedFromMaterializedColumn(
                    prev_ids,
                    prev_live_versions,
                    prev_vals,
                    snapshotLiveVersions(registry, dst_cache->deps().external_dep_ids));
            break;
        }
    }
}

}// namespace

DirtyRowColumnCache::DirtyRowColumnCache(
        std::shared_ptr<std::vector<EntityId> const> row_entity_ids,
        DirtyRowColumnDeps deps)
    : _row_entity_ids(std::move(row_entity_ids)),
      _deps(std::move(deps)),
      _cached_row_versions(_row_entity_ids ? _row_entity_ids->size() : 0U, 0U),
      _cached_values(_row_entity_ids ? _row_entity_ids->size() : 0U, kQuietNaN) {}

std::vector<float> DirtyRowColumnCache::evaluate(
        EntityRegistry const & registry,
        SubsetRowEvaluatorFn const & evaluator) {
    if (!_row_entity_ids || _row_entity_ids->empty()) {
        return {};
    }
    std::size_t const num_rows = _row_entity_ids->size();
    std::scoped_lock const lock(_mutex);

    auto live_owner_vids = snapshotLiveVersions(registry, _deps.row_owner_ids);
    auto live_external_vids = snapshotLiveVersions(registry, _deps.external_dep_ids);

    // Level 1: O(1) container + clock VersionedEntityId short-circuit
    if (_fully_populated && !_deps.row_owner_ids.empty() &&
        live_owner_vids == _cached_owner_vids && live_external_vids == _cached_external_vids) {
        return _cached_values;
    }

    // Level 2: Single-lock per-row edit_version diff
    std::vector<std::uint32_t> live_row_versions(num_rows, 0U);
    registry.resolveBatchEditVersions(
            *_row_entity_ids, live_row_versions, _deps.expected_single_owner_id);

    bool const external_changed =
            !_has_any_seed || (live_external_vids != _cached_external_vids);
    std::vector<std::size_t> dirty_indices;
    std::vector<EntityId> dirty_ids;

    for (std::size_t r = 0U; r < num_rows; ++r) {
        std::uint32_t const live_ver = live_row_versions[r];
        if (live_ver == 0U) {
            _cached_values[r] = kQuietNaN;
            _cached_row_versions[r] = 0U;
            continue;
        }
        if (!external_changed && _cached_row_versions[r] == live_ver) {
            continue;
        }
        dirty_indices.push_back(r);
        dirty_ids.push_back((*_row_entity_ids)[r]);
    }

    if (!dirty_indices.empty()) {
        bool const is_full_table = (dirty_indices.size() == num_rows);
        auto res = evaluator(dirty_ids, is_full_table);
        if (!res.has_value() || res->size() != dirty_ids.size()) {
            spdlog::warn(
                    "TensorDesign dirty-row column '{}' evaluation failed; returning NaN",
                    _deps.column_name);
            return std::vector<float>(num_rows, kQuietNaN);
        }
        for (std::size_t i = 0U; i < dirty_indices.size(); ++i) {
            std::size_t const r = dirty_indices[i];
            _cached_values[r] = (*res)[i];
            _cached_row_versions[r] = live_row_versions[r];
        }
    }

    _cached_owner_vids = std::move(live_owner_vids);
    _cached_external_vids = std::move(live_external_vids);
    _has_any_seed = true;
    _fully_populated = true;
    return _cached_values;
}

void DirtyRowColumnCache::seedFromPreviousCache(
        DirtyRowColumnCache const & prev_cache,
        std::span<EntityId const> const prev_row_ids,
        EntityRegistry const & registry) {
    if (!_row_entity_ids || prev_row_ids.empty()) {
        return;
    }
    auto live_external_vids = snapshotLiveVersions(registry, _deps.external_dep_ids);

    std::vector<std::uint32_t> prev_versions;
    std::vector<float> prev_values;
    {
        std::scoped_lock const prev_lock(prev_cache._mutex);
        if (!prev_cache._has_any_seed || prev_cache._cached_external_vids != live_external_vids) {
            return;
        }
        prev_versions = prev_cache._cached_row_versions;
        prev_values = prev_cache._cached_values;
    }
    seedFromMaterializedColumn(
            prev_row_ids, prev_versions, prev_values, std::move(live_external_vids));
}

void DirtyRowColumnCache::seedFromMaterializedColumn(
        std::span<EntityId const> const prev_row_ids,
        std::span<std::uint32_t const> const prev_row_versions,
        std::span<float const> const prev_values,
        std::vector<VersionedEntityId> live_external_vids) {
    if (!_row_entity_ids || prev_row_ids.size() != prev_row_versions.size() ||
        prev_row_ids.size() != prev_values.size()) {
        return;
    }
    std::unordered_map<EntityId, std::size_t> prev_index_by_id;
    prev_index_by_id.reserve(prev_row_ids.size());
    for (std::size_t i = 0U; i < prev_row_ids.size(); ++i) {
        if (prev_row_ids[i].isValid() && prev_row_versions[i] > 0U) {
            prev_index_by_id.emplace(prev_row_ids[i], i);
        }
    }
    if (prev_index_by_id.empty()) {
        return;
    }

    std::scoped_lock const lock(_mutex);
    bool seeded_any = false;
    for (std::size_t r = 0U; r < _row_entity_ids->size(); ++r) {
        auto const it = prev_index_by_id.find((*_row_entity_ids)[r]);
        if (it == prev_index_by_id.end()) {
            continue;
        }
        _cached_row_versions[r] = prev_row_versions[it->second];
        _cached_values[r] = prev_values[it->second];
        seeded_any = true;
    }
    if (seeded_any) {
        _cached_external_vids = std::move(live_external_vids);
        _has_any_seed = true;
        _fully_populated = false;
    }
}

void registerTableDirtyRowState(
        LazyColumnTensorStorage const * const storage_key,
        std::shared_ptr<TableDirtyRowState> const & state) {
    if (storage_key == nullptr || !state) {
        return;
    }
    auto & reg = sidecarRegistry();
    std::scoped_lock const lock(reg.mtx);
    reg.map[storage_key] = state;
}

// NOLINTNEXTLINE(bugprone-exception-escape)
void unregisterTableDirtyRowState(LazyColumnTensorStorage const * const storage_key) noexcept {
    if (storage_key == nullptr) {
        return;
    }
    auto & reg = sidecarRegistry();
    std::scoped_lock const lock(reg.mtx);
    reg.map.erase(storage_key);
}

std::shared_ptr<TableDirtyRowState> findTableDirtyRowState(TensorData const & tensor) {
    auto const * lazy = tensor.storage().tryGetAs<LazyColumnTensorStorage>();
    if (lazy == nullptr) {
        return nullptr;
    }
    auto & reg = sidecarRegistry();
    std::scoped_lock const lock(reg.mtx);
    auto const it = reg.map.find(lazy);
    if (it == reg.map.end()) {
        return nullptr;
    }
    return it->second.lock();
}

void seedTableStateFromPrevious(
        TableDirtyRowState & new_state,
        EntityRegistry const & registry,
        TensorData const & previous_tensor,
        Entity::Lineage::OpNode const * const previous_op) {
    if (!new_state.row_entity_ids || new_state.row_entity_ids->empty()) {
        return;
    }
    if (auto const prev_state = findTableDirtyRowState(previous_tensor);
        prev_state && prev_state->row_entity_ids && !prev_state->row_entity_ids->empty()) {
        for (auto const & dst_cache: new_state.column_caches) {
            if (!dst_cache) continue;
            DirtyRowColumnCache const * best_match = nullptr;
            for (auto const & src_cache: prev_state->column_caches) {
                if (!src_cache ||
                    src_cache->deps().recipe_signature != dst_cache->deps().recipe_signature) {
                    continue;
                }
                best_match = src_cache.get();
                if (src_cache->deps().column_name == dst_cache->deps().column_name) {
                    break;
                }
            }
            if (best_match != nullptr) {
                dst_cache->seedFromPreviousCache(
                        *best_match, *prev_state->row_entity_ids, registry);
            }
        }
        return;
    }
    if (previous_op != nullptr) {
        seedFromMaterializedFallback(new_state, registry, previous_tensor, *previous_op);
        return;
    }
    if (previous_tensor.containerId().isValid()) {
        if (auto const found_op =
                    registry.findProducerOp(registry.versionedId(previous_tensor.containerId()))) {
            seedFromMaterializedFallback(new_state, registry, previous_tensor, *found_op);
        }
    }
}

}// namespace Neuralyzer::TensorDesign::detail
