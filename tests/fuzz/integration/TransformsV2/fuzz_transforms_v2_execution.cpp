/**
 * @file fuzz_transforms_v2_execution.cpp
 * @brief Thin Google `FuzzTest` domain adapter over `tests/shared/stochastic/PipelineFuzzFixtures`
 *        executing `TransformsV2::TransformPipeline` under SanitizerCoverage + AddressSanitizer.
 */

#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/extension/PipelineDescriptorBuilder.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "stochastic/PipelineFuzzFixtures.hpp"

#include <fuzztest/fuzztest.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace Neuralyzer::TestStochastic;
using Neuralyzer::Transforms::V2::executePipelineWithProvenance;
using Neuralyzer::Transforms::V2::PipelineExecutionProvenance;
using Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson;
using Neuralyzer::Transforms::V2::Examples::savePipelineToJson;

auto samplePayloadDomain() {
    return fuzztest::StructOf<FuzzSamplePayload>(
            fuzztest::InRange<std::int64_t>(0, 560),
            fuzztest::Arbitrary<float>(),
            fuzztest::Arbitrary<float>(),
            fuzztest::InRange<std::uint8_t>(0, 16));
}

auto containerSpecDomain() {
    return fuzztest::StructOf<FuzzContainerSpec>(
            fuzztest::ElementOf(kSynthesizableContainerDataTypes),
            fuzztest::InRange<std::uint8_t>(0, 14),
            fuzztest::InRange<std::uint8_t>(1, 8),
            fuzztest::VectorOf(samplePayloadDomain()).WithMaxSize(32));
}

auto stepSpecDomain() {
    return fuzztest::StructOf<FuzzStepSpec>(
            fuzztest::Arbitrary<std::uint16_t>(),
            fuzztest::Arbitrary<bool>(),
            fuzztest::VectorOf(fuzztest::Arbitrary<double>()).WithMaxSize(12),
            fuzztest::VectorOf(fuzztest::Arbitrary<std::uint8_t>()).WithMaxSize(12));
}

auto preReductionSpecDomain() {
    return fuzztest::StructOf<FuzzPreReductionSpec>(
            fuzztest::Arbitrary<std::uint16_t>(),
            fuzztest::Arbitrary<std::uint8_t>(),
            fuzztest::VectorOf(fuzztest::Arbitrary<double>()).WithMaxSize(4));
}

void FuzzTypedPipelineExecution(
        FuzzContainerSpec const & root_spec,
        std::vector<FuzzStepSpec> const & step_specs) {
    DataTypeVariant const input = buildFuzzContainer(root_spec);
    auto const descriptor = decodeTypedPipelineDescriptor(input, step_specs);
    if (!descriptor.has_value()) {
        return;
    }

    auto loaded = loadPipelineFromJson(savePipelineToJson(*descriptor));
    if (!loaded) {
        return;
    }

    PipelineExecutionProvenance provenance{};
    auto result = executePipelineWithProvenance(input, loaded.value(), provenance);
    if (!result.has_value()) {
        return;
    }

    auto const err = verifyPipelineOutputAndProvenance(input, *result, provenance);
    EXPECT_FALSE(err.has_value()) << (err.has_value() ? *err : "");
}
FUZZ_TEST(TransformsV2ExecutionFuzz, FuzzTypedPipelineExecution)
        .WithDomains(
                containerSpecDomain(),
                fuzztest::VectorOf(stepSpecDomain()).WithMinSize(1).WithMaxSize(4));

void FuzzPreReductionBindingsExecution(
        FuzzContainerSpec const & root_spec,
        std::vector<FuzzPreReductionSpec> const & reductions,
        std::vector<FuzzStepSpec> const & step_specs) {
    DataTypeVariant const input = buildFuzzContainer(root_spec);
    auto const descriptor = decodeTypedPipelineDescriptor(input, step_specs, reductions);
    if (!descriptor.has_value()) {
        return;
    }

    auto loaded = loadPipelineFromJson(savePipelineToJson(*descriptor));
    if (!loaded) {
        return;
    }

    PipelineExecutionProvenance provenance{};
    auto result = executePipelineWithProvenance(input, loaded.value(), provenance);
    if (!result.has_value()) {
        return;
    }

    auto const err = verifyPipelineOutputAndProvenance(input, *result, provenance);
    EXPECT_FALSE(err.has_value()) << (err.has_value() ? *err : "");
}
FUZZ_TEST(TransformsV2ExecutionFuzz, FuzzPreReductionBindingsExecution)
        .WithDomains(
                containerSpecDomain(),
                fuzztest::VectorOf(preReductionSpecDomain()).WithMinSize(1).WithMaxSize(3),
                fuzztest::VectorOf(stepSpecDomain()).WithMinSize(1).WithMaxSize(2));

void FuzzArbitraryPipelineJsonExecute(
        std::string const & pipeline_json,
        FuzzContainerSpec const & root_spec) {
    auto loaded = loadPipelineFromJson(pipeline_json);
    if (!loaded) {
        return;
    }

    DataTypeVariant const input = buildFuzzContainer(root_spec);
    PipelineExecutionProvenance provenance{};
    auto result = executePipelineWithProvenance(input, loaded.value(), provenance);
    if (!result.has_value()) {
        return;
    }

    auto const err = verifyPipelineOutputAndProvenance(input, *result, provenance);
    EXPECT_FALSE(err.has_value()) << (err.has_value() ? *err : "");
}
FUZZ_TEST(TransformsV2ExecutionFuzz, FuzzArbitraryPipelineJsonExecute)
        .WithDomains(
                fuzztest::Arbitrary<std::string>().WithMaxSize(4096),
                containerSpecDomain())
        .WithSeeds(collectRegisteredUnaryPipelineJsonSeeds);

void FuzzContainerToScalarReductionExecution(
        FuzzContainerSpec const & root_spec,
        std::vector<FuzzStepSpec> const & step_specs,
        std::uint16_t const reduction_selector) {
    DataTypeVariant const input = buildFuzzContainer(root_spec);
    auto const descriptor = decodeTypedContainerToScalarDescriptor(
            Neuralyzer::TypeTraits::variantContainerTypeIndex(input),
            step_specs,
            reduction_selector);
    if (!descriptor.has_value()) {
        return;
    }

    auto loaded = loadPipelineFromJson(savePipelineToJson(*descriptor));
    if (!loaded) {
        return;
    }

    auto const round_tripped = Neuralyzer::Transforms::V2::exportPipelineToDescriptor(loaded.value());
    EXPECT_TRUE(round_tripped.has_value());

    auto const scalar = Neuralyzer::Gather::executeContainerPipelineToScalar(input, loaded.value());
    // Execution must either return a float (finite or NaN on empty slices) or a structured PipelineError
    static_cast<void>(scalar);
}
FUZZ_TEST(TransformsV2ExecutionFuzz, FuzzContainerToScalarReductionExecution)
        .WithDomains(
                containerSpecDomain(),
                fuzztest::VectorOf(stepSpecDomain()).WithMaxSize(2),
                fuzztest::Arbitrary<std::uint16_t>());

}// namespace
