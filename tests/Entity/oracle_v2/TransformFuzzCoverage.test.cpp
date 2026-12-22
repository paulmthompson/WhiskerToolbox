/**
 * @file TransformFuzzCoverage.test.cpp
 * @brief Registry-driven `TransformsV2` auto-discovery completeness gate, single-transform
 *        Mode 1/Mode 2 contract & metamorphic coverage, and bounded 1-to-4 step pipeline fuzzer.
 */
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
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
#include "stochastic/FuzzRng.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using Neuralyzer::Entity::IdentityContract;
using Neuralyzer::Entity::Lineage::BitmaskSurvivor1To1;
using Neuralyzer::Entity::Lineage::OpInputEdge;
using Neuralyzer::Entity::Lineage::OpInputKind;
using Neuralyzer::Entity::OracleV2::captureIdentitySnapshotInto;
using Neuralyzer::Entity::OracleV2::containerElementCount;
using Neuralyzer::Entity::OracleV2::ContractTargetScope;
using Neuralyzer::Entity::OracleV2::defaultTransformFuzzCatalog;
using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
using Neuralyzer::Entity::OracleV2::synthesizeTransformPipeline;
using Neuralyzer::Entity::OracleV2::TombstoneLedger;
using Neuralyzer::Entity::OracleV2::TransformFuzzCatalog;
using Neuralyzer::Entity::OracleV2::TransformFuzzRule;
using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;
using Neuralyzer::Entity::OracleV2::verifyPipelineMetamorphicLineage;
using Neuralyzer::TestStochastic::HostedDataSlot;
using Neuralyzer::TestStochastic::kSeededWorkspaceFamilies;
using Neuralyzer::TestStochastic::randomIndex;
using Neuralyzer::TestStochastic::seedAllWorkspaceFamilies;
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
};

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
            try {
                if (TypeIndexMapper::containerToElement(*cont) == emeta->input_type) {
                    return fam;
                }
            } catch (std::exception const & ex) {
                (void) ex;
            }
        }
    }
    return std::nullopt;
}

