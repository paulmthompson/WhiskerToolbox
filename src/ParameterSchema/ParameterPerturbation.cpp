/**
 * @file ParameterPerturbation.cpp
 * @brief Implementation of Sobol quasi-Monte Carlo parameter perturbation over ParameterSchema.
 */
#include "ParameterSchema/ParameterPerturbation.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace parameter_schema {

namespace {

constexpr double kTwoPowMinus32 = 1.0 / 4294967296.0;// 2^-32

struct SobolPolySpec {
    std::uint8_t degree;
    std::uint8_t coeff_mask;
    std::array<std::uint8_t, 6> init_m;
};

// Primitive polynomials over GF(2) and odd initial direction numbers m_i < 2^i (Joe & Kuo 2008)
// covering dimensions 1..16 (dimension 0 is the base-2 radical inverse).
constexpr std::array<SobolPolySpec, 16> kSobolPolys = {{
        {.degree = 1, .coeff_mask = 0, .init_m = {1, 0, 0, 0, 0, 0}},
        {.degree = 2, .coeff_mask = 1, .init_m = {1, 3, 0, 0, 0, 0}},
        {.degree = 3, .coeff_mask = 1, .init_m = {1, 3, 1, 0, 0, 0}},
        {.degree = 3, .coeff_mask = 2, .init_m = {1, 1, 5, 0, 0, 0}},
        {.degree = 4, .coeff_mask = 1, .init_m = {1, 1, 3, 3, 0, 0}},
        {.degree = 4, .coeff_mask = 4, .init_m = {1, 3, 5, 13, 0, 0}},
        {.degree = 5, .coeff_mask = 2, .init_m = {1, 1, 5, 5, 17, 0}},
        {.degree = 5, .coeff_mask = 4, .init_m = {1, 3, 1, 7, 5, 0}},
        {.degree = 5, .coeff_mask = 7, .init_m = {1, 1, 7, 11, 19, 0}},
        {.degree = 5, .coeff_mask = 11, .init_m = {1, 3, 3, 9, 7, 0}},
        {.degree = 5, .coeff_mask = 13, .init_m = {1, 3, 7, 5, 29, 0}},
        {.degree = 5, .coeff_mask = 14, .init_m = {1, 1, 3, 13, 25, 0}},
        {.degree = 6, .coeff_mask = 1, .init_m = {1, 1, 3, 7, 21, 9}},
        {.degree = 6, .coeff_mask = 13, .init_m = {1, 1, 7, 13, 7, 35}},
        {.degree = 6, .coeff_mask = 16, .init_m = {1, 3, 5, 11, 27, 49}},
        {.degree = 6, .coeff_mask = 22, .init_m = {1, 3, 1, 15, 19, 53}},
}};

[[nodiscard]] constexpr std::array<std::uint32_t, 32> buildDirectionVectors(std::size_t dim) noexcept {
    std::array<std::uint32_t, 32> v{};
    if (dim == 0U) {
        for (std::uint32_t k = 1U; k <= 32U; ++k) {
            v[k - 1U] = std::uint32_t{1U} << (32U - k);
        }
        return v;
    }

    SobolPolySpec const & spec = kSobolPolys[dim - 1U];
    auto const s = static_cast<std::uint32_t>(spec.degree);
    for (std::uint32_t k = 1U; k <= s; ++k) {
        v[k - 1U] = static_cast<std::uint32_t>(spec.init_m[k - 1U]) << (32U - k);
    }
    for (std::uint32_t k = s + 1U; k <= 32U; ++k) {
        std::uint32_t next_v = v[k - s - 1U] ^ (v[k - s - 1U] >> s);
        for (std::uint32_t j = 1U; j < s; ++j) {
            std::uint32_t const bit = (static_cast<std::uint32_t>(spec.coeff_mask) >> (s - 1U - j)) & 1U;
            if (bit != 0U) {
                next_v ^= v[k - j - 1U];
            }
        }
        v[k - 1U] = next_v;
    }
    return v;
}

constexpr auto buildAllSobolTables() noexcept {
    std::array<std::array<std::uint32_t, 32>, 17> tables{};
    for (std::size_t d = 0U; d < tables.size(); ++d) {
        tables[d] = buildDirectionVectors(d);
    }
    return tables;
}

constexpr auto kSobolDirectionTables = buildAllSobolTables();

[[nodiscard]] constexpr std::uint32_t splitMix32(
        std::uint64_t seed,
        std::size_t dimension) noexcept {
    std::uint64_t z = seed + 0x9E3779B97F4A7C15ULL * (static_cast<std::uint64_t>(dimension) + 1ULL);
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    z = z ^ (z >> 31U);
    return static_cast<std::uint32_t>(z >> 32U);
}

[[nodiscard]] bool isScalarNumericType(std::string const & type_name) noexcept {
    return type_name == "float" || type_name == "double" || type_name == "int";
}

[[nodiscard]] bool isEligibleKnobField(ParameterFieldDescriptor const & field) noexcept {
    if (field.is_bound || field.is_hidden || field.is_physical_constant) {
        return false;
    }
    if (field.path_field_kind != PathFieldKind::None) {
        return false;
    }
    if (field.semantic != SchemaFieldSemantic::PlainValue) {
        return false;
    }
    if (!field.is_variant && !field.allowed_values.empty()) {
        return false;
    }
    return true;
}

[[nodiscard]] std::optional<double> readGenericNumber(rfl::Generic const & g) {
    return std::visit(
            [](auto const & v) -> std::optional<double> {
                using V = std::decay_t<decltype(v)>;
                if constexpr (std::is_arithmetic_v<V> && !std::is_same_v<V, bool>) {
                    return static_cast<double>(v);
                }
                return std::nullopt;
            },
            g.get());
}

[[nodiscard]] rfl::Generic makeClampedIntegerGeneric(double rounded_val) noexcept {
    constexpr auto kMinInt = static_cast<double>(std::numeric_limits<int>::min());
    constexpr auto kMaxInt = static_cast<double>(std::numeric_limits<int>::max());
    double const safe = std::clamp(rounded_val, kMinInt, kMaxInt);
    return rfl::Generic{static_cast<int>(std::llround(safe))};
}

struct JsonPathStep {
    bool is_array_index = false;
    std::string field_name{};
    std::size_t array_index = 0;
};

struct KnobBinding {
    PerturbableKnobDescriptor descriptor;
    std::vector<JsonPathStep> access_path;
};

void computeClampedWindow(
        ParameterFieldDescriptor const & field,
        bool is_integer,
        double baseline,
        SobolPerturbationOptions const & options,
        PerturbableKnobDescriptor & out_desc) noexcept {
    double schema_min = -std::numeric_limits<double>::infinity();
    double schema_max = std::numeric_limits<double>::infinity();

    if (field.min_value.has_value()) {
        if (is_integer) {
            schema_min = field.is_exclusive_min
                                 ? (std::floor(*field.min_value) + 1.0)
                                 : std::ceil(*field.min_value);
        } else {
            double const eps = std::max(1e-7, std::abs(*field.min_value) * 1e-6);
            schema_min = field.is_exclusive_min ? (*field.min_value + eps) : *field.min_value;
        }
    }

    if (field.max_value.has_value()) {
        if (is_integer) {
            schema_max = field.is_exclusive_max
                                 ? (std::ceil(*field.max_value) - 1.0)
                                 : std::floor(*field.max_value);
        } else {
            double const eps = std::max(1e-7, std::abs(*field.max_value) * 1e-6);
            schema_max = field.is_exclusive_max ? (*field.max_value - eps) : *field.max_value;
        }
    }

    if (schema_min > schema_max) {
        std::swap(schema_min, schema_max);
    }

    double const rel = std::max(0.0, options.relative_half_width);
    double delta = 0.0;
    if (std::abs(baseline) > 1e-12) {
        delta = std::abs(baseline) * rel;
    } else if (std::isfinite(schema_min) && std::isfinite(schema_max) && schema_max > schema_min) {
        delta = (schema_max - schema_min) * rel;
    } else {
        delta = std::max(0.0, options.zero_baseline_fallback_delta);
    }

    double lo = std::max(baseline - delta, schema_min);
    double hi = std::min(baseline + delta, schema_max);
    if (lo > hi) {
        double const clamped_base = std::clamp(baseline, schema_min, schema_max);
        lo = clamped_base;
        hi = clamped_base;
    }

    out_desc.is_integer = is_integer;
    out_desc.baseline_value = baseline;
    out_desc.window_min = lo;
    out_desc.window_max = hi;
    out_desc.schema_min = schema_min;
    out_desc.schema_max = schema_max;
}

// NOLINTNEXTLINE(misc-no-recursion)
void setGenericAtPath(
        rfl::Generic & current,
        std::span<JsonPathStep const> steps,
        rfl::Generic replacement);

// NOLINTNEXTLINE(misc-no-recursion)
void setObjectFieldAtPath(
        rfl::Generic::Object & obj,
        std::span<JsonPathStep const> steps,
        rfl::Generic replacement) {
    if (steps.empty() || steps.front().is_array_index) {
        return;
    }
    std::string const & target_key = steps.front().field_name;
    for (auto & [k, v]: obj) {
        if (k == target_key) {
            if (steps.size() == 1U) {
                v = std::move(replacement);
            } else {
                setGenericAtPath(v, steps.subspan(1U), std::move(replacement));
            }
            return;
        }
    }
}

// NOLINTNEXTLINE(misc-no-recursion)
void setGenericAtPath(
        rfl::Generic & current,
        std::span<JsonPathStep const> steps,
        rfl::Generic replacement) {
    if (steps.empty()) {
        current = std::move(replacement);
        return;
    }
    if (steps.front().is_array_index) {
        auto const * arr_const = std::get_if<rfl::Generic::Array>(&current.get());
        if (arr_const == nullptr || steps.front().array_index >= arr_const->size()) {
            return;
        }
        rfl::Generic::Array arr_copy = *arr_const;
        setGenericAtPath(
                arr_copy[steps.front().array_index],
                steps.subspan(1U),
                std::move(replacement));
        current = rfl::Generic{std::move(arr_copy)};
        return;
    }

    auto const * obj_const = std::get_if<rfl::Generic::Object>(&current.get());
    if (obj_const == nullptr) {
        return;
    }
    rfl::Generic::Object obj_copy = *obj_const;
    setObjectFieldAtPath(obj_copy, steps, std::move(replacement));
    current = rfl::Generic{std::move(obj_copy)};
}

/**
 * @brief Materialize omitted non-optional defaults from `default_value_json`, normalize `"int"`
 *        slots so `rfl::json::write` emits integer tokens (not `1000.0`), and collect path
 *        bindings to all eligible numeric knob slots inside `obj`.
 */
// NOLINTNEXTLINE(misc-no-recursion)
[[nodiscard]] rfl::Generic::Object normalizeAndDiscoverTree(
        ParameterSchema const & schema,
        rfl::Generic::Object const & in_obj,
        std::string const & prefix,
        std::vector<JsonPathStep> const & current_steps,
        SobolPerturbationOptions const & options,
        std::vector<KnobBinding> & out_knobs) {
    rfl::Generic::Object obj = in_obj;

    for (ParameterFieldDescriptor const & field: schema.fields) {
        rfl::Generic * slot_ptr = nullptr;
        for (auto & [k, v]: obj) {
            if (k == field.name) {
                slot_ptr = &v;
                break;
            }
        }

        auto const & def_json = field.default_value_json;
        if (slot_ptr == nullptr && !field.is_optional && def_json.has_value()) {
            auto parsed_def = rfl::json::read<rfl::Generic>(*def_json);
            if (parsed_def) {
                obj[field.name] = std::move(*parsed_def);
                for (auto & [k, v]: obj) {
                    if (k == field.name) {
                        slot_ptr = &v;
                        break;
                    }
                }
            }
        }

        if (slot_ptr == nullptr) {
            continue;
        }
        if (std::holds_alternative<std::nullopt_t>(slot_ptr->get())) {
            continue;
        }

        std::string const path = prefix.empty() ? field.name : (prefix + "." + field.name);
        std::vector<JsonPathStep> field_steps = current_steps;
        field_steps.push_back(JsonPathStep{.is_array_index = false, .field_name = field.name});

        // Normalize all integer schema fields (including physical constants!) so rfl::json::write
        // never emits "1000.0" for an int member.
        if (!field.is_vector && field.type_name == "int") {
            if (auto const num = readGenericNumber(*slot_ptr)) {
                *slot_ptr = makeClampedIntegerGeneric(*num);
            }
        } else if (field.is_vector && field.vector_element_type == "int") {
            if (auto const * arr = std::get_if<rfl::Generic::Array>(&slot_ptr->get())) {
                rfl::Generic::Array norm_arr = *arr;
                for (rfl::Generic & elem: norm_arr) {
                    if (auto const num = readGenericNumber(elem)) {
                        elem = makeClampedIntegerGeneric(*num);
                    }
                }
                *slot_ptr = rfl::Generic{std::move(norm_arr)};
            }
        }

        // Recurse into plain nested structs
        if (field.type_name == "struct" && field.nested_schema) {
            if (auto const * sub_obj = std::get_if<rfl::Generic::Object>(&slot_ptr->get())) {
                if (isEligibleKnobField(field)) {
                    rfl::Generic::Object norm_sub = normalizeAndDiscoverTree(
                            *field.nested_schema,
                            *sub_obj,
                            path,
                            field_steps,
                            options,
                            out_knobs);
                    *slot_ptr = rfl::Generic{std::move(norm_sub)};
                }
            }
            continue;
        }

        // Recurse into active variant branch matching variant_discriminator
        if (field.is_variant && !field.variant_alternatives.empty()) {
            if (auto const * sub_obj = std::get_if<rfl::Generic::Object>(&slot_ptr->get())) {
                if (isEligibleKnobField(field)) {
                    std::string active_tag;
                    for (auto const & [k, v]: *sub_obj) {
                        if (k == field.variant_discriminator) {
                            if (auto const * s = std::get_if<std::string>(&v.get())) {
                                active_tag = *s;
                            }
                            break;
                        }
                    }
                    for (VariantAlternative const & alt: field.variant_alternatives) {
                        if (alt.tag == active_tag && alt.schema) {
                            rfl::Generic::Object norm_sub = normalizeAndDiscoverTree(
                                    *alt.schema,
                                    *sub_obj,
                                    path,
                                    field_steps,
                                    options,
                                    out_knobs);
                            *slot_ptr = rfl::Generic{std::move(norm_sub)};
                            break;
                        }
                    }
                }
            }
            continue;
        }

        if (!isEligibleKnobField(field)) {
            continue;
        }

        if (field.is_vector && isScalarNumericType(field.vector_element_type)) {
            if (auto const * arr = std::get_if<rfl::Generic::Array>(&slot_ptr->get())) {
                bool const elem_is_int = (field.vector_element_type == "int");
                for (std::size_t idx = 0U; idx < arr->size(); ++idx) {
                    if (auto const num = readGenericNumber((*arr)[idx])) {
                        PerturbableKnobDescriptor desc;
                        desc.json_path = path + "[" + std::to_string(idx) + "]";
                        computeClampedWindow(field, elem_is_int, *num, options, desc);
                        std::vector<JsonPathStep> elem_steps = field_steps;
                        elem_steps.push_back(
                                JsonPathStep{.is_array_index = true, .array_index = idx});
                        out_knobs.push_back(KnobBinding{
                                .descriptor = std::move(desc),
                                .access_path = std::move(elem_steps)});
                    }
                }
            }
            continue;
        }

        if (!field.is_vector && isScalarNumericType(field.type_name)) {
            if (auto const num = readGenericNumber(*slot_ptr)) {
                bool const is_int = (field.type_name == "int");
                PerturbableKnobDescriptor desc;
                desc.json_path = path;
                computeClampedWindow(field, is_int, *num, options, desc);
                out_knobs.push_back(KnobBinding{
                        .descriptor = std::move(desc),
                        .access_path = std::move(field_steps)});
            }
        }
    }

    return obj;
}

}// namespace

