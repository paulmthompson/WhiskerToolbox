/**
 * @file TransformFuzzCatalog.hpp
 * @brief Test-owned sidecar rules for registry-driven `TransformsV2` contract and metamorphic fuzzing.
 *
 * Maps registered `TransformsV2` element and container transform names to declarative
 * `IdentityContract` expectations and fuzzing eligibility rules without adding test-only enums or
 * flags to `ElementRegistry`, `TransformMetadata`, or `ContainerTransformMetadata`. Any new
 * single-input deterministic transform automatically resolves to `{DerivedTransformMapping,
 * InPlaceValueMutation}` by inspecting `ElementRegistry` metadata.
 *
 * @note Owns strictly test-side fuzz constraints and parameter bindings; transform execution,
 *       provenance recording, and temporal coupling stencils belong to `TransformsV2` and `Entity`.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_TRANSFORM_FUZZ_CATALOG_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_TRANSFORM_FUZZ_CATALOG_HPP

#include "oracle_v2/IdentityContract.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"

#include <string>
#include <string_view>
#include <unordered_map>

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Declarative test-side fuzzing and contract rule for one `TransformsV2` algorithm.
 */
struct TransformFuzzRule {
    /// True for multi-input transforms or transforms requiring external `PipelineValueStore` bindings.
    bool skip_pipeline_fuzz = false;

    /// True when deterministic counterfactual replay does not apply (`is_deterministic == false`).
    bool skip_metamorphic_replay = false;

    /// True when marked expensive (`metadata::is_expensive`) and skipped in default fast loops.
    bool is_expensive = false;

    /// Expected contract when writing to a new or replaced target container (Mode 1 / Mode 3).
    IdentityContract out_of_place_contract = IdentityContract::DerivedTransformMapping;

    /// Expected contract when revising a same-type derived container in place (Mode 2).
    IdentityContract mode2_in_place_contract = IdentityContract::InPlaceValueMutation;

    /// Optional field-level workspace binding overrides forwarded to `SchemaParamSynthesizer`.
    TestStochastic::FuzzFieldBindingMap param_bindings{};
};

/**
 * @brief Sidecar catalog storing per-transform rule overrides with automatic `ElementRegistry` fallback.
 */
class TransformFuzzCatalog {
public:
    /**
     * @brief Register or replace an explicit fuzz rule override for @p transform_name.
     */
    void setRuleOverride(std::string transform_name, TransformFuzzRule rule);

    /**
     * @brief Return `true` when @p transform_name has an explicit override entry in this catalog.
     */
    [[nodiscard]] bool hasExplicitOverride(std::string_view transform_name) const noexcept;

    /**
     * @brief Return the registered override if present, or synthesize the default rule from
     *        `ElementRegistry::instance()` metadata (`is_multi_input`, `is_deterministic`, `is_expensive`).
     */
    [[nodiscard]] TransformFuzzRule resolveRule(std::string_view transform_name) const;

private:
    struct TransparentStringHash {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
    };

    std::unordered_map<std::string, TransformFuzzRule, TransparentStringHash, std::equal_to<>>
            _overrides;
};

/**
 * @brief Return the canonical test-side sidecar catalog for `TransformsV2` auto-discovery fuzzing.
 */
[[nodiscard]] TransformFuzzCatalog const & defaultTransformFuzzCatalog();

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_TRANSFORM_FUZZ_CATALOG_HPP
