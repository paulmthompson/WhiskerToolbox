/**
 * @file ParameterPerturbation.hpp
 * @brief ParameterSchema-driven tunable knob discovery, local sensitivity perturbation, and
 *        external TransformSensitivityRegistry overrides.
 *
 * Sits in the `Diagnostics` library *above* declarative `ParameterSchema` metadata to drive
 * Gotcha 9 researcher-degrees-of-freedom pipeline sensitivity auditing (`Step D3.2`).
 *
 * Architectural separation of concerns:
 * - `ParameterSchema` remains pure structural & constraint metadata with an open `FieldAnnotations` bag.
 * - `FieldTypes.hpp` attaches intrinsic quantity roles (`SampleRateHz` -> `PhysicalConstant`,
 *   `ChannelIndex` -> `StructuralSelector`, `RandomSeed` -> `RandomSeed`, `PositiveDouble` -> `PositiveScale`).
 * - `SobolSequence` (`Diagnostics/Sampling/SobolSequence.hpp`) provides pure `[0, 1)^D` quasi-random points.
 * - `ParameterPerturbation` discovers tunable numeric knobs (respecting intrinsic `FieldTypes` roles,
 *   optional `Diagnostics::FixedParameterTag` annotations, and caller-injected `excluded_json_paths`),
 *   supports both additive and multiplicative log-scale perturbation geometries, and allows coupled
 *   multi-parameter physics overrides via `TransformSensitivityRegistry` (e.g. `low_cut < high_cut < Nyquist`).
 */
#ifndef NEURALYZER_DIAGNOSTICS_SAMPLING_PARAMETER_PERTURBATION_HPP
#define NEURALYZER_DIAGNOSTICS_SAMPLING_PARAMETER_PERTURBATION_HPP

#include "ParameterSchema/FieldTypes.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Neuralyzer::Diagnostics {

/**
 * @brief Optional Diagnostics-owned annotation tag marking an untyped primitive field as fixed
 *        during sensitivity sweeps (attachable via `field.annotations.set(FixedParameterTag{})`).
 */
struct FixedParameterTag {};

/**
 * @brief Perturbation interpolation geometry for a single tunable numeric knob.
 */
enum class KnobPerturbationScale : std::uint8_t {
    Additive = 0,        ///< Linear neighborhood `[baseline - delta, baseline + delta]`
    MultiplicativeLog = 1///< Log-space symmetric ratio `[baseline / (1 + rel), baseline * (1 + rel)]`
};

/**
 * @brief Metadata for a single tunable numeric knob discovered in a baseline JSON object.
 */