/// Execute @p pipeline under Mode 1 (DerivedTransformMapping) + Laws M1/M2, plus Mode 2
/// (ManualInMemory protection + Derived InPlaceRevision) when output type matches input type.
void verifyPipelineModesAndLineage(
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
        CoverageCounters & counters) {
    std::string const src_key{src_slot.key};
    auto const src_var = dm.getDataVariant(src_key);
    EntityId const src_cid = dm.resolveDataKey(src_key);
    if (!src_var.has_value() || !src_cid.isValid()) {
        return;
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
        if (rule.mode2_in_place_contract != IdentityContract::InPlaceValueMutation) {
            mode2_contract = rule.mode2_in_place_contract;
        }
    }

    DataTypeVariant out_var;
    PipelineExecutionProvenance prov;
    try {
        out_var = executePipelineWithProvenance(*src_var, pipeline, prov);
    } catch (std::exception const & ex) {
        (void) ex;
        return;
    }

    // 1. Mode 1: Out-of-place DerivedTransformMapping
    std::string const out_key = "s4_out_" + std::to_string(++next_serial);
    TimeKey const src_tk = dm.getTimeKey(src_cid);
    VersionedEntityId const src_vid = snapshotHostedContainerVersion(dm, src_key);

    IdentitySnapshot before_m1;
    IdentitySnapshot after_m1;
    captureIdentitySnapshotInto(dm, before_m1);
    {
        commands::CommandGuard const guard;
        auto const w = dm.writeData(
                out_key,
                out_var,
                src_tk,
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::Derived});
        REQUIRE(w.status == ContainerWriteStatus::Success);
        std::vector<OpInputEdge> const in_edges{OpInputEdge{
                .source = src_vid,
                .kind = OpInputKind::DataContainer,
                .input_slot_idx = 0U}};
        (void) commitHostedPipelineOpNode(dm, out_key, in_edges, prov, 0U);
    }
    captureIdentitySnapshotInto(dm, after_m1);

    auto const m1_rep = verifyLiveContractTransition(
            dm,
            IdentityContract::DerivedTransformMapping,
            ContractTargetScope::forDerived(out_key, {src_key}, "Mode1[" + label + "]"),
            before_m1,
            after_m1,
            ledger);
    INFO(m1_rep.formatReport());
    REQUIRE(m1_rep.ok());
    ++counters.mode1_checked;
    for (std::string const & s: step_names) {
        counters.distinct_transforms.insert(s);
    }

    EntityId const out_cid = dm.resolveDataKey(out_key);
    REQUIRE(out_cid.isValid());

    // 2. Counterfactual Laws M1 & M2
    // Note: AnalogDifference operates on array-index neighbors rather than TimeFrameIndex steps,
    // so sparse irregular-stride AnalogTimeSeries ("ana_sparse") violate frame-unit WindowStencil.
    bool const skip_sparse_analog_metamorphic =
            (src_key == "ana_sparse" &&
             std::ranges::any_of(step_names, [](std::string const & s) {
                 return s == "AnalogDifference";
             }));
    if (!skip_metamorphic && !skip_sparse_analog_metamorphic) {
        auto const meta = verifyPipelineMetamorphicLineage(
                dm, pipeline, src_cid, out_cid, rng, max_metamorphic_samples);
        INFO(meta.formatReport());
        REQUIRE(meta.ok);
        ++counters.metamorphic_checked;
        counters.law_m1_checks += meta.law_m1_checks;
        counters.law_m2_checks += meta.law_m2_checks;
    }

    // 3. Mode 2: Same-type ManualInMemory protection + Derived InPlaceRevision
    if (out_type != src_slot.data_type) {
        return;
    }

    if (auto const orig = dm.entityRegistry()->containerOrigin(src_cid);
        orig.has_value() && *orig == ContainerOrigin::ManualInMemory) {
        DataTypeVariant probe;
        PipelineExecutionProvenance probe_prov;
        try {
            probe = executePipelineWithProvenance(*src_var, pipeline, probe_prov);
        } catch (std::exception const & ex) {
            (void) ex;
            probe = DataTypeVariant{};
        }
        bool const valid_probe = std::visit(
                [](auto const & p) -> bool { return static_cast<bool>(p); }, probe);
        if (valid_probe) {
            IdentitySnapshot before_prot;
            IdentitySnapshot after_prot;
            captureIdentitySnapshotInto(dm, before_prot);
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
            captureIdentitySnapshotInto(dm, after_prot);
            // Relative-time replacements (e.g., NormalizeDigitalEventSeriesRelative) fail storage
            // validation with InvalidInput before ProtectedManualOrigin; both must be atomic no-ops.
            bool const expected_rejection =
                    (prot_res.status == ContainerWriteStatus::ProtectedManualOrigin ||
                     prot_res.status == ContainerWriteStatus::InvalidInput);
            REQUIRE(expected_rejection);
            auto const prot_rep = verifyLiveContractTransition(
                    dm,
                    IdentityContract::IdentityInvariant,
                    ContractTargetScope::readOnly("Mode2Protected[" + label + "]"),
                    before_prot,
                    after_prot,
                    ledger);
            INFO(prot_rep.formatReport());
            REQUIRE(prot_rep.ok());
            if (prot_res.status == ContainerWriteStatus::ProtectedManualOrigin) {
                ++counters.mode2_protected_checked;
            }
        }
    }

    auto const derived_in = dm.getDataVariant(out_key);
    if (!derived_in.has_value()) {
        return;
    }
    std::size_t const before_count = containerElementCount(*derived_in);
    DataTypeVariant revised;
    PipelineExecutionProvenance rev_prov;
    try {
        revised = executePipelineWithProvenance(*derived_in, pipeline, rev_prov);
    } catch (std::exception const & ex) {
        (void) ex;
        return;
    }
    std::size_t const after_count = containerElementCount(revised);

    VersionedEntityId const before_vid = snapshotHostedContainerVersion(dm, out_key);
    IdentitySnapshot before_m2;
    IdentitySnapshot after_m2;
    captureIdentitySnapshotInto(dm, before_m2);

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
        return;
    }

    captureIdentitySnapshotInto(dm, after_m2);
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
    auto const m2_rep = verifyLiveContractTransition(
            dm, expected_m2, m2_scope, before_m2, after_m2, ledger);
    INFO(m2_rep.formatReport());
    REQUIRE(m2_rep.ok());
    ++counters.mode2_checked;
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
    IdentitySnapshot init_snap;
    captureIdentitySnapshotInto(dm, init_snap);
    (void) ledger.recordSnapshot(init_snap);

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

        verifyPipelineModesAndLineage(
                dm, ledger, *matched_slot, pipe, steps, *out_dm, catalog, rng, next_serial, 6U,
                counters);
    }

    CHECK(counters.mode1_checked >= 20U);
    CHECK(counters.mode2_checked >= 5U);
    CHECK(counters.mode2_protected_checked >= 5U);
    CHECK(counters.metamorphic_checked >= 20U);
    CHECK(counters.law_m1_checks > 0U);
    CHECK(counters.law_m2_checks > 0U);
}

