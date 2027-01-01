/**
 * @file TensorMethodTable.cpp
 * @brief Declarative DataObjectMethodTable<TensorData> bindings (Ordinal, Interval, TimeFrameIndex, LazyColumn)
 */
#include "oracle_v2/DataObjectMethodTable.hpp"

#include "DataManager.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/StochasticDataBuilders.hpp"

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

struct TensorMethodCatalog {
    static constexpr std::string_view kType =
            Neuralyzer::TypeTraits::containerToString<TensorData>();

    [[nodiscard]] static std::vector<float> nextRowVector(
            std::size_t cols,
            MethodFuzzSession & session) {
        return TestStochastic::makeSerialFloatVector(cols, session.next_payload_serial++);
    }

    static MethodInvocationOutcome invokeShapeRowAndElementQueries(
            MethodFuzzSession & /*session*/,
            std::string const & /*key*/,
            TensorData & primary,
            std::mt19937_64 & rng) {
        std::size_t const r_cnt = primary.numRows();
        std::size_t const c_cnt = primary.numColumns();
        (void) primary.dimensions();
        (void) primary.ndim();
        (void) primary.shape();
        (void) primary.rows();
        (void) primary.rowType();
        (void) primary.isContiguous();
        (void) primary.isEmpty();
        (void) primary.isStorageShared();
        (void) primary.version();

        if (r_cnt > 0U && c_cnt > 0U) {
            std::size_t const r = TestStochastic::randomIndex(rng, r_cnt);
            std::size_t const c = TestStochastic::randomIndex(rng, c_cnt);
            std::array<std::size_t, 2> const idx{r, c};
            (void) primary.at(idx);
            (void) primary.row(r);
            (void) primary.getColumn(c);
            if (primary.hasNamedColumns() && !primary.columnNames().empty()) {
                (void) primary.getColumn(primary.columnNames()[c]);
            }
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = ContractTargetScope::readOnly(),
                .type_name = kType,
                .method_name = "dimensions_at_row_and_getColumn"};
    }

    static MethodInvocationOutcome invokeMaterializeAndBackendViews(
            MethodFuzzSession & /*session*/,
            std::string const & /*key*/,
            TensorData & primary,
            std::mt19937_64 & /*rng*/) {
        auto const flat = primary.materializeFlat();
        if (flat.size() != primary.numRows() * primary.numColumns()) {
            throw std::logic_error("TensorData::materializeFlat size mismatch");
        }
        if (primary.isContiguous()) {
            (void) primary.flatData();
        }
        TensorData materialized = primary.materialize();
        TensorData const arma_copy = primary.toArmadillo();
        (void) arma_copy.asArmadilloMatrix();
        if (materialized.numRows() > 0U && materialized.numColumns() > 0U) {
            std::vector<float> const replacement(materialized.numColumns(), 42.0f);
            materialized.setRow(0U, replacement);
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::IdentityInvariant,
                .scope = ContractTargetScope::readOnly(),
                .type_name = kType,
                .method_name = "materialize_materializeFlat_and_toArmadillo"};
    }

