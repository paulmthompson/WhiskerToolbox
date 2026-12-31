/**
 * @file fuzz_shadow_oracle_v2.cpp
 * @brief Coverage-guided Google `FuzzTest` target driving `ShadowOracle` v2 shrinkable action streams.
 *
 * Thin `FuzzTest` domain adapter over `Neuralyzer::Entity::OracleV2::executeFuzzActionStream`:
 * mutates and shrinks `std::vector<FuzzActionDescriptor>` sequences interleaving direct
 * `DataObject` method calls (`Buckets 0-5`), all `33 / 33` `CommandRegistry` commands, Copy-on-Write
 * view pins (`Law A3`), LIFO `undo()` pops (`Law A1`), and `TransformsV2` pipeline steps
 * (`Laws M1 & M2`) so multi-step violations automatically shrink to minimal 2-4 step reproducers.
 *
 * @note Test-only fuzz target (`ENABLE_FUZZ_TESTING=ON`); all oracle and workspace logic resides
 *       in `tests/Entity/oracle_v2/FuzzActionStreamInterpreter`.
 */

#include "oracle_v2/FuzzActionStreamInterpreter.hpp"

#include <fuzztest/fuzztest.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <tuple>
#include <vector>

namespace {

using Neuralyzer::Entity::OracleV2::executeFuzzActionStream;
using Neuralyzer::Entity::OracleV2::FuzzActionDescriptor;
using Neuralyzer::Entity::OracleV2::FuzzActionKind;

auto actionKindDomain() {
    return fuzztest::ElementOf<FuzzActionKind>({
            FuzzActionKind::DataObjectMethod,
            FuzzActionKind::RegisteredCommand,
            FuzzActionKind::PinCowView,
            FuzzActionKind::PopLifoUndo,
            FuzzActionKind::TransformPipelineStep,
    });
}

auto actionDescriptorDomain() {
    return fuzztest::StructOf<FuzzActionDescriptor>(
            actionKindDomain(),
            fuzztest::Arbitrary<std::uint16_t>(),
            fuzztest::Arbitrary<std::uint64_t>());
}

[[nodiscard]] std::vector<std::tuple<std::vector<FuzzActionDescriptor>, std::uint64_t>>
canonicalActionStreamSeeds() {
    return {
            {
                    {
                            {.kind = FuzzActionKind::PinCowView, .selector = 1U, .param_seed = 11ULL},
                            {.kind = FuzzActionKind::DataObjectMethod, .selector = 4U, .param_seed = 22ULL},
                            {.kind = FuzzActionKind::RegisteredCommand, .selector = 9U, .param_seed = 33ULL},
                            {.kind = FuzzActionKind::PopLifoUndo, .selector = 0U, .param_seed = 44ULL},
                    },
                    0x5348'4144'0001ULL,
            },
            {
                    {
                            {.kind = FuzzActionKind::TransformPipelineStep, .selector = 2U, .param_seed = 55ULL},
                            {.kind = FuzzActionKind::PinCowView, .selector = 3U, .param_seed = 66ULL},
                            {.kind = FuzzActionKind::RegisteredCommand, .selector = 21U, .param_seed = 77ULL},
                    },
                    0x5348'4144'0002ULL,
            },
    };
}

void ArbitraryActionStreamsPreserveContracts(
        std::vector<FuzzActionDescriptor> const & actions,
        std::uint64_t const workspace_seed) {
    auto const report = executeFuzzActionStream(actions, workspace_seed);
    EXPECT_TRUE(report.ok()) << report.formatReport();
}
FUZZ_TEST(ShadowOracleV2Fuzz, ArbitraryActionStreamsPreserveContracts)
        .WithDomains(
                fuzztest::VectorOf(actionDescriptorDomain()).WithMaxSize(40),
                fuzztest::Arbitrary<std::uint64_t>())
        .WithSeeds(canonicalActionStreamSeeds);

}// namespace
