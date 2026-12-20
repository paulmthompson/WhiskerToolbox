/**
 * @file ParameterPerturbation.hpp
 * @brief ParameterSchema-driven tunable knob discovery and local sensitivity perturbation.
 *
 * Sits in the `Diagnostics` library *above* declarative `ParameterSchema` metadata to drive
 * Gotcha 9 researcher-degrees-of-freedom pipeline sensitivity auditing (`Step D3.2`).
 *
 * Separation of concerns:
 * - `ParameterSchema` remains 100% declarative schema metadata.
 * - `SobolSequence` (`Diagnostics/Sampling/SobolSequence.hpp`) provides pure `[0, 1)^D` quasi-random points.
 * - `ParameterPerturbation` discovers tunable numeric knobs (`!is_physical_constant`, `!is_bound`,
 *   `!is_hidden`, `path_field_kind == None`, `semantic == PlainValue`), computes clamped `[lo, hi]`
 *   perturbation windows, and maps any `[0, 1)^D` unit-cube draw (Sobol, Morris OAT, LHS, or PRNG)
 *   onto type-safe JSON strings.
 */
#ifndef NEURALYZER_DIAGNOSTICS_SAMPLING_PARAMETER_PERTURBATION_HPP
#define NEURALYZER_DIAGNOSTICS_SAMPLING_PARAMETER_PERTURBATION_HPP

#include "ParameterSchema/ParameterSchema.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Neuralyzer::Diagnostics {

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
 * @brief Window configuration defining local neighborhood widths around baseline parameter values.
 */
struct PerturbationWindowOptions {
    /// Relative perturbation half-width around each baseline value (e.g. 0.10 for ±10%).
    double relative_half_width = 0.10;
    /// Absolute half-width used when `baseline_value == 0.0` and schema bounds do not define a finite span.
    double zero_baseline_fallback_delta = 0.10;
};

/**
 * @brief Configuration for `generateSobolPerturbations` quasi-Monte Carlo sweeps.
 */
struct SobolPerturbationOptions {
    /// Local perturbation window settings (`±relative_half_width`).
    PerturbationWindowOptions window{};
    /// Number of quasi-random Sobol draws to emit.
    std::size_t num_samples = 16;
    /// 1-based starting Sobol sequence index (`>= 1` avoids the unperturbed all-zero origin).
    std::uint32_t start_index = 1;
    /// Optional deterministic digital-shift scramble seed (`0` = canonical unscrambled Sobol sequence).
    std::uint64_t scramble_seed = 0;
};

/**
 * @brief Discover all eligible tunable numeric knobs present in @p baseline_json under @p schema.
 *
 * Walks top-level fields, `nested_schema` sub-objects, and the active `variant_alternatives`
 * branch matching `variant_discriminator` in @p baseline_json. Excludes `is_physical_constant`,
 * `is_bound`, `is_hidden`, `path_field_kind != PathFieldKind::None`,
 * `semantic != SchemaFieldSemantic::PlainValue`, and `allowed_values` / enum fields.
 */
[[nodiscard]] std::vector<PerturbableKnobDescriptor> discoverPerturbableKnobs(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        PerturbationWindowOptions const & window = {});

/**
 * @brief Map an arbitrary unit-hypercube point @p unit_coords in `[0, 1]^D` onto a single
 *        perturbed JSON string around @p baseline_json (Strategy-agnostic: Sobol, Morris OAT, LHS, PRNG).
 *
 * @param schema        Declarative ParameterSchema for the target struct.
 * @param baseline_json Baseline JSON parameter object string.
 * @param unit_coords   Unit coordinates in `[0, 1]` (must have `size() >= discovered knob count`).
 * @param window        Perturbation window options.
 * @return Perturbed JSON string, or `std::nullopt` if @p baseline_json fails JSON parsing or
 *         `unit_coords.size()` is smaller than the discovered knob count.
 */
[[nodiscard]] std::optional<std::string> applyUnitHypercubePerturbation(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        std::span<double const> unit_coords,
        PerturbationWindowOptions const & window = {});

/**
 * @brief Generate `options.num_samples` perturbed JSON parameter strings around @p baseline_json
 *        using the low-discrepancy Sobol sequence (`Diagnostics/Sampling/SobolSequence.hpp`).
 */
[[nodiscard]] std::vector<std::string> generateSobolPerturbations(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        SobolPerturbationOptions const & options = {});

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_SAMPLING_PARAMETER_PERTURBATION_HPP
