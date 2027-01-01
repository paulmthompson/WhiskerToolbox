/**
 * @file TransformFuzzCoverage.test.cpp
 * @brief Registry-driven `TransformsV2` auto-discovery completeness gate, single-transform
 *        Mode 1/Mode 2 contract & metamorphic coverage, and bounded 1-to-4 step pipeline fuzzer.
 */
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TransformsV2/core/DataManagerIntegration.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "oracle_v2/ContainerDigest.hpp"
#include "oracle_v2/IdentityContractVerifier.hpp"
#include "oracle_v2/IdentitySnapshot.hpp"
#include "oracle_v2/MetamorphicLineageVerifier.hpp"
#include "oracle_v2/ScratchPipelineSynthesizer.hpp"
#include "oracle_v2/TransformFuzzCatalog.hpp"
#include "stochastic/FuzzCampaignEnv.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"
#include "stochastic/SwarmSubsetSampler.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Neuralyzer::Entity::IdentityContract;
using Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1;
using Neuralyzer::Entity::Lineage::OpInputEdge;
using Neuralyzer::Entity::Lineage::OpInputKind;
using Neuralyzer::Entity::OracleV2::captureIdentitySnapshotInto;
using Neuralyzer::Entity::OracleV2::containerElementCount;
using Neuralyzer::Entity::OracleV2::ContractTargetScope;
using Neuralyzer::Entity::OracleV2::ContractVerificationReport;
using Neuralyzer::Entity::OracleV2::defaultTransformFuzzCatalog;
using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
using Neuralyzer::Entity::OracleV2::synthesizeTransformPipeline;
using Neuralyzer::Entity::OracleV2::TombstoneLedger;
using Neuralyzer::Entity::OracleV2::TransformFuzzCatalog;
using Neuralyzer::Entity::OracleV2::TransformFuzzRule;
using Neuralyzer::Entity::OracleV2::verifyContractTransitionInto;
using Neuralyzer::Entity::OracleV2::verifyPipelineMetamorphicLineage;
using Neuralyzer::TestStochastic::DeduplicatedSeedFailure;
using Neuralyzer::TestStochastic::formatDeduplicatedFailures;
using Neuralyzer::TestStochastic::FuzzCampaignEnv;
using Neuralyzer::TestStochastic::HostedDataSlot;
using Neuralyzer::TestStochastic::kSeededWorkspaceFamilies;
using Neuralyzer::TestStochastic::normalizeFailureDedupKey;
using Neuralyzer::TestStochastic::randomIndex;
using Neuralyzer::TestStochastic::seedAllWorkspaceFamilies;
using Neuralyzer::TestStochastic::selectSwarmVerbIndices;
using Neuralyzer::TestStochastic::SwarmPolicy;
using Neuralyzer::Transforms::V2::commitHostedPipelineOpNode;
using Neuralyzer::Transforms::V2::ElementRegistry;
using Neuralyzer::Transforms::V2::executePipelineWithProvenance;
using Neuralyzer::Transforms::V2::PipelineExecutionProvenance;
using Neuralyzer::Transforms::V2::resolveTypeChain;
using Neuralyzer::Transforms::V2::snapshotHostedContainerVersion;
using Neuralyzer::Transforms::V2::TransformPipeline;
using Neuralyzer::Transforms::V2::Examples::loadStepFromDescriptor;
using Neuralyzer::Transforms::V2::Examples::PipelineStepDescriptor;
using Neuralyzer::TypeTraits::containerTypeIndexToDmDataType;
using Neuralyzer::TypeTraits::tryDmDataTypeToContainerTypeIndex;
using Neuralyzer::TypeTraits::TypeIndexMapper;

struct CoverageCounters {
    std::size_t mode1_checked = 0;
    std::size_t mode2_checked = 0;
    std::size_t mode2_protected_checked = 0;
    std::size_t metamorphic_checked = 0;
    std::size_t law_m1_checks = 0;
    std::size_t law_m2_checks = 0;
    std::set<std::string> distinct_transforms{};

    void mergeFrom(CoverageCounters const & other) {
        mode1_checked += other.mode1_checked;
        mode2_checked += other.mode2_checked;
        mode2_protected_checked += other.mode2_protected_checked;
        metamorphic_checked += other.metamorphic_checked;
        law_m1_checks += other.law_m1_checks;
        law_m2_checks += other.law_m2_checks;
        distinct_transforms.insert(
                other.distinct_transforms.begin(), other.distinct_transforms.end());
    }
};