double sobolCoordinate(
        std::uint32_t sample_index,// NOLINT(bugprone-easily-swappable-parameters)
        std::size_t dimension,
        std::uint64_t scramble_seed) noexcept {
    if (dimension < kSobolDirectionTables.size()) {
        auto const & v = kSobolDirectionTables[dimension];
        std::uint32_t acc = 0U;
        std::uint32_t n = sample_index;
        std::size_t bit_idx = 0U;
        while (n != 0U && bit_idx < 32U) {
            if ((n & 1U) != 0U) {
                acc ^= v[bit_idx];
            }
            n >>= 1U;
            ++bit_idx;
        }
        if (scramble_seed != 0ULL) {
            acc ^= splitMix32(scramble_seed, dimension);
        }
        return static_cast<double>(acc) * kTwoPowMinus32;
    }

    double const alpha = std::fmod(
            0.6180339887498948482 * static_cast<double>((dimension * 131U) + 17U),
            1.0);
    double const shift =
            (scramble_seed != 0ULL)
                    ? (static_cast<double>(splitMix32(scramble_seed, dimension)) * kTwoPowMinus32)
                    : 0.0;
    double const raw = std::fmod((static_cast<double>(sample_index) * alpha) + shift, 1.0);
    return (raw < 0.0) ? (raw + 1.0) : raw;
}

