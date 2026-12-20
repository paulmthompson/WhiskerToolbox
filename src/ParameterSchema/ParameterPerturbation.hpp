/**
 * @file ParameterPerturbation.hpp
 * @brief Quasi-Monte Carlo (Sobol) local parameter perturbation over ParameterSchema + JSON.
 *
 * Implements the production `LocalSobolHypercube(±x%)` sampler shared between ShadowOracle v2
 * (`Phase S3 Step S3a`) and Gotcha 9 researcher-degrees-of-freedom pipeline sensitivity auditing
 * (`Diagnostics Step D3.2`).
 *
 * Design guarantees:
 * - Zero Qt and zero DataManager dependencies; lightweight header without `<rfl.hpp>`.
 * - Automatically discovers tunable numeric knobs across top-level fields, `nested_schema` structs,
 *   active `variant_alternatives` branches, and numeric `std::vector` elements.
 * - Strictly excludes `is_bound`, `is_hidden`, `path_field_kind != PathFieldKind::None`,
 *   `semantic != SchemaFieldSemantic::PlainValue`, enum/allowed_values fields, and
 *   `is_physical_constant == true` hardware/unit constants.
 * - Clamps every perturbed coordinate to `[min_value, max_value]` (honoring `is_exclusive_min` /
 *   `is_exclusive_max`) and preserves exact JSON integer serialization for `"int"` schema fields.
 */
#ifndef NEURALYZER_V2_PARAMETER_PERTURBATION_HPP
#define NEURALYZER_V2_PARAMETER_PERTURBATION_HPP

#include "ParameterSchema/ParameterSchema.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace parameter_schema {

/**
 * @brief Metadata for a single tunable numeric knob discovered in a baseline JSON object.
 */
struct PerturbableKnobDescriptor {
    /// Qualified JSON path (e.g. "alpha", "filter.cutoff_hz", "weights[0]").
    std::string json_path;
    /// True when the underlying schema type is an integer (`"int"`).
    bool is_integer = false;
    /// Baseline numeric value extracted from `baseline_json`.
    double baseline_value = 0.0;
    /// Lower perturbation window bound after clamping to `[min_value, max_value]`.
    double window_min = 0.0;
    /// Upper perturbation window bound after clamping to `[min_value, max_value]`.
    double window_max = 0.0;
    /// Effective schema minimum (`-inf` if unconstrained).
    double schema_min = -std::numeric_limits<double>::infinity();
    /// Effective schema maximum (`+inf` if unconstrained).
    double schema_max = std::numeric_limits<double>::infinity();
};

/**
 * @brief Configuration for `LocalSobolHypercube` quasi-Monte Carlo parameter perturbation.
 */
struct SobolPerturbationOptions {
    /// Relative perturbation half-width around each baseline value (e.g. 0.10 for ±10%).
    double relative_half_width = 0.10;
    /// Absolute half-width used when `baseline_value == 0.0` and schema bounds do not define a finite span.
    double zero_baseline_fallback_delta = 0.10;
    /// Number of quasi-random Sobol draws to emit.
    std::size_t num_samples = 16;
    /// 1-based starting Sobol sequence index (index >= 1 avoids the unperturbed all-zero origin).
    std::uint32_t start_index = 1;
    /// Optional deterministic digital-shift scramble seed (`0` = canonical unscrambled Sobol sequence).
    std::uint64_t scramble_seed = 0;
};

/**
 * @brief Evaluate the `dimension`-th coordinate in `[0, 1)` of the `sample_index`-th Sobol point.
 *
 * Uses Joe & Kuo primitive polynomials and direction numbers for dimensions `0..16`, falling back
 * to low-discrepancy R-sequence / Weyl quasi-random coordinates for dimensions `>= 17`.
 *
 * @param sample_index Sequence index (`>= 1` recommended so interior points are sampled).
 * @param dimension    0-based knob dimension.
 * @param scramble_seed Optional SplitMix64 digital-shift XOR scramble seed (`0` = unscrambled).
 * @return Quasi-random coordinate strictly within `[0.0, 1.0)`.
 */
[[nodiscard]] double sobolCoordinate(
        std::uint32_t sample_index,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t dimension,
        std::uint64_t scramble_seed = 0) noexcept;

/**
 * @brief Discover all eligible tunable numeric knobs present in @p baseline_json under @p schema.
 *
 * Walks top-level fields, `nested_schema` sub-objects, and the active `variant_alternatives`
 * branch matching `variant_discriminator` in @p baseline_json. When @p baseline_json is `"{}"`
 * or omits fields with `default_value_json`, schema defaults are materialized prior to discovery.
 *
 * @param schema        ParameterSchema describing the struct.
 * @param baseline_json JSON object string for the baseline configuration.
 * @param options       Perturbation options controlling `relative_half_width` window calculation.
 * @return Ordered list of discovered tunable numeric knobs (empty if JSON is invalid or has 0 knobs).
 */
[[nodiscard]] std::vector<PerturbableKnobDescriptor> discoverPerturbableKnobs(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        SobolPerturbationOptions const & options = {});

/**
 * @brief Generate `options.num_samples` perturbed JSON parameter strings around @p baseline_json
 *        via a clamped `LocalSobolHypercube` sequence.
 *
 * Non-tunable fields (`is_physical_constant`, `is_bound`, `is_hidden`, paths, keys, strings,
 * booleans, enums) are preserved bit-for-bit identically across all emitted JSON strings.
 * If the schema has zero tunable numeric knobs, returns `options.num_samples` normalized copies
 * of @p baseline_json (or an empty vector if @p baseline_json fails JSON parsing).
 *
 * @param schema        ParameterSchema describing the struct.
 * @param baseline_json Baseline JSON parameter object string.
 * @param options       Sobol hypercube options (`±relative_half_width`, `num_samples`, `scramble_seed`).
 * @return Vector of perturbed JSON strings ready for `rfl::json::read<Params, rfl::DefaultIfMissing>`.
 */
[[nodiscard]] std::vector<std::string> generateSobolPerturbations(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        SobolPerturbationOptions const & options = {});

}// namespace parameter_schema

#endif// NEURALYZER_V2_PARAMETER_PERTURBATION_HPP