struct PerturbableKnobDescriptor {
    /// Qualified JSON path (e.g. "alpha", "filter.cutoff_hz", "weights[0]").
    std::string json_path;
    /// True when the underlying schema type is an integer (`"int"`).
    bool is_integer = false;
    /// Perturbation interpolation geometry (additive vs. log-scale multiplicative).
    KnobPerturbationScale scale = KnobPerturbationScale::Additive;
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
 * @brief Window and exclusion policy defining local neighborhood widths around baseline values.
 */
struct PerturbationWindowOptions {
    /// Relative perturbation half-width around each baseline value (e.g. 0.10 for ±10%).
    double relative_half_width = 0.10;
    /// Absolute half-width used when `baseline_value == 0.0` and schema bounds do not define a finite span.
    double zero_baseline_fallback_delta = 0.10;
    /// Use log-space symmetric ratio bounds `[b / (1 + r), b * (1 + r)]` on `IntrinsicFieldRole::PositiveScale`.
    bool use_log_scale_for_positive_scales = true;
    /// Caller-injected JSON paths excluded from perturbation without modifying `ParameterSchema`
    /// (e.g. `{"pixel_size_um", "nested.hardware_gain"}`).
    std::unordered_set<std::string> excluded_json_paths{};
};

/**
 * @brief Configuration for `generateSobolPerturbations` quasi-Monte Carlo sweeps.
 */
struct SobolPerturbationOptions {
    /// Local perturbation window and exclusion policy (`±relative_half_width`).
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
 * branch matching `variant_discriminator` in @p baseline_json. Automatically excludes:
 * - Intrinsic `FieldTypes` roles `PhysicalConstant` (`SampleRateHz`), `StructuralSelector`
 *   (`ChannelIndex`), and `RandomSeed` (`RandomSeed`),
 * - Fields carrying `Diagnostics::FixedParameterTag` in `field.annotations`,
 * - Paths listed in `window.excluded_json_paths`,
 * - `is_bound`, `is_hidden`, `path_field_kind != PathFieldKind::None`, non-numeric strings/bools,
 *   and `allowed_values` / enum fields.
 */
[[nodiscard]] std::vector<PerturbableKnobDescriptor> discoverPerturbableKnobs(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        PerturbationWindowOptions const & window = {});

/**
 * @brief Map an arbitrary unit-hypercube point @p unit_coords in `[0, 1]^D` onto a single
 *        perturbed JSON string around @p baseline_json (Strategy-agnostic: Sobol, Morris OAT, LHS, PRNG).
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

/**
 * @brief Custom whole-struct perturbation adapter for operations with coupled cross-field physics
 *        (e.g. `BandpassParams` perturbing `(center_freq, bandwidth)` so `0 < low < high < Nyquist`).
 */
struct CustomPerturbationSpec {
    /// Number of independent unit-hypercube coordinates in `[0, 1]^D` consumed by `apply_fn`.
    std::size_t dimension = 0;

    /// Coordinate labels corresponding to `[0..dimension)` (used for Tornado variance attribution).
    std::vector<std::string> coordinate_names{};

    /// Map `(baseline_json, unit_coords[0..dimension), window)` -> valid perturbed JSON string.
    std::function<std::optional<std::string>(
            std::string const & baseline_json,
            std::span<double const> unit_coords,
            PerturbationWindowOptions const & window)>
            apply_fn{};
};

/**
 * @brief External sidecar registry ("typeclass" table) mapping operation / parameter-struct names
 *        to custom coupled perturbation policies, falling back to `ParameterSchema` + `FieldTypes`
 *        discovery for standard independent-knob operations.
 *
 * Allows `Diagnostics` to inject coupled physics constraints without `TransformsV2` or
 * `ParameterSchema` depending on `Diagnostics`.
 */
class TransformSensitivityRegistry {
public:
    TransformSensitivityRegistry() = default;

    /**
     * @brief Register or replace a custom whole-struct perturbation adapter for @p operation_key.
     */
    void registerCustomSpec(std::string operation_key, CustomPerturbationSpec spec);

    /**
     * @brief Look up a custom adapter for @p operation_key (`nullptr` if none registered).
     */
    [[nodiscard]] CustomPerturbationSpec const * findCustomSpec(
            std::string_view operation_key) const noexcept;

    /**
     * @brief Apply a `[0, 1]^D` draw using the registered custom spec for @p operation_key if
     *        present, or fall back to generic `applyUnitHypercubePerturbation(schema, ...)`.
     */
    [[nodiscard]] std::optional<std::string> applyOperationPerturbation(
            std::string_view operation_key,
            ParameterSchema const & schema,
            std::string const & baseline_json,
            std::span<double const> unit_coords,
            PerturbationWindowOptions const & window = {}) const;

    /**
     * @brief Generate `options.num_samples` Sobol draws for @p operation_key, dispatching to a
     *        custom coupled adapter when registered or generic `generateSobolPerturbations` otherwise.
     */
    [[nodiscard]] std::vector<std::string> generateOperationSobolPerturbations(
            std::string_view operation_key,
            ParameterSchema const & schema,
            std::string const & baseline_json,
            SobolPerturbationOptions const & options = {}) const;

private:
    std::unordered_map<std::string, CustomPerturbationSpec> _custom_specs;
};

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_SAMPLING_PARAMETER_PERTURBATION_HPP