struct PipelineVerificationFailure {
    std::string verb;
    std::string phase;
    std::string report;
};

/// Map campaign-level `WT_FUZZ_STEPS` values (e.g. 64 in burn, 80 in nightly) to a calibrated
/// per-seed pipeline count while passing direct small counts (<= 12, including single-seed
/// reproducer invocations) through unchanged so replay is idempotent.
[[nodiscard]] constexpr std::size_t resolvePipelinesPerSeed(std::size_t const raw_steps) noexcept {
    if (raw_steps <= 12U) {
        return std::max<std::size_t>(1U, raw_steps);
    }
    return std::clamp<std::size_t>(raw_steps / 16U, 2U, 6U);
}

[[nodiscard]] std::vector<std::size_t> survivingIndicesFromMapping(
        PipelineExecutionProvenance const & prov) {
    std::vector<std::size_t> out;
    if (auto const * bm = std::get_if<BitmaskSurvivor1To1>(&prov.mapping)) {
        out.reserve(bm->survivorCount());
        for (std::size_t i = 0U; i < bm->survivorCount(); ++i) {
            if (auto const src_idx = bm->mapDstToSrc(i)) {
                out.push_back(*src_idx);
            }
        }
    }
    return out;
}

[[nodiscard]] std::optional<DM_DataType> resolveInputDmType(
        ElementRegistry const & reg,
        std::string const & name) {
    if (auto const * cmeta = reg.getContainerMetadata(name)) {
        return containerTypeIndexToDmDataType(cmeta->input_container_type);
    }
    if (auto const * emeta = reg.getMetadata(name)) {
        for (DM_DataType const fam: kSeededWorkspaceFamilies) {
            auto const cont = tryDmDataTypeToContainerTypeIndex(fam);
            if (!cont.has_value()) {
                continue;
            }
            if (auto const elem = TypeIndexMapper::tryContainerToElement(*cont);
                elem.has_value() && *elem == emeta->input_type) {
                return fam;
            }
        }
    }
    return std::nullopt;
}

struct PipelineVerifyScratch {
    IdentitySnapshot curr_snap;
    IdentitySnapshot next_snap;
    ContractVerificationReport report;
};

