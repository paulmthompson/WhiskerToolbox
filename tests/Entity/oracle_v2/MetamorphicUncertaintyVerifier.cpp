/**
 * @file MetamorphicUncertaintyVerifier.cpp
 * @brief Implementation of Laws U1-U4 metamorphic uncertainty verification over CompiledShadowDag.
 */

#include "oracle_v2/MetamorphicUncertaintyVerifier.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "Diagnostics/Consumers/UncertaintyConsumers.hpp"
#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"
#include "Diagnostics/Perturbations/GaussianPerturbation.hpp"
#include "Diagnostics/Propagation/DeltaIntervalPropagator.hpp"
#include "Diagnostics/Propagation/MonteCarloPropagator.hpp"
#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "oracle_v2/ContainerDigest.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <ranges>
#include <sstream>
#include <utility>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

void recordViolation(UncertaintyOracleReport & report, std::string msg) {
    report.ok = false;
    report.violations.push_back(std::move(msg));
}

[[nodiscard]] std::uint64_t digestTensorPtr(std::shared_ptr<TensorData const> const & ptr) {
    if (!ptr) {
        return 0ULL;
    }
    BitDigest64 h;
    h.mixU64(ptr->ndim());
    for (std::size_t const dim: ptr->shape()) {
        h.mixU64(dim);
    }
    auto const & rows = ptr->rows();
    h.mixU64(static_cast<std::uint64_t>(rows.type()));
    std::size_t const n_rows = ptr->numRows();
    if (rows.type() == RowType::TimeFrameIndex) {
        auto const & ts = rows.timeStorage();
        for (std::size_t r = 0U; r < n_rows; ++r) {
            h.mixI64(ts.getTimeFrameIndexAt(r).getValue());
        }
    } else if (rows.type() == RowType::Interval) {
        for (TimeFrameInterval const & iv: rows.intervals()) {
            h.mixI64(iv.start.getValue());
            h.mixI64(iv.end.getValue());
        }
    } else if (rows.type() == RowType::EntityId) {
        for (EntityId const eid: rows.entityIds()) {
            h.mixU64(eid.id);
        }
    }
    if (!ptr->isEmpty()) {
        if (ptr->isContiguous()) {
            for (float const v: ptr->flatData()) {
                h.mixF32Canonical(v);
            }
        } else {
            for (float const v: ptr->materializeFlat()) {
                h.mixF32Canonical(v);
            }
        }
    }
    return h.value();
}

[[nodiscard]] bool floatsAgreeZeroNoise(float const a, float const b) noexcept {
    if (std::isnan(a) && std::isnan(b)) {
        return true;
    }
    if (!std::isfinite(a) || !std::isfinite(b)) {
        return a == b;
    }
    float const scale = std::max({1.0f, std::abs(a), std::abs(b)});
    return std::abs(a - b) <= 1e-5f * scale;
}

void verifyZeroNoiseSummaries(
        Diagnostics::PropagatedUncertainty const & unc,
        bool const expect_bias_available,
        char const * strategy_label,
        UncertaintyOracleReport & report) {
    if (!Diagnostics::isValid(unc)) {
        recordViolation(
                report,
                std::string{"[Law U1] Invalid PropagatedUncertainty variant from "} +
                        strategy_label);
        return;
    }

    std::size_t const n_cols = Diagnostics::numFeatures(unc);
    std::size_t const n_rows = Diagnostics::numRows(unc);
    for (std::size_t c = 0U; c < n_cols; ++c) {
        auto const bounds = Diagnostics::extractBounds(unc, c, 0.95);
        auto const se = Diagnostics::extractStandardError(unc, c);
        auto const bias = Diagnostics::estimateBias(unc, c);

        if (!bounds.has_value() || !se.has_value()) {
            recordViolation(
                    report,
                    std::string{"[Law U1] extractBounds/extractStandardError returned nullopt on "} +
                            strategy_label);
            return;
        }
        if (expect_bias_available != bias.has_value()) {
            recordViolation(
                    report,
                    std::string{"[Law U1] Unexpected estimateBias availability on "} +
                            strategy_label);
            return;
        }

        if (bounds->nominal.size() != n_rows || bounds->lower.size() != n_rows ||
            bounds->upper.size() != n_rows || se->size() != n_rows ||
            (bias.has_value() && bias->size() != n_rows)) {
            recordViolation(
                    report,
                    std::string{"[Law U1] Summary vector length mismatch against n_rows="} +
                            std::to_string(n_rows) + " on " + strategy_label);
            return;
        }

        for (std::size_t r = 0U; r < n_rows; ++r) {
            float const nom = bounds->nominal[r];
            bool const bounds_match =
                    std::isfinite(nom)
                            ? (floatsAgreeZeroNoise(bounds->lower[r], nom) &&
                               floatsAgreeZeroNoise(bounds->upper[r], nom))
                            : (std::isnan(bounds->lower[r]) && std::isnan(bounds->upper[r]));
            if (!bounds_match) {
                std::ostringstream oss;
                oss << "[Law U1] " << strategy_label << " row=" << r << " col=" << c
                    << " zero-noise bounds [" << bounds->lower[r] << ", " << bounds->upper[r]
                    << "] != nominal " << nom;
                recordViolation(report, oss.str());
                return;
            }
            if (std::isfinite(nom) && (!std::isfinite((*se)[r]) || std::abs((*se)[r]) > 1e-5f)) {
                std::ostringstream oss;
                oss << "[Law U1] " << strategy_label << " row=" << r << " col=" << c
                    << " zero-noise SE=" << (*se)[r] << " != 0";
                recordViolation(report, oss.str());
                return;
            }
            if (bias.has_value() && std::isfinite(nom) &&
                (!std::isfinite((*bias)[r]) ||
                 std::abs((*bias)[r]) > 1e-5f * std::max(1.0f, std::abs(nom)))) {
                std::ostringstream oss;
                oss << "[Law U1] " << strategy_label << " row=" << r << " col=" << c
                    << " zero-noise bias=" << (*bias)[r] << " != 0";
                recordViolation(report, oss.str());
                return;
            }
        }
    }
}

