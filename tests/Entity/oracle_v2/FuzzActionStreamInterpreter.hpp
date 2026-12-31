/**
 * @file FuzzActionStreamInterpreter.hpp
 * @brief Shrinkable state-machine action stream interpreter over ShadowOracle v2 contracts and laws.
 *
 * Decouples stateful multi-step workspace fuzzing from any specific fuzzing framework by encoding
 * arbitrary interleaved sequences of `DataObject` method calls, `CommandRegistry` commands,
 * Copy-on-Write view pins, LIFO `undo()` pops, and `TransformsV2` pipeline executions as a flat
 * `std::span<FuzzActionDescriptor const>`. Both Catch2 regression suites and coverage-guided
 * Google `FuzzTest` targets (`fuzz_shadow_oracle_v2`) replay and shrink counterexample vectors
 * through `executeFuzzActionStream()`.
 *
 * @note Test-only verification interpreter under `tests/Entity/oracle_v2/`; carries zero
 *       GoogleTest or `FuzzTest` headers so Catch2 targets stay lightweight.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_FUZZ_ACTION_STREAM_INTERPRETER_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_FUZZ_ACTION_STREAM_INTERPRETER_HPP

#include "oracle_v2/IdentityContractVerifier.hpp"

#include <cstdint>
#include <span>

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief High-level operation category executed by one `FuzzActionDescriptor` step.
 */
enum class FuzzActionKind : std::uint8_t {
    DataObjectMethod = 0,    ///< Direct C++ method from `DataObjectMethodTable<T>` (Buckets 0-5)
    RegisteredCommand = 1,   ///< Enrolled `CommandRegistry` command via `executeSequence()` (33/33)
    PinCowView = 2,          ///< Pin a read-only Copy-on-Write view into `FrozenCowViewPool` (Law A3)
    PopLifoUndo = 3,         ///< Pop and verify top undoable `ICommand` via `undoCommand()` (Law A1)
    TransformPipelineStep = 4///< Execute synthesized `TransformsV2` pipeline + audit Laws M1 & M2
};

/**
 * @brief Self-contained, shrinkable action token replayed by `executeFuzzActionStream`.
 */
struct FuzzActionDescriptor {
    FuzzActionKind kind = FuzzActionKind::DataObjectMethod;
    std::uint16_t selector = 0;  ///< Modulo-mapped into active method, command, or container table
    std::uint64_t param_seed = 0;///< Deterministic sub-seed for parameter and pipeline synthesis
};

/**
 * @brief Replay an arbitrary shrinkable action stream against a fresh seeded workspace, verifying
 *        Bucket 0-6 transitions, Laws A1-A3, Laws M1-M2, and `validateEntityInvariants(dm)`.
 *
 * Halts immediately on the first contract, metamorphic, CoW-view, or registry invariant violation
 * and returns a `ContractVerificationReport` (`ok() == false`) naming the failing step index and
 * operation so coverage-guided fuzzers shrink failing streams to minimal 2-4 step reproducers.
 *
 * @param actions Ordered sequence of action descriptors to execute.
 * @param workspace_seed Deterministic seed used to populate the initial two-clock workspace.
 * @return `ContractVerificationReport` (`ok() == true` iff every step satisfied all active laws).
 */
[[nodiscard]] ContractVerificationReport executeFuzzActionStream(
        std::span<FuzzActionDescriptor const> actions,
        std::uint64_t workspace_seed = 0x5348'4144'4F57'5632ULL);

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_FUZZ_ACTION_STREAM_INTERPRETER_HPP