/// Execute @p pipeline under Mode 1 (DerivedTransformMapping) + Laws M1/M2, plus Mode 2
/// (ManualInMemory protection + Derived InPlaceRevision) when output type matches input type.
/// Thread-safe across independent `DataManager` instances (performs zero Catch2 macro calls).
/// Requires `scratch.curr_snap` to reflect the current state of `dm` on entry; maintains it on exit.
[[nodiscard]] std::optional<PipelineVerificationFailure> verifyPipelineModesAndLineage(
        DataManager & dm,
        TombstoneLedger & ledger,
        HostedDataSlot const & src_slot,
        TransformPipeline const & pipeline,
        std::vector<std::string> const & step_names,
        DM_DataType const out_type,
        TransformFuzzCatalog const & catalog,
        std::mt19937_64 & rng,
        std::uint64_t & next_serial,
        std::size_t const max_metamorphic_samples,
        bool const check_live_invariants_each_step,
        PipelineVerifyScratch & scratch,
        CoverageCounters & counters) {
    auto verify_transition = [&](IdentityContract const contract,
                                 ContractTargetScope const & scope,
                                 std::string_view const fail_phase)
            -> std::optional<PipelineVerificationFailure> {
        captureIdentitySnapshotInto(dm, scratch.next_snap);
        verifyContractTransitionInto(
                contract, scope, scratch.curr_snap, scratch.next_snap, ledger, scratch.report);
        if (check_live_invariants_each_step) {
            Neuralyzer::Entity::EntityInvariantOptions opts{};
            opts.expected_deleted_ids = scratch.next_snap.sorted_registry_tombstoned_ids;
            auto inv = Neuralyzer::Entity::validateEntityInvariants(dm, opts);
            for (std::string & v: inv.violations) {
                scratch.report.violations.push_back(
                        "Live DataManager invariant violation: " + std::move(v));
            }
        }
        std::swap(scratch.curr_snap, scratch.next_snap);
        if (!scratch.report.ok()) {
            return PipelineVerificationFailure{
                    .verb = scope.operation_label,
                    .phase = std::string{fail_phase},
                    .report = scratch.report.formatReport()};
        }
        return std::nullopt;
    };

    std::string const src_key{src_slot.key};
    auto const src_var = dm.getDataVariant(src_key);
    EntityId const src_cid = dm.resolveDataKey(src_key);
    if (!src_var.has_value() || !src_cid.isValid()) {
        return std::nullopt;
    }

    bool skip_metamorphic = false;
    IdentityContract mode2_contract = IdentityContract::InPlaceValueMutation;
    std::string label;
    for (std::size_t i = 0U; i < step_names.size(); ++i) {
        if (i > 0U) {
            label += " -> ";
        }
        label += step_names[i];
        TransformFuzzRule const rule = catalog.resolveRule(step_names[i]);
        if (rule.skip_metamorphic_replay) {
            skip_metamorphic = true;
        }
        if (rule.mode2_in_place_contract == IdentityContract::CoalesceOrBranch) {
            mode2_contract = IdentityContract::CoalesceOrBranch;
        } else if (rule.mode2_in_place_contract != IdentityContract::InPlaceValueMutation &&
                   mode2_contract == IdentityContract::InPlaceValueMutation) {
            mode2_contract = rule.mode2_in_place_contract;
        }
    }

    PipelineExecutionProvenance prov;
    auto out_res = executePipelineWithProvenance(*src_var, pipeline, prov);
    if (!out_res.has_value()) {
        return std::nullopt;
    }
    DataTypeVariant out_var = std::move(*out_res);

    // 1. Mode 1: Out-of-place DerivedTransformMapping
    std::string const out_key = "s4_out_" + std::to_string(++next_serial);
    TimeKey const src_tk = dm.getTimeKey(src_cid);
    VersionedEntityId const src_vid = snapshotHostedContainerVersion(dm, src_key);

    {
        commands::CommandGuard const guard;
        auto const w = dm.writeData(
                out_key,
                out_var,
                src_tk,
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::Derived});
        if (w.status != ContainerWriteStatus::Success) {
            return PipelineVerificationFailure{
                    .verb = label,
                    .phase = "Mode1Write",
                    .report = "Mode 1 writeData failed for [" + label + "] on key '" + out_key + "'"};
        }
        std::vector<OpInputEdge> const in_edges{OpInputEdge{
                .source = src_vid,
                .kind = OpInputKind::DataContainer,
                .input_slot_idx = 0U}};
        (void) commitHostedPipelineOpNode(dm, out_key, in_edges, prov, 0U);
    }

    if (auto fail = verify_transition(
                IdentityContract::DerivedTransformMapping,
                ContractTargetScope::forDerived(out_key, {src_key}, "Mode1[" + label + "]"),
                "Mode1Contract")) {
        fail->verb = label;
        return fail;
    }
    ++counters.mode1_checked;
    for (std::string const & s: step_names) {
        counters.distinct_transforms.insert(s);
    }

    EntityId const out_cid = dm.resolveDataKey(out_key);
    if (!out_cid.isValid()) {
        return PipelineVerificationFailure{
                .verb = label,
                .phase = "Mode1Resolve",
                .report = "Mode 1 output key '" + out_key + "' did not resolve to a valid EntityId"};
    }

    // 2. Counterfactual Laws M1 & M2
    if (!skip_metamorphic) {
        auto const meta = verifyPipelineMetamorphicLineage(
                dm, pipeline, src_cid, out_cid, rng, max_metamorphic_samples);
        ++counters.metamorphic_checked;
        counters.law_m1_checks += meta.law_m1_checks;
        counters.law_m2_checks += meta.law_m2_checks;
        if (!meta.ok) {
            return PipelineVerificationFailure{
                    .verb = label,
                    .phase = "MetamorphicM1M2",
                    .report = meta.formatReport()};
        }
    }

    // 3. Mode 2: Same-type ManualInMemory protection + Derived InPlaceRevision
    if (out_type != src_slot.data_type) {
        return std::nullopt;
    }

    if (auto const orig = dm.entityRegistry()->containerOrigin(src_cid);
        orig.has_value() && *orig == ContainerOrigin::ManualInMemory) {
        DataTypeVariant probe;
        PipelineExecutionProvenance probe_prov;
        if (auto probe_res = executePipelineWithProvenance(*src_var, pipeline, probe_prov);
            probe_res.has_value()) {
            probe = std::move(*probe_res);
        }
        bool const valid_probe = std::visit(
                [](auto const & p) -> bool { return static_cast<bool>(p); }, probe);
        if (valid_probe) {
            ContainerWriteResult prot_res{};
            {
                commands::CommandGuard const guard;
                auto const surviving = survivingIndicesFromMapping(probe_prov);
                prot_res = dm.reviseDataInPlace(
                        src_cid,
                        std::move(probe),
                        ContainerWriteOptions{
                                .mode = ContainerWriteMode::InPlaceRevision,
                                .origin = ContainerOrigin::Derived,
                                .surviving_source_indices = surviving,
                                .allow_destructive_manual_overwrite = false});
            }
            // Relative-time replacements (e.g., NormalizeDigitalEventSeriesRelative) fail storage
            // validation with InvalidInput before ProtectedManualOrigin; both must be atomic no-ops.
            bool const expected_rejection =
                    (prot_res.status == ContainerWriteStatus::ProtectedManualOrigin ||
                     prot_res.status == ContainerWriteStatus::InvalidInput);
            if (!expected_rejection) {
                return PipelineVerificationFailure{
                        .verb = label,
                        .phase = "Mode2ProtectedStatus",
                        .report = "Expected ProtectedManualOrigin or InvalidInput on ManualInMemory reviseDataInPlace for [" +
                                  label + "]"};
            }
            if (auto fail = verify_transition(
                        IdentityContract::IdentityInvariant,
                        ContractTargetScope::readOnly("Mode2Protected[" + label + "]"),
                        "Mode2ProtectedContract")) {
                fail->verb = label;
                return fail;
            }
            if (prot_res.status == ContainerWriteStatus::ProtectedManualOrigin) {
                ++counters.mode2_protected_checked;
            }
        }
    }

    auto const derived_in = dm.getDataVariant(out_key);
    if (!derived_in.has_value()) {
        return std::nullopt;
    }
    std::size_t const before_count = containerElementCount(*derived_in);
    PipelineExecutionProvenance rev_prov;
    auto rev_res = executePipelineWithProvenance(*derived_in, pipeline, rev_prov);
    if (!rev_res.has_value()) {
        return std::nullopt;
    }
    DataTypeVariant revised = std::move(*rev_res);
    std::size_t const after_count = containerElementCount(revised);

    VersionedEntityId const before_vid = snapshotHostedContainerVersion(dm, out_key);

    ContainerWriteResult m2_res{};
    {
        commands::CommandGuard const guard;
        auto const surviving = survivingIndicesFromMapping(rev_prov);
        m2_res = dm.reviseDataInPlace(
                out_cid,
                std::move(revised),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::InPlaceRevision,
                        .origin = ContainerOrigin::Derived,
                        .surviving_source_indices = surviving,
                        .allow_destructive_manual_overwrite = false});
        if (m2_res.status == ContainerWriteStatus::Success) {
            std::vector<OpInputEdge> const rev_in{OpInputEdge{
                    .source = before_vid,
                    .kind = OpInputKind::DataContainer,
                    .input_slot_idx = 0U}};
            (void) commitHostedPipelineOpNode(dm, out_key, rev_in, rev_prov, 0U);
        }
    }
    if (m2_res.status != ContainerWriteStatus::Success) {
        if (auto fail = verify_transition(
                    IdentityContract::IdentityInvariant,
                    ContractTargetScope::readOnly("Mode2FailedAtomic[" + label + "]"),
                    "Mode2FailedAtomic")) {
            fail->verb = label;
            return fail;
        }
        return std::nullopt;
    }

    IdentityContract expected_m2 = mode2_contract;
    if (expected_m2 == IdentityContract::InPlaceValueMutation) {
        if (auto const * bm = std::get_if<BitmaskSurvivor1To1>(&rev_prov.mapping);
            bm != nullptr && bm->survivorCount() < bm->sourceCount()) {
            expected_m2 = IdentityContract::MonotonicTombstone;
        } else if (after_count != before_count) {
            expected_m2 = IdentityContract::CoalesceOrBranch;
        }
    }

    auto m2_scope = ContractTargetScope::forTarget(out_key, "Mode2[" + label + "]");
    if (expected_m2 == IdentityContract::InPlaceValueMutation) {
        m2_scope.require_version_increment = true;
    }
    if (auto fail = verify_transition(expected_m2, m2_scope, "Mode2Contract")) {
        fail->verb = label;
        return fail;
    }
    ++counters.mode2_checked;
    return std::nullopt;
}

}// namespace