[[nodiscard]] std::vector<EntityId> collectSubgraphNamedContainers(
        EntityRegistry const & reg,
        EntityId const target_id,
        std::span<VersionedEntityId const> const matched_roots) {
    std::vector<EntityId> ids;
    auto push_unique = [&](EntityId const cid) {
        if (!cid.isValid() || !reg.isAlive(cid) || reg.containerName(cid).empty()) {
            return;
        }
        if (std::ranges::find(ids, cid) == ids.end()) {
            ids.push_back(cid);
        }
    };

    push_unique(target_id);
    for (VersionedEntityId const r: matched_roots) {
        push_unique(r.id);
    }

    std::vector<VersionedEntityId> queue{VersionedEntityId{.id = target_id, .version = 0U}};
    std::vector<EntityId> visited{target_id};
    while (!queue.empty()) {
        VersionedEntityId const cur = queue.back();
        queue.pop_back();
        auto const op = reg.findProducerOp(cur);
        if (!op.has_value()) {
            continue;
        }
        for (auto const & in_edge: op->inputs) {
            if (in_edge.kind != Entity::Lineage::OpInputKind::DataContainer ||
                !in_edge.source.id.isValid()) {
                continue;
            }
            if (std::ranges::find(visited, in_edge.source.id) == visited.end()) {
                visited.push_back(in_edge.source.id);
                push_unique(in_edge.source.id);
                queue.push_back(in_edge.source);
            }
        }
    }
    return ids;
}

}// namespace

UncertaintyOracleReport auditZeroNoiseUncertaintySummaries(
        Diagnostics::PropagatedUncertainty const & unc,
        bool const expect_bias_available,
        char const * strategy_label) {
    UncertaintyOracleReport report;
    verifyZeroNoiseSummaries(unc, expect_bias_available, strategy_label, report);
    ++report.law_u1_zero_noise_checks;
    return report;
}

std::string UncertaintyOracleReport::formatReport() const {
    std::ostringstream oss;
    oss << "[MetamorphicUncertaintyVerifier] " << (ok ? "OK" : "FAILED")
        << " (U1=" << law_u1_zero_noise_checks
        << ", U2=" << law_u2_rename_bystander_checks
        << ", U3=" << law_u3_delta_mc_convergence_checks
        << ", U4=" << law_u4_non_pointwise_guard_checks << ")";
    if (!violations.empty()) {
        oss << ":\n";
        for (std::size_t i = 0U; i < violations.size(); ++i) {
            oss << "  " << (i + 1U) << ". " << violations[i] << "\n";
        }
    }
    return oss.str();
}