std::vector<PerturbableKnobDescriptor> discoverPerturbableKnobs(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        SobolPerturbationOptions const & options) {
    std::string const input = baseline_json.empty() ? "{}" : baseline_json;
    auto parsed = rfl::json::read<rfl::Generic>(input);
    if (!parsed) {
        return {};
    }
    auto const * obj = std::get_if<rfl::Generic::Object>(&parsed->get());
    if (obj == nullptr) {
        return {};
    }

    std::vector<KnobBinding> bindings;
    (void) normalizeAndDiscoverTree(schema, *obj, {}, {}, options, bindings);

    std::vector<PerturbableKnobDescriptor> out;
    out.reserve(bindings.size());
    for (KnobBinding & b: bindings) {
        out.push_back(std::move(b.descriptor));
    }
    return out;
}

std::vector<std::string> generateSobolPerturbations(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        SobolPerturbationOptions const & options) {
    if (options.num_samples == 0U) {
        return {};
    }

    std::string const input = baseline_json.empty() ? "{}" : baseline_json;
    auto parsed = rfl::json::read<rfl::Generic>(input);
    if (!parsed) {
        return {};
    }
    auto const * obj = std::get_if<rfl::Generic::Object>(&parsed->get());
    if (obj == nullptr) {
        return {};
    }

    std::vector<KnobBinding> bindings;
    rfl::Generic::Object working_obj =
            normalizeAndDiscoverTree(schema, *obj, {}, {}, options, bindings);

    std::vector<std::string> samples;
    samples.reserve(options.num_samples);

    if (bindings.empty()) {
        std::string const normalized = rfl::json::write(rfl::Generic{std::move(working_obj)});
        samples.assign(options.num_samples, normalized);
        return samples;
    }

    for (std::size_t s = 0U; s < options.num_samples; ++s) {
        auto const seq_idx = static_cast<std::uint32_t>(options.start_index + s);
        for (std::size_t d = 0U; d < bindings.size(); ++d) {
            KnobBinding const & knob = bindings[d];
            double const u = sobolCoordinate(seq_idx, d, options.scramble_seed);
            double const val = knob.descriptor.window_min +
                               (u * (knob.descriptor.window_max - knob.descriptor.window_min));
            rfl::Generic next_val =
                    knob.descriptor.is_integer
                            ? makeClampedIntegerGeneric(std::clamp(
                                      std::round(val),
                                      knob.descriptor.schema_min,
                                      knob.descriptor.schema_max))
                            : rfl::Generic{std::clamp(
                                      val,
                                      knob.descriptor.schema_min,
                                      knob.descriptor.schema_max)};
            setObjectFieldAtPath(working_obj, knob.access_path, std::move(next_val));
        }
        samples.push_back(rfl::json::write(rfl::Generic{working_obj}));
    }

    return samples;
}

}// namespace parameter_schema