TEST_CASE("ShadowOracle TransformsV2 - TransformFuzzCatalog auto-discovers all element and container transforms",
          "[Entity][ShadowOracle][TransformsV2]") {
    auto const & reg = ElementRegistry::instance();
    auto const & catalog = defaultTransformFuzzCatalog();

    auto const elem_names = reg.getAllTransformNames();
    auto const cont_names = reg.getAllContainerTransformNames();
    REQUIRE_FALSE(elem_names.empty());
    REQUIRE_FALSE(cont_names.empty());

    for (std::string const & name: elem_names) {
        TransformFuzzRule const rule = catalog.resolveRule(name);
        auto const * meta = reg.getMetadata(name);
        REQUIRE(meta != nullptr);
        if (!catalog.hasExplicitOverride(name)) {
            CHECK(rule.skip_pipeline_fuzz == meta->is_multi_input);
            CHECK(rule.skip_metamorphic_replay == !meta->is_deterministic);
            CHECK(rule.out_of_place_contract == IdentityContract::DerivedTransformMapping);
            CHECK(rule.mode2_in_place_contract == IdentityContract::InPlaceValueMutation);
        }
    }

    for (std::string const & name: cont_names) {
        TransformFuzzRule const rule = catalog.resolveRule(name);
        auto const * meta = reg.getContainerMetadata(name);
        REQUIRE(meta != nullptr);
        if (!catalog.hasExplicitOverride(name)) {
            CHECK(rule.skip_pipeline_fuzz == meta->is_multi_input);
            CHECK(rule.skip_metamorphic_replay == !meta->is_deterministic);
            CHECK(rule.out_of_place_contract == IdentityContract::DerivedTransformMapping);
            CHECK(rule.mode2_in_place_contract == IdentityContract::InPlaceValueMutation);
        }
    }

    CHECK(catalog.resolveRule("TensorICA").skip_metamorphic_replay);
    CHECK(catalog.resolveRule("TensorTSNE").skip_metamorphic_replay);
    CHECK(catalog.resolveRule("__UnregisteredTransform__").skip_pipeline_fuzz);
}