    static MethodInvocationOutcome invokeSetRow(
            MethodFuzzSession & session,
            std::string const & key,
            TensorData & primary,
            std::mt19937_64 & rng) {
        std::string target_key = key;
        TensorData * target = &primary;
        if (target_key == "ten_lazy" || target->numRows() == 0U) {
            target_key = "ten_ord";
            target = session.dm->getData<TensorData>(target_key).get();
        }
        std::size_t const r = TestStochastic::randomIndex(rng, target->numRows());
        auto const row_vals = nextRowVector(target->numColumns(), session);
        target->setRow(r, row_vals);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::InPlaceValueMutation,
                .scope = ContractTargetScope::forTarget(target_key, {}, /*require_ver_inc=*/true),
                .type_name = kType,
                .method_name = "setRow"};
    }

    static MethodInvocationOutcome invokeSetColumnNames(
            MethodFuzzSession & session,
            std::string const & key,
            TensorData & primary,
            std::mt19937_64 & /*rng*/) {
        std::size_t const cols = primary.numColumns();
        std::vector<std::string> names;
        names.reserve(cols);
        std::uint64_t const tag = session.next_payload_serial++;
        for (std::size_t c = 0; c < cols; ++c) {
            names.push_back("c" + std::to_string(c) + "_" + std::to_string(tag & 7ULL));
        }
        primary.setColumnNames(std::move(names));

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::InPlaceValueMutation,
                .scope = ContractTargetScope::forTarget(key, {}, /*require_ver_inc=*/true),
                .type_name = kType,
                .method_name = "setColumnNames"};
    }

    static MethodInvocationOutcome invokeLazyAppendOrRemoveColumn(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            TensorData & /*primary*/,
            std::mt19937_64 & rng) {
        std::string const target_key = "ten_lazy";
        auto lazy_tensor = session.dm->getData<TensorData>(target_key);
        std::size_t const n_rows = lazy_tensor->numRows();
        if (lazy_tensor->numColumns() <= 1U ||
            (lazy_tensor->numColumns() < 5U && (rng() & 1ULL) != 0ULL)) {
            std::uint64_t const serial = session.next_payload_serial++;
            std::string col_name = "lc_" + std::to_string(serial);
            (void) lazy_tensor->appendColumn(std::move(col_name), [n_rows, serial]() {
                return std::vector<float>(n_rows, static_cast<float>(serial % 11ULL));
            });
        } else {
            lazy_tensor->removeColumn(
                    TestStochastic::randomIndex(rng, lazy_tensor->numColumns()));
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::InPlaceValueMutation,
                .scope = ContractTargetScope::forTarget(target_key, {}, /*require_ver_inc=*/true),
                .type_name = kType,
                .method_name = "appendColumn_or_removeColumn"};
    }

    static MethodInvocationOutcome invokeAppendOrInsertRow(
            MethodFuzzSession & session,
            std::string const & key,
            TensorData & primary,
            std::mt19937_64 & rng) {
        std::string target_key = key;
        TensorData * target = &primary;
        if (target_key == "ten_lazy" || target->rowType() == RowType::TimeFrameIndex) {
            static constexpr std::array<char const *, 3> kMutableRowKeys = {
                    "ten_ord", "ten_iv", "ten_eid"};
            target_key = kMutableRowKeys[TestStochastic::randomIndex(rng, kMutableRowKeys.size())];
            target = session.dm->getData<TensorData>(target_key).get();
        }

        if (target_key == "ten_ord" && target->numRows() > 16U) {
            std::vector<float> const compact =
                    nextRowVector(4U * target->numColumns(), session);
            target->setData(compact, {4U, target->numColumns()});
            return MethodInvocationOutcome{
                    .effective_contract = IdentityContract::CoalesceOrBranch,
                    .scope = ContractTargetScope::forTarget(target_key),
                    .type_name = kType,
                    .method_name = "setData"};
        }

        auto const row_vals = nextRowVector(target->numColumns(), session);
        if (target->rowType() == RowType::Interval) {
            TimeFrameInterval const iv = TestStochastic::randomShortInterval(rng);
            if ((rng() & 1ULL) != 0ULL) {
                target->appendRow(row_vals, iv);
            } else {
                std::size_t const pos =
                        TestStochastic::randomIndex(rng, target->numRows() + 1U);
                target->insertRow(pos, row_vals, iv);
            }
        } else if (target->rowType() == RowType::EntityId) {
            // Pick a live foreign-key EntityId (or synthetic foreign-key handle) without minting
            auto const & live_ids = session.current_snapshot.sorted_owning_container_live_ids;
            EntityId const fk_id = !live_ids.empty()
                                           ? live_ids[TestStochastic::randomIndex(rng, live_ids.size())]
                                           : EntityId{1ULL + (rng() % 32ULL)};
            if ((rng() & 1ULL) != 0ULL) {
                target->appendRow(row_vals, fk_id);
            } else {
                std::size_t const pos =
                        TestStochastic::randomIndex(rng, target->numRows() + 1U);
                target->insertRow(pos, row_vals, fk_id);
            }
        } else {
            if ((rng() & 1ULL) != 0ULL) {
                target->appendRow(row_vals);
            } else {
                std::size_t const pos =
                        TestStochastic::randomIndex(rng, target->numRows() + 1U);
                target->insertRow(pos, row_vals);
            }
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = ContractTargetScope::forTarget(target_key),
                .type_name = kType,
                .method_name = "appendRow_or_insertRow"};
    }

    static MethodInvocationOutcome invokeUpsertRows(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            TensorData & /*primary*/,
            std::mt19937_64 & rng) {
        std::string const target_key = "ten_time";
        auto target = session.dm->getData<TensorData>(target_key);
        std::size_t const cols = target->numColumns();
        std::size_t const k = 1U + TestStochastic::randomIndex(rng, 2U);
        std::vector<std::pair<int, std::vector<float>>> frame_rows;
        frame_rows.reserve(k);
        for (std::size_t i = 0; i < k; ++i) {
            int const frame = static_cast<int>(TestStochastic::randomInt64(rng, 0, 15));
            frame_rows.emplace_back(frame, nextRowVector(cols, session));
        }
        target->upsertRows(frame_rows, session.primary_clock);

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::PureMint,
                .scope = ContractTargetScope::forTarget(target_key),
                .type_name = kType,
                .method_name = "upsertRows"};
    }

    static MethodInvocationOutcome invokeSetData(
            MethodFuzzSession & session,
            std::string const & /*key*/,
            TensorData & /*primary*/,
            std::mt19937_64 & rng) {
        std::string const target_key = "ten_ord";
        auto target = session.dm->getData<TensorData>(target_key);
        std::size_t const new_rows = 2U + TestStochastic::randomIndex(rng, 5U);
        std::size_t const new_cols = 2U + TestStochastic::randomIndex(rng, 2U);
        std::vector<float> flat = nextRowVector(new_rows * new_cols, session);
        if ((rng() & 1ULL) != 0ULL) {
            target->setData(flat, {new_rows, new_cols});
        } else {
            target->setData(std::move(flat), {new_rows, new_cols});
        }

        return MethodInvocationOutcome{
                .effective_contract = IdentityContract::CoalesceOrBranch,
                .scope = ContractTargetScope::forTarget(target_key),
                .type_name = kType,
                .method_name = "setData"};
    }

    static constexpr std::array<DataObjectMethodEntry<TensorData>, 8> kEntries = {{
            {.type_name = kType, .method_name = "dimensions_at_row_and_getColumn", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeShapeRowAndElementQueries},
            {.type_name = kType, .method_name = "materialize_materializeFlat_and_toArmadillo", .declared_contract = IdentityContract::IdentityInvariant, .invoke = &invokeMaterializeAndBackendViews},
            {.type_name = kType, .method_name = "setRow", .declared_contract = IdentityContract::InPlaceValueMutation, .invoke = &invokeSetRow},
            {.type_name = kType, .method_name = "setColumnNames", .declared_contract = IdentityContract::InPlaceValueMutation, .invoke = &invokeSetColumnNames},
            {.type_name = kType, .method_name = "appendColumn_or_removeColumn", .declared_contract = IdentityContract::InPlaceValueMutation, .invoke = &invokeLazyAppendOrRemoveColumn},
            {.type_name = kType, .method_name = "appendRow_or_insertRow", .declared_contract = IdentityContract::PureMint, .invoke = &invokeAppendOrInsertRow},
            {.type_name = kType, .method_name = "upsertRows", .declared_contract = IdentityContract::PureMint, .invoke = &invokeUpsertRows},
            {.type_name = kType, .method_name = "setData", .declared_contract = IdentityContract::CoalesceOrBranch, .invoke = &invokeSetData},
    }};
};

}// namespace

std::span<DataObjectMethodEntry<TensorData> const>
DataObjectMethodTable<TensorData>::entries() noexcept {
    return TensorMethodCatalog::kEntries;
}

}// namespace Neuralyzer::Entity::OracleV2
