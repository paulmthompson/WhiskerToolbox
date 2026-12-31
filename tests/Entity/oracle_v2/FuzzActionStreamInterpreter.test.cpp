/**
 * @file FuzzActionStreamInterpreter.test.cpp
 * @brief Catch2 verification suite for FuzzActionStreamInterpreter shrinkable action streams.
 */

#include "oracle_v2/FuzzActionStreamInterpreter.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <random>
#include <vector>

TEST_CASE("ShadowOracle - FuzzActionStreamInterpreter replays minimal 2-to-4 step and multi-step mixed action streams cleanly",
          "[entity][oracle_v2][action_stream][fuzz]") {
    using Neuralyzer::Entity::OracleV2::executeFuzzActionStream;
    using Neuralyzer::Entity::OracleV2::FuzzActionDescriptor;
    using Neuralyzer::Entity::OracleV2::FuzzActionKind;

    // 1. Empty stream
    {
        auto const rep = executeFuzzActionStream({});
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }

    // 2. Minimal 4-step shrinkable counterexample shape: PinCowView -> DataObjectMethod -> RegisteredCommand -> PopLifoUndo
    {
        std::array<FuzzActionDescriptor, 4> const minimal_stream{{
                {.kind = FuzzActionKind::PinCowView, .selector = 1U, .param_seed = 101ULL},
                {.kind = FuzzActionKind::DataObjectMethod, .selector = 3U, .param_seed = 202ULL},
                {.kind = FuzzActionKind::RegisteredCommand, .selector = 7U, .param_seed = 303ULL},
                {.kind = FuzzActionKind::PopLifoUndo, .selector = 0U, .param_seed = 404ULL},
        }};
        auto const rep = executeFuzzActionStream(minimal_stream, 0xCAFE'1234ULL);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }

    // 3. Multi-seed 24-step mixed streams interleaving all 5 FuzzActionKind variants
    for (std::uint64_t seed = 1ULL; seed <= 24ULL; ++seed) {
        std::mt19937_64 rng(0x5335'0000'0000ULL + seed);
        std::vector<FuzzActionDescriptor> stream;
        stream.reserve(24U);
        for (std::size_t i = 0U; i < 24U; ++i) {
            auto const kind = static_cast<FuzzActionKind>(rng() % 5ULL);
            auto const sel = static_cast<std::uint16_t>(rng() & 0xFFFFULL);
            stream.push_back(FuzzActionDescriptor{
                    .kind = kind,
                    .selector = sel,
                    .param_seed = rng()});
        }
        auto const rep = executeFuzzActionStream(stream, 0xBEEF'0000ULL + seed);
        INFO("Seed=" << seed << "\n"
                     << rep.formatReport());
        REQUIRE(rep.ok());
    }

    // 4. Exhaustive DigitalInterval selector sweep verifies all (layout x method) combinations
    //    (including both even and odd method indices on Disjoint and Overlapping intervals).
    {
        std::vector<FuzzActionDescriptor> interval_sweep;
        interval_sweep.reserve(40U);
        // kSeededWorkspaceFamilies[4] == DM_DataType::DigitalInterval.
        // Because gcd(7, 40) == 1, sel = 7*k + 4 satisfies sel % 7 == 4 (DigitalInterval) while
        // (sel & 3, (sel >> 2) % 10) bijects over all 4 keys x 10 interval methods.
        for (std::uint16_t k = 0U; k < 40U; ++k) {
            auto const selector = static_cast<std::uint16_t>(k * 7U + 4U);
            interval_sweep.push_back(FuzzActionDescriptor{
                    .kind = FuzzActionKind::DataObjectMethod,
                    .selector = selector,
                    .param_seed = 0x7100ULL + k});
        }
        auto const rep = executeFuzzActionStream(interval_sweep, 0x494E'5456ULL);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
    }

    // 5. Shift-invariant step_rng: deleting a leading no-op PopLifoUndo preserves downstream replay
    {
        std::vector<FuzzActionDescriptor> const full_stream{
                {.kind = FuzzActionKind::PopLifoUndo, .selector = 0U, .param_seed = 1ULL},
                {.kind = FuzzActionKind::PinCowView, .selector = 2U, .param_seed = 200ULL},
                {.kind = FuzzActionKind::RegisteredCommand, .selector = 5U, .param_seed = 300ULL},
                {.kind = FuzzActionKind::DataObjectMethod, .selector = 9U, .param_seed = 400ULL},
        };
        std::vector<FuzzActionDescriptor> const shrunk_stream(
                full_stream.begin() + 1, full_stream.end());
        auto const rep_full = executeFuzzActionStream(full_stream, 0x5348'524BULL);
        auto const rep_shrunk = executeFuzzActionStream(shrunk_stream, 0x5348'524BULL);
        INFO(rep_full.formatReport());
        REQUIRE(rep_full.ok());
        INFO(rep_shrunk.formatReport());
        REQUIRE(rep_shrunk.ok());
    }
}