TEST_CASE("ShadowOracle TransformsV2 - Exhaustive single-transform coverage verifies Mode 1, Mode 2, and Laws M1/M2",
          "[Entity][ShadowOracle][TransformsV2][Metamorphic]") {
    auto const & reg = ElementRegistry::instance();
    auto const & catalog = defaultTransformFuzzCatalog();

    std::vector<std::string> all_names = reg.getAllTransformNames();
    auto const cont_names = reg.getAllContainerTransformNames();
    all_names.insert(all_names.end(), cont_names.begin(), cont_names.end());
    std::ranges::sort(all_names);
    auto const dedup = std::ranges::unique(all_names);
    all_names.erase(dedup.begin(), dedup.end());

    DataManager dm;
    std::mt19937_64 rng(0x5402C0DEULL);// NOLINT(cert-msc51-cpp)
    std::uint64_t next_serial = 1U;
    std::vector<HostedDataSlot> slots;
    {
        commands::CommandGuard const guard;
        (void) seedAllWorkspaceFamilies(dm, rng, next_serial, slots);
    }

    TombstoneLedger ledger;
    PipelineVerifyScratch scratch;
    captureIdentitySnapshotInto(dm, scratch.curr_snap);
    (void) ledger.recordSnapshot(scratch.curr_snap);

    CoverageCounters counters;
    for (std::string const & name: all_names) {
        TransformFuzzRule const rule = catalog.resolveRule(name);
        if (rule.skip_pipeline_fuzz || rule.is_expensive) {
            continue;
        }
        auto const in_dm = resolveInputDmType(reg, name);
        if (!in_dm.has_value()) {
            continue;
        }
        auto const in_cont = tryDmDataTypeToContainerTypeIndex(*in_dm);
        if (!in_cont.has_value()) {
            continue;
        }

        HostedDataSlot const * matched_slot = nullptr;
        for (HostedDataSlot const & slot: slots) {
            if (slot.data_type != *in_dm) {
                continue;
            }
            if (*in_dm == DM_DataType::Tensor && slot.key == "ten_time") {
                matched_slot = &slot;
                break;
            }
            if (matched_slot == nullptr) {
                matched_slot = &slot;
            }
        }
        if (matched_slot == nullptr) {
            continue;
        }

        std::vector<std::string> const steps{name};
        auto const chain = resolveTypeChain(*in_cont, steps);
        auto const out_dm = containerTypeIndexToDmDataType(chain.output_container_type);
        if (!chain.all_valid || !out_dm.has_value()) {
            continue;
        }

        PipelineStepDescriptor desc;
        desc.step_id = "cov_0";
        desc.transform_name = name;
        auto loaded = loadStepFromDescriptor(desc);
        if (!loaded) {
            continue;
        }
        TransformPipeline pipe;
        pipe.addStep(std::move(loaded.value()));

        auto const failure = verifyPipelineModesAndLineage(
                dm, ledger, *matched_slot, pipe, steps, *out_dm, catalog, rng, next_serial, 6U,
                /*check_live_invariants_each_step=*/true, scratch, counters);
        if (failure.has_value()) {
            INFO(failure->report);
        }
        CHECK_FALSE(failure.has_value());
    }

    CHECK(counters.mode1_checked >= 20U);
    CHECK(counters.mode2_checked >= 5U);
    CHECK(counters.mode2_protected_checked >= 5U);
    CHECK(counters.metamorphic_checked >= 20U);
    CHECK(counters.law_m1_checks > 0U);
    CHECK(counters.law_m2_checks > 0U);
}