UncertaintyOracleReport verifySubgraphUncertaintyLaws(
        DataManager & dm,
        EntityId const target_container_id,
        std::span<EntityId const> const root_container_ids,
        std::mt19937_64 & rng,
        UncertaintyLawCheckOptions const & options) {
    UncertaintyOracleReport report;
    EntityRegistry * reg = dm.getEntityRegistry();
    if (reg == nullptr) {
        recordViolation(report, "DataManager has null EntityRegistry");
        return report;
    }
    if (!target_container_id.isValid() || root_container_ids.empty()) {
        recordViolation(
                report,
                "verifySubgraphUncertaintyLaws requires valid target_container_id and non-empty root_container_ids");
        return report;
    }

    auto const dag_res = Diagnostics::CompiledShadowDag::compile(
            dm,
            VersionedEntityId{.id = target_container_id, .version = 0U},
            root_container_ids);
    if (!dag_res.has_value()) {
        recordViolation(report, "CompiledShadowDag::compile failed: " + dag_res.error());
        return report;
    }
    Diagnostics::CompiledShadowDag const & dag = dag_res.value();
    bool const has_coupling = dag.hasTemporalOrGlobalCoupling();

    // ========================================================================
    // Law U1: Zero-Noise Identity & Zero EntityRegistry Allocation
    // ========================================================================
    {
        std::size_t const slots_before = reg->slotCount();
        std::size_t const ops_before = reg->opNodeCount();

        Diagnostics::MonteCarloConfig zero_mc;
        zero_mc.target = dag.targetVid();
        zero_mc.num_draws = std::max<std::size_t>(2U, options.zero_noise_draws);
        zero_mc.seed = rng();
        for (VersionedEntityId const r_vid: dag.matchedRootVids()) {
            zero_mc.perturbations.push_back(Diagnostics::RootNoiseSpec{
                    .root_container_id = r_vid.id,
                    .model = Diagnostics::IsotropicGaussianNoise{
                            .sd = 0.0,
                            .shared_offset_sd = 0.0}});
        }

        auto const mc_zero_res = Diagnostics::propagateMonteCarlo(dag, dm, zero_mc);
        if (!mc_zero_res.has_value()) {
            recordViolation(
                    report,
                    "[Law U1] Zero-noise propagateMonteCarlo failed: " + mc_zero_res.error());
            return report;
        }
        verifyZeroNoiseSummaries(
                mc_zero_res->uncertainty,
                /*expect_bias_available=*/true,
                "MonteCarlo(sd=0)",
                report);

        if (!has_coupling) {
            Diagnostics::DeltaIntervalConfig zero_delta;
            zero_delta.target = dag.targetVid();
            zero_delta.confidence_level = 0.95;
            for (VersionedEntityId const r_vid: dag.matchedRootVids()) {
                zero_delta.perturbations.push_back(Diagnostics::DeltaRootSpec{
                        .root_container_id = r_vid.id,
                        .isotropic_sd = 0.0});
            }
            auto const delta_zero_res = Diagnostics::propagateDeltaInterval(dag, dm, zero_delta);
            if (!delta_zero_res.has_value()) {
                recordViolation(
                        report,
                        "[Law U1] Zero-noise propagateDeltaInterval failed: " +
                                delta_zero_res.error());
                return report;
            }
            if (delta_zero_res->evaluation_passes != 0U) {
                recordViolation(
                        report,
                        "[Law U1] Zero-noise propagateDeltaInterval executed non-zero shifted passes");
            }
            verifyZeroNoiseSummaries(
                    delta_zero_res->uncertainty,
                    /*expect_bias_available=*/false,
                    "DeltaInterval(sd=0)",
                    report);
        }

        if (reg->slotCount() != slots_before || reg->opNodeCount() != ops_before) {
            recordViolation(
                    report,
                    "[Law U1] Shadow-DAG replay allocated EntityRegistry slots or committed OpNodes");
        }
        ++report.law_u1_zero_noise_checks;
    }

    // ========================================================================
    // Law U2: RenameData & Bystander-Mutation Invariance
    // ========================================================================
    {
        std::uint64_t const fixed_seed = rng();
        constexpr double kU2IsoSd = 0.04;
        constexpr double kU2SharedSd = 0.02;

        Diagnostics::MonteCarloConfig u2_mc;
        u2_mc.target = VersionedEntityId{.id = target_container_id, .version = 0U};
        u2_mc.num_draws = std::max<std::size_t>(4U, options.zero_noise_draws);
        u2_mc.seed = fixed_seed;

        Diagnostics::DeltaIntervalConfig u2_delta;
        u2_delta.target = VersionedEntityId{.id = target_container_id, .version = 0U};
        u2_delta.confidence_level = 0.95;

        for (VersionedEntityId const r_vid: dag.matchedRootVids()) {
            u2_mc.perturbations.push_back(Diagnostics::RootNoiseSpec{
                    .root_container_id = r_vid.id,
                    .model = Diagnostics::IsotropicGaussianNoise{
                            .sd = kU2IsoSd,
                            .shared_offset_sd = kU2SharedSd}});
            u2_delta.perturbations.push_back(Diagnostics::DeltaRootSpec{
                    .root_container_id = r_vid.id,
                    .isotropic_sd = std::hypot(kU2IsoSd, kU2SharedSd)});
        }

        auto const mc_base = Diagnostics::propagateMonteCarlo(dm, u2_mc);
        if (!mc_base.has_value()) {
            recordViolation(
                    report,
                    "[Law U2] Baseline propagateMonteCarlo failed: " + mc_base.error());
            return report;
        }
        auto const mc_nom_ptr_0 = Diagnostics::nominalTensor(mc_base->uncertainty);
        auto const mc_cube_ptr_0 = Diagnostics::rawCubeTensor(mc_base->uncertainty);
        if (!Diagnostics::isValid(mc_base->uncertainty) || !mc_nom_ptr_0 || !mc_cube_ptr_0) {
            recordViolation(
                    report,
                    "[Law U2] Baseline MonteCarlo produced invalid or null uncertainty tensors");
            return report;
        }
        std::uint64_t const mc_nom_0 = digestTensorPtr(mc_nom_ptr_0);
        std::uint64_t const mc_cube_0 = digestTensorPtr(mc_cube_ptr_0);

        std::uint64_t delta_nom_0 = 0ULL;
        std::uint64_t delta_cube_0 = 0ULL;
        if (!has_coupling) {
            auto const delta_base = Diagnostics::propagateDeltaInterval(dm, u2_delta);
            if (!delta_base.has_value()) {
                recordViolation(
                        report,
                        "[Law U2] Baseline propagateDeltaInterval failed: " + delta_base.error());
                return report;
            }
            auto const delta_nom_ptr_0 = Diagnostics::nominalTensor(delta_base->uncertainty);
            auto const delta_cube_ptr_0 = Diagnostics::rawCubeTensor(delta_base->uncertainty);
            if (!Diagnostics::isValid(delta_base->uncertainty) || !delta_nom_ptr_0 ||
                !delta_cube_ptr_0) {
                recordViolation(
                        report,
                        "[Law U2] Baseline DeltaInterval produced invalid or null uncertainty tensors");
                return report;
            }
            delta_nom_0 = digestTensorPtr(delta_nom_ptr_0);
            delta_cube_0 = digestTensorPtr(delta_cube_ptr_0);
        }

        auto const named_nodes =
                collectSubgraphNamedContainers(*reg, target_container_id, dag.matchedRootVids());
        std::vector<std::pair<EntityId, std::string>> saved_names;
        saved_names.reserve(named_nodes.size());

        std::string const bystander_key = "__law_u2_bystander_probe__";
        TimeKey bystander_clock = dm.getTimeKey(target_container_id);
        if (bystander_clock.empty()) {
            bystander_clock = TimeKey("time");
        }

        struct LawU2RestoreGuard {
            DataManager & dm_ref;
            EntityRegistry * reg_ptr = nullptr;
            std::string const & bystander;
            std::vector<std::pair<EntityId, std::string>> & names;
            bool created_bystander = false;

            ~LawU2RestoreGuard() {
                commands::CommandGuard const restore_guard;
                if (created_bystander && dm_ref.hasData(bystander)) {
                    (void) dm_ref.deleteData(bystander);
                }
                for (auto const & [cid, orig_name]: std::views::reverse(names)) {
                    (void) reg_ptr->renameContainer(cid, orig_name);
                }
            }
        } restore_guard{
                .dm_ref = dm,
                .reg_ptr = reg,
                .bystander = bystander_key,
                .names = saved_names,
                .created_bystander = false};

        {
            commands::CommandGuard const mutation_guard;
            for (EntityId const cid: named_nodes) {
                std::string orig = reg->containerName(cid);
                if (!orig.empty()) {
                    std::string const temp = orig + "__u2_alias_" + std::to_string(cid.id);
                    if (reg->renameContainer(cid, temp)) {
                        saved_names.emplace_back(cid, std::move(orig));
                    }
                }
            }
            if (options.check_law_u2_bystander_mutation &&
                dm.getTime(bystander_clock) != nullptr && !dm.hasData(bystander_key)) {
                auto bystander = std::make_shared<AnalogTimeSeries>(
                        std::vector<float>{42.0f, -17.5f, 99.25f}, std::size_t{3U});
                dm.setData(bystander_key, bystander, bystander_clock);
                restore_guard.created_bystander = true;
            }
        }

        if (!named_nodes.empty() && saved_names.empty()) {
            recordViolation(
                    report,
                    "[Law U2] Failed to rename any subgraph container; rename invariance not exercised");
        }

        auto const mc_after = Diagnostics::propagateMonteCarlo(dm, u2_mc);
        if (!mc_after.has_value()) {
            recordViolation(
                    report,
                    "[Law U2] Post-rename propagateMonteCarlo failed: " + mc_after.error());
        } else {
            auto const mc_nom_ptr_1 = Diagnostics::nominalTensor(mc_after->uncertainty);
            auto const mc_cube_ptr_1 = Diagnostics::rawCubeTensor(mc_after->uncertainty);
            if (!Diagnostics::isValid(mc_after->uncertainty) || !mc_nom_ptr_1 || !mc_cube_ptr_1) {
                recordViolation(
                        report,
                        "[Law U2] Post-rename MonteCarlo produced invalid or null uncertainty tensors");
            } else {
                std::uint64_t const mc_nom_1 = digestTensorPtr(mc_nom_ptr_1);
                std::uint64_t const mc_cube_1 = digestTensorPtr(mc_cube_ptr_1);
                if (mc_nom_1 != mc_nom_0 || mc_cube_1 != mc_cube_0) {
                    recordViolation(
                            report,
                            "[Law U2] RenameData / bystander mutation altered MonteCarlo draw cube");
                }
            }
        }

        if (!has_coupling) {
            auto const delta_after = Diagnostics::propagateDeltaInterval(dm, u2_delta);
            if (!delta_after.has_value()) {
                recordViolation(
                        report,
                        "[Law U2] Post-rename propagateDeltaInterval failed: " +
                                delta_after.error());
            } else {
                auto const delta_nom_ptr_1 = Diagnostics::nominalTensor(delta_after->uncertainty);
                auto const delta_cube_ptr_1 = Diagnostics::rawCubeTensor(delta_after->uncertainty);
                if (!Diagnostics::isValid(delta_after->uncertainty) || !delta_nom_ptr_1 ||
                    !delta_cube_ptr_1) {
                    recordViolation(
                            report,
                            "[Law U2] Post-rename DeltaInterval produced invalid or null uncertainty tensors");
                } else {
                    std::uint64_t const delta_nom_1 = digestTensorPtr(delta_nom_ptr_1);
                    std::uint64_t const delta_cube_1 = digestTensorPtr(delta_cube_ptr_1);
                    if (delta_nom_1 != delta_nom_0 || delta_cube_1 != delta_cube_0) {
                        recordViolation(
                                report,
                                "[Law U2] RenameData / bystander mutation altered DeltaInterval bounds cube");
                    }
                }
            }
        }

        ++report.law_u2_rename_bystander_checks;
    }

    // ========================================================================
    // Law U4 (Non-Pointwise CouplingStencil Guard) vs. Law U3 (Small-Noise Convergence)
    // ========================================================================
    std::size_t const slots_before_u34 = reg->slotCount();
    std::size_t const ops_before_u34 = reg->opNodeCount();

    if (has_coupling) {
        Diagnostics::DeltaIntervalConfig u4_delta;
        u4_delta.target = dag.targetVid();
        u4_delta.confidence_level = 0.95;
        for (VersionedEntityId const r_vid: dag.matchedRootVids()) {
            u4_delta.perturbations.push_back(Diagnostics::DeltaRootSpec{
                    .root_container_id = r_vid.id,
                    .isotropic_sd = 0.05});
        }

        auto const direct_res = Diagnostics::propagateDeltaInterval(dag, dm, u4_delta);
        auto const fresh_res = Diagnostics::propagateDeltaInterval(dm, u4_delta);
        if (direct_res.has_value() || fresh_res.has_value()) {
            recordViolation(
                    report,
                    "[Law U4] propagateDeltaInterval failed to reject non-pointwise temporal/global CouplingStencil subgraph");
        }
        ++report.law_u4_non_pointwise_guard_checks;
    } else if (options.check_law_u3_convergence) {
        // Test both pure per-sample isotropic noise and combined (per-sample + shared_offset_sd)
        struct NoiseSplit {
            double iso_sd;
            double shared_sd;
            char const * label;
        };
        double const sigma = options.small_noise_sd;
        std::array<NoiseSplit, 2> const splits{{
                NoiseSplit{.iso_sd = sigma, .shared_sd = 0.0, .label = "pure_isotropic"},
                NoiseSplit{
                        .iso_sd = 0.8 * sigma,
                        .shared_sd = 0.6 * sigma,
                        .label = "combined_iso_and_shared_offset"},
        }};

        for (NoiseSplit const & sp: splits) {
            Diagnostics::MonteCarloConfig u3_mc;
            u3_mc.target = dag.targetVid();
            u3_mc.num_draws = std::max<std::size_t>(64U, options.convergence_draws);
            u3_mc.seed = rng();

            Diagnostics::DeltaIntervalConfig u3_delta;
            u3_delta.target = dag.targetVid();
            u3_delta.confidence_level = 0.95;

            for (VersionedEntityId const r_vid: dag.matchedRootVids()) {
                u3_mc.perturbations.push_back(Diagnostics::RootNoiseSpec{
                        .root_container_id = r_vid.id,
                        .model = Diagnostics::IsotropicGaussianNoise{
                                .sd = sp.iso_sd,
                                .shared_offset_sd = sp.shared_sd}});
                u3_delta.perturbations.push_back(Diagnostics::DeltaRootSpec{
                        .root_container_id = r_vid.id,
                        .isotropic_sd = std::hypot(sp.iso_sd, sp.shared_sd)});
            }

            auto const mc_res = Diagnostics::propagateMonteCarlo(dag, dm, u3_mc);
            auto const delta_res = Diagnostics::propagateDeltaInterval(dag, dm, u3_delta);
            if (!mc_res.has_value() || !delta_res.has_value()) {
                recordViolation(
                        report,
                        std::string{"[Law U3] Propagation failed during "} + sp.label + ": " +
                                (!mc_res.has_value() ? mc_res.error() : delta_res.error()));
                break;
            }

            std::size_t const n_cols = Diagnostics::numFeatures(mc_res->uncertainty);
            std::size_t const n_rows = Diagnostics::numRows(mc_res->uncertainty);
            std::size_t finite_rows_compared = 0U;
            for (std::size_t c = 0U; c < n_cols; ++c) {
                auto const se_mc = Diagnostics::extractStandardError(mc_res->uncertainty, c);
                auto const se_delta = Diagnostics::extractStandardError(delta_res->uncertainty, c);
                if (!se_mc.has_value() || !se_delta.has_value()) {
                    recordViolation(
                            report,
                            "[Law U3] extractStandardError returned nullopt during convergence check");
                    break;
                }
                if (se_mc->size() != n_rows || se_delta->size() != n_rows) {
                    recordViolation(
                            report,
                            "[Law U3] extractStandardError length mismatch during convergence check");
                    break;
                }
                for (std::size_t r = 0U; r < n_rows; ++r) {
                    float const m = (*se_mc)[r];
                    float const d = (*se_delta)[r];
                    if (std::isfinite(m) != std::isfinite(d)) {
                        std::ostringstream oss;
                        oss << "[Law U3] " << sp.label << " row=" << r << " col=" << c
                            << " finite/non-finite SE mismatch (SE_mc=" << m
                            << " vs SE_delta=" << d << ")";
                        recordViolation(report, oss.str());
                        break;
                    }
                    if (!std::isfinite(m)) {
                        continue;
                    }
                    ++finite_rows_compared;
                    double const abs_err =
                            std::abs(static_cast<double>(m) - static_cast<double>(d));
                    double const tol =
                            options.convergence_abs_tol +
                            options.convergence_rel_tol *
                                    std::max(static_cast<double>(m), static_cast<double>(d));
                    if (abs_err > tol) {
                        std::ostringstream oss;
                        oss << "[Law U3] " << sp.label << " row=" << r << " col=" << c
                            << " SE_mc=" << m << " vs SE_delta=" << d
                            << " (abs_err=" << abs_err << " > tol=" << tol << ")";
                        recordViolation(report, oss.str());
                        break;
                    }
                }
            }
            if (finite_rows_compared > 0U) {
                ++report.law_u3_delta_mc_convergence_checks;
            }
        }
    }

    if (reg->slotCount() != slots_before_u34 || reg->opNodeCount() != ops_before_u34) {
        recordViolation(
                report,
                "[Law U3/U4] Shadow-DAG evaluation allocated EntityRegistry slots or committed OpNodes");
    }

    return report;
}

}// namespace Neuralyzer::Entity::OracleV2