TEST_CASE("ShadowOracle TransformsV2 - Bounded 1-to-4 step randomized pipeline contract & metamorphic fuzzer",
          "[Entity][ShadowOracle][TransformsV2][Metamorphic]") {
    auto const & catalog = defaultTransformFuzzCatalog();
    auto const eligibility = [&catalog](std::string_view const name) {
        TransformFuzzRule const rule = catalog.resolveRule(name);
        return !rule.skip_pipeline_fuzz && !rule.skip_metamorphic_replay && !rule.is_expensive;
    };

    CoverageCounters counters;
    constexpr std::size_t kNumSeeds = 15U;
    constexpr std::size_t kPipelinesPerSeed = 4U;

    for (std::size_t seed_idx = 0U; seed_idx < kNumSeeds; ++seed_idx) {
        std::mt19937_64 rng(0x5442'0000ULL + static_cast<std::uint64_t>(seed_idx) * 0x9E37'79B9ULL);
        std::uint64_t next_serial = 1U;

        DataManager dm;
        std::vector<HostedDataSlot> slots;
        {
            commands::CommandGuard const guard;
            (void) seedAllWorkspaceFamilies(dm, rng, next_serial, slots);
        }

        TombstoneLedger ledger;
        IdentitySnapshot init_snap;
        captureIdentitySnapshotInto(dm, init_snap);
        (void) ledger.recordSnapshot(init_snap);

        for (std::size_t p = 0U; p < kPipelinesPerSeed; ++p) {
            HostedDataSlot const & chosen = slots[randomIndex(rng, slots.size())];
            auto synth = synthesizeTransformPipeline(
                    chosen.data_type, dm, rng, next_serial, /*max_steps=*/4U,
                    /*prefer_mergeable_output=*/false, eligibility);
            if (!synth.has_value() || synth->step_names.empty()) {
                continue;
            }
            verifyPipelineModesAndLineage(
                    dm, ledger, chosen, synth->pipeline, synth->step_names, synth->output_data_type,
                    catalog, rng, next_serial, /*max_metamorphic_samples=*/4U, counters);
        }
    }

    CHECK(counters.mode1_checked >= 40U);
    CHECK(counters.mode2_checked > 0U);
    CHECK(counters.metamorphic_checked >= 40U);
    CHECK(counters.law_m1_checks > 0U);
    CHECK(counters.law_m2_checks > 0U);
    CHECK(counters.distinct_transforms.size() >= 10U);
}