TEST_CASE("ShadowOracle TransformsV2 - Bounded 1-to-4 step randomized pipeline contract & metamorphic fuzzer",
          "[Entity][ShadowOracle][TransformsV2][Metamorphic][fuzz]") {
    auto const & reg = ElementRegistry::instance();
    auto const & catalog = defaultTransformFuzzCatalog();

    std::vector<std::string> eligible_transforms = reg.getAllTransformNames();
    auto const cont_names = reg.getAllContainerTransformNames();
    eligible_transforms.insert(eligible_transforms.end(), cont_names.begin(), cont_names.end());
    std::ranges::sort(eligible_transforms);
    auto const dedup = std::ranges::unique(eligible_transforms);
    eligible_transforms.erase(dedup.begin(), dedup.end());
    std::erase_if(eligible_transforms, [&catalog](std::string const & name) {
        TransformFuzzRule const rule = catalog.resolveRule(name);
        return rule.skip_pipeline_fuzz || rule.skip_metamorphic_replay || rule.is_expensive;
    });
    REQUIRE_FALSE(eligible_transforms.empty());

    auto const env = FuzzCampaignEnv::fromEnvironment();
    constexpr std::size_t kDefaultSeeds = 64U;
    constexpr std::size_t kDefaultPipelinesPerSeed = 4U;
    constexpr std::uint64_t kDefaultBaseSeed = 0x5442'0000ULL;
    constexpr std::uint64_t kSuiteSalt = 0x5446'555A'5A4D'0004ULL;

    std::uint64_t const start_seed = env.resolveBaseSeed(kDefaultBaseSeed, kSuiteSalt);
    std::size_t const num_seeds = env.num_seeds.value_or(kDefaultSeeds);
    std::size_t const pipelines_per_seed =
            env.steps_per_seed.has_value()
                    ? resolvePipelinesPerSeed(*env.steps_per_seed)
                    : kDefaultPipelinesPerSeed;
    std::size_t const max_unique_failures =
            std::max<std::size_t>(1U, env.max_unique_failures.value_or(1U));

    SwarmPolicy swarm_policy{
            .swarm_seed_fraction = env.swarm_fraction.value_or(0.50),
            .min_subset_size = 8U,
            .max_subset_size = 14U,
            .suppress_destructive_probability = 0.0};

    std::size_t const hw_threads = std::max<std::size_t>(1U, std::thread::hardware_concurrency());
    std::size_t num_workers = env.max_threads.value_or(0U);
    if (num_workers == 0U) {
        num_workers = std::min<std::size_t>(hw_threads, 8U);
    }
    num_workers = std::max<std::size_t>(1U, std::min(num_workers, num_seeds));

    env.logResolvedBanner(
            "TransformFuzzCoverage",
            num_seeds,
            pipelines_per_seed,
            start_seed,
            swarm_policy.swarm_seed_fraction,
            num_workers,
            max_unique_failures);

    std::vector<std::uint8_t> const empty_destructive_mask(eligible_transforms.size(), 0U);

    struct WorkerStats {
        std::size_t seeds_completed = 0;
        std::size_t swarm_seeds_executed = 0;
        CoverageCounters counters{};
    };
    std::vector<WorkerStats> worker_stats(num_workers);

    std::atomic<bool> stop_requested{false};
    std::mutex failure_mutex;
    std::map<std::string, std::size_t> seen_failure_keys;
    std::vector<DeduplicatedSeedFailure> unique_failures;

    auto record_failure = [&](std::uint64_t const seed,
                              std::size_t const step,
                              PipelineVerificationFailure failure,
                              std::vector<std::string> swarm_verbs,
                              std::vector<std::string> trace) {
        std::string const key =
                normalizeFailureDedupKey(failure.verb, failure.phase, failure.report);
        std::scoped_lock const lock(failure_mutex);
        if (auto const it = seen_failure_keys.find(key); it != seen_failure_keys.end()) {
            auto & rec = unique_failures[it->second];
            ++rec.duplicate_hits;
            if (seed < rec.first_seed) {
                rec.first_seed = seed;
                rec.failing_step = step;
                rec.failure_report = std::move(failure.report);
                rec.active_swarm_verbs = std::move(swarm_verbs);
                rec.failing_seed_trace = std::move(trace);
            }
            return;
        }
        if (unique_failures.size() < max_unique_failures) {
            seen_failure_keys.emplace(key, unique_failures.size());
            unique_failures.push_back(DeduplicatedSeedFailure{
                    .dedup_key = key,
                    .first_seed = seed,
                    .failing_step = step,
                    .duplicate_hits = 1U,
                    .failure_report = std::move(failure.report),
                    .active_swarm_verbs = std::move(swarm_verbs),
                    .failing_seed_trace = std::move(trace)});
        }
        if (unique_failures.size() >= max_unique_failures) {
            stop_requested.store(true, std::memory_order_relaxed);
        }
    };

    auto const full_eligibility = [&eligible_transforms](std::string_view const name) {
        return std::ranges::binary_search(eligible_transforms, name);
    };

    auto run_seed = [&](std::uint64_t const seed,
                        PipelineVerifyScratch & scratch,
                        WorkerStats & stats) {
        std::mt19937_64 rng(seed);
        std::vector<std::size_t> const active_indices = selectSwarmVerbIndices(
                eligible_transforms.size(), empty_destructive_mask, swarm_policy, rng);
        bool const is_swarm = active_indices.size() < eligible_transforms.size();
        if (is_swarm) {
            ++stats.swarm_seeds_executed;
        }

        std::vector<std::string> active_names;
        if (is_swarm) {
            active_names.reserve(active_indices.size());
            for (std::size_t const idx: active_indices) {
                active_names.push_back(eligible_transforms[idx]);
            }
        }

        auto const seed_eligibility = [&](std::string_view const name) {
            if (!is_swarm) {
                return full_eligibility(name);
            }
            return std::ranges::binary_search(active_names, name);
        };

        std::uint64_t next_serial = 1U;
        DataManager dm;
        std::vector<HostedDataSlot> slots;
        {
            commands::CommandGuard const guard;
            (void) seedAllWorkspaceFamilies(dm, rng, next_serial, slots);
        }

        TombstoneLedger ledger;
        captureIdentitySnapshotInto(dm, scratch.curr_snap);
        if (auto const init_errs = ledger.recordSnapshot(scratch.curr_snap); !init_errs.empty()) {
            record_failure(
                    seed,
                    0U,
                    PipelineVerificationFailure{
                            .verb = "SeedWorkspace",
                            .phase = "init",
                            .report = init_errs.front()},
                    active_names,
                    {});
            return;
        }

        std::vector<std::string> seed_trace;
        seed_trace.reserve(pipelines_per_seed);

        for (std::size_t p = 0U; p < pipelines_per_seed; ++p) {
            HostedDataSlot const & chosen = slots[randomIndex(rng, slots.size())];
            auto synth = synthesizeTransformPipeline(
                    chosen.data_type, dm, rng, next_serial, /*max_steps=*/4U,
                    /*prefer_mergeable_output=*/false, seed_eligibility);
            if ((!synth.has_value() || synth->step_names.empty()) && is_swarm) {
                // Fall back to full eligible catalog when a narrow swarm draw lacks an edge for chosen.data_type
                synth = synthesizeTransformPipeline(
                        chosen.data_type, dm, rng, next_serial, /*max_steps=*/4U,
                        /*prefer_mergeable_output=*/false, full_eligibility);
            }
            if (!synth.has_value() || synth->step_names.empty()) {
                seed_trace.push_back(
                        "pipeline[" + std::to_string(p) + "] input='" + std::string(chosen.key) +
                        "' -> (no eligible chain)");
                continue;
            }

            std::string chain_desc = "pipeline[" + std::to_string(p) + "] input='" +
                                     std::string(chosen.key) + "': ";
            for (std::size_t i = 0U; i < synth->step_names.size(); ++i) {
                if (i > 0U) {
                    chain_desc += " -> ";
                }
                chain_desc += synth->step_names[i];
            }
            seed_trace.push_back(std::move(chain_desc));

            auto failure = verifyPipelineModesAndLineage(
                    dm, ledger, chosen, synth->pipeline, synth->step_names, synth->output_data_type,
                    catalog, rng, next_serial, /*max_metamorphic_samples=*/4U,
                    /*check_live_invariants_each_step=*/false, scratch, stats.counters);
            if (failure.has_value()) {
                record_failure(seed, p, std::move(*failure), std::move(active_names), std::move(seed_trace));
                return;
            }
        }
        // Strided end-of-seed live invariant audit (matching RegistryCommandFuzzer & MethodTableFuzzer)
        {
            Neuralyzer::Entity::EntityInvariantOptions inv_opts{};
            inv_opts.expected_deleted_ids = scratch.curr_snap.sorted_registry_tombstoned_ids;
            if (auto const inv = Neuralyzer::Entity::validateEntityInvariants(dm, inv_opts);
                !inv.ok()) {
                record_failure(
                        seed,
                        pipelines_per_seed,
                        PipelineVerificationFailure{
                                .verb = "EndOfSeedInvariants",
                                .phase = "EntityInvariants",
                                .report = inv.violations.front()},
                        std::move(active_names),
                        std::move(seed_trace));
                return;
            }
        }
        ++stats.seeds_completed;
    };

    struct WorkerSlice {
        std::size_t worker_idx = 0;
        std::size_t s_begin = 0;
        std::size_t s_end = 0;
    };

    auto run_worker = [&](WorkerSlice const slice) {
        WorkerStats & stats = worker_stats[slice.worker_idx];
        PipelineVerifyScratch scratch;
        for (std::size_t s_idx = slice.s_begin; s_idx < slice.s_end; ++s_idx) {
            if (stop_requested.load(std::memory_order_relaxed)) {
                return;
            }
            run_seed(start_seed + static_cast<std::uint64_t>(s_idx), scratch, stats);
        }
    };

    if (num_workers <= 1U) {
        run_worker(WorkerSlice{.worker_idx = 0U, .s_begin = 0U, .s_end = num_seeds});
    } else {
        std::vector<std::thread> pool;
        pool.reserve(num_workers);
        std::size_t const chunk = (num_seeds + num_workers - 1U) / num_workers;
        for (std::size_t w = 0U; w < num_workers; ++w) {
            std::size_t const s_begin = w * chunk;
            std::size_t const s_end = std::min(num_seeds, s_begin + chunk);
            if (s_begin >= s_end) {
                break;
            }
            pool.emplace_back(
                    run_worker,
                    WorkerSlice{.worker_idx = w, .s_begin = s_begin, .s_end = s_end});
        }
        for (std::thread & t: pool) {
            t.join();
        }
    }

    if (!unique_failures.empty()) {
        std::ranges::sort(
                unique_failures,
                [](DeduplicatedSeedFailure const & a, DeduplicatedSeedFailure const & b) {
                    return a.first_seed < b.first_seed;
                });
        INFO(formatDeduplicatedFailures(unique_failures, eligible_transforms.size(), "transforms"));
        REQUIRE(unique_failures.empty());
    }

    std::size_t total_seeds_completed = 0U;
    std::size_t total_swarm_seeds = 0U;
    CoverageCounters counters;
    for (WorkerStats const & ws: worker_stats) {
        total_seeds_completed += ws.seeds_completed;
        total_swarm_seeds += ws.swarm_seeds_executed;
        counters.mergeFrom(ws.counters);
    }

    REQUIRE(total_seeds_completed == num_seeds);

    if (!env.isExtendedOrSingleSeedRun(kDefaultSeeds, kDefaultPipelinesPerSeed) &&
        swarm_policy.swarm_seed_fraction < 1.0) {
        if (swarm_policy.swarm_seed_fraction > 0.0) {
            CHECK(total_swarm_seeds > 0U);
        }
        CHECK(counters.mode1_checked >= 150U);
        CHECK(counters.mode2_checked > 0U);
        CHECK(counters.metamorphic_checked >= 150U);
        CHECK(counters.law_m1_checks > 0U);
        CHECK(counters.law_m2_checks > 0U);
        CHECK(counters.distinct_transforms.size() >= 10U);
    }
}
