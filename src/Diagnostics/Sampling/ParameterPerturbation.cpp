/**
 * @file ParameterPerturbation.cpp
 * @brief Implementation of ParameterSchema-driven knob discovery, intrinsic FieldTypes handling,
 *        and TransformSensitivityRegistry custom overrides.
 */
#include "Diagnostics/Sampling/ParameterPerturbation.hpp"

#include "Diagnostics/Sampling/SobolSequence.hpp"

#include <algorithm>
#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace Neuralyzer::Diagnostics {

namespace {

[[nodiscard]] bool isScalarNumericType(std::string const & type_name) noexcept {
    return type_name == "float" || type_name == "double" || type_name == "int";
}

[[nodiscard]] bool isIntrinsicNonTunableRole(ParameterFieldDescriptor const & field) noexcept {
    using parameter_schema::IntrinsicFieldRole;
    using parameter_schema::IntrinsicFieldRoleTag;

    if (field.annotations.has<FixedParameterTag>()) {
        return true;
    }
    auto const * role_tag = field.annotations.get<IntrinsicFieldRoleTag>();
    if (role_tag == nullptr) {
        return false;
    }
    switch (role_tag->role) {
        case IntrinsicFieldRole::PhysicalConstant:
        case IntrinsicFieldRole::StructuralSelector:
        case IntrinsicFieldRole::RandomSeed:
            return true;
        case IntrinsicFieldRole::PositiveScale:
            return false;
    }
    return false;
}

[[nodiscard]] bool isPositiveScaleField(ParameterFieldDescriptor const & field) noexcept {
    using parameter_schema::IntrinsicFieldRole;
    using parameter_schema::IntrinsicFieldRoleTag;

    auto const * role_tag = field.annotations.get<IntrinsicFieldRoleTag>();
    return role_tag != nullptr && role_tag->role == IntrinsicFieldRole::PositiveScale;
}

[[nodiscard]] bool isEligibleKnobField(
        ParameterFieldDescriptor const & field,
        std::string const & json_path,
        PerturbationWindowOptions const & window) noexcept {
    if (field.is_bound || field.is_hidden || isIntrinsicNonTunableRole(field)) {
        return false;
    }
    if (window.excluded_json_paths.contains(json_path)) {
        return false;
    }
    if (field.path_field_kind != PathFieldKind::None) {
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
        PerturbationWindowOptions const & window,
        PerturbableKnobDescriptor & out_desc) noexcept {
    double schema_min = -std::numeric_limits<double>::infinity();
    double schema_max = std::numeric_limits<double>::infinity();

    if (field.min_value.has_value()) {
        if (is_integer) {
            schema_min = field.is_exclusive_min ? (std::floor(*field.min_value) + 1.0)
                                                : std::ceil(*field.min_value);
        } else {
            double const eps = std::max(1e-7, std::abs(*field.min_value) * 1e-6);
            schema_min = field.is_exclusive_min ? (*field.min_value + eps) : *field.min_value;
        }
    }

    if (field.max_value.has_value()) {
        if (is_integer) {
            schema_max = field.is_exclusive_max ? (std::ceil(*field.max_value) - 1.0)
                                                : std::floor(*field.max_value);
        } else {
            double const eps = std::max(1e-7, std::abs(*field.max_value) * 1e-6);
            schema_max = field.is_exclusive_max ? (*field.max_value - eps) : *field.max_value;
        }
    }

    if (schema_min > schema_max) {
        std::swap(schema_min, schema_max);
    }

    double const rel = std::max(0.0, window.relative_half_width);
    bool const use_log = !is_integer &&
                         window.use_log_scale_for_positive_scales &&
                         isPositiveScaleField(field) &&
                         baseline > 1e-12;

    double lo = baseline;
    double hi = baseline;
    if (use_log) {
        double const factor = 1.0 + rel;
        lo = std::max({baseline / factor, 1e-12, schema_min});
        hi = std::min(baseline * factor, schema_max);
        out_desc.scale = KnobPerturbationScale::MultiplicativeLog;
    } else {
        double delta = 0.0;
        if (std::abs(baseline) > 1e-12) {
            delta = std::abs(baseline) * rel;
        } else if (std::isfinite(schema_min) && std::isfinite(schema_max) &&
                   schema_max > schema_min) {
            delta = (schema_max - schema_min) * rel;
        } else {
            delta = std::max(0.0, window.zero_baseline_fallback_delta);
        }
        lo = std::max(baseline - delta, schema_min);
        hi = std::min(baseline + delta, schema_max);
        out_desc.scale = KnobPerturbationScale::Additive;
    }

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

// NOLINTNEXTLINE(misc-no-recursion)
[[nodiscard]] rfl::Generic::Object normalizeAndDiscoverTree(
        ParameterSchema const & schema,
        rfl::Generic::Object const & in_obj,
        std::string const & prefix,
        std::vector<JsonPathStep> const & current_steps,
        PerturbationWindowOptions const & window,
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

        if (slot_ptr == nullptr || std::holds_alternative<std::nullopt_t>(slot_ptr->get())) {
            continue;
        }

        std::string const path = prefix.empty() ? field.name : (prefix + "." + field.name);
        std::vector<JsonPathStep> field_steps = current_steps;
        field_steps.push_back(JsonPathStep{.is_array_index = false, .field_name = field.name});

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

        if (field.type_name == "struct" && field.nested_schema) {
            if (auto const * sub_obj = std::get_if<rfl::Generic::Object>(&slot_ptr->get())) {
                if (isEligibleKnobField(field, path, window)) {
                    rfl::Generic::Object norm_sub = normalizeAndDiscoverTree(
                            *field.nested_schema,
                            *sub_obj,
                            path,
                            field_steps,
                            window,
                            out_knobs);
                    *slot_ptr = rfl::Generic{std::move(norm_sub)};
                }
            }
            continue;
        }

        if (field.is_variant && !field.variant_alternatives.empty()) {
            if (auto const * sub_obj = std::get_if<rfl::Generic::Object>(&slot_ptr->get())) {
                if (isEligibleKnobField(field, path, window)) {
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
                                    window,
                                    out_knobs);
                            *slot_ptr = rfl::Generic{std::move(norm_sub)};
                            break;
                        }
                    }
                }
            }
            continue;
        }

        if (!isEligibleKnobField(field, path, window)) {
            continue;
        }

        if (field.is_vector && isScalarNumericType(field.vector_element_type)) {
            if (auto const * arr = std::get_if<rfl::Generic::Array>(&slot_ptr->get())) {
                bool const elem_is_int = (field.vector_element_type == "int");
                for (std::size_t idx = 0U; idx < arr->size(); ++idx) {
                    std::string const elem_path = path + "[" + std::to_string(idx) + "]";
                    if (window.excluded_json_paths.contains(elem_path)) {
                        continue;
                    }
                    if (auto const num = readGenericNumber((*arr)[idx])) {
                        PerturbableKnobDescriptor desc;
                        desc.json_path = elem_path;
                        computeClampedWindow(field, elem_is_int, *num, window, desc);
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
                computeClampedWindow(field, is_int, *num, window, desc);
                out_knobs.push_back(KnobBinding{
                        .descriptor = std::move(desc),
                        .access_path = std::move(field_steps)});
            }
        }
    }

    return obj;
}

void writeUnitPointIntoWorkingObject(
        std::span<KnobBinding const> bindings,
        std::span<double const> unit_coords,
        rfl::Generic::Object & working_obj) {
    for (std::size_t d = 0U; d < bindings.size(); ++d) {
        KnobBinding const & knob = bindings[d];
        double const u = std::clamp(unit_coords[d], 0.0, 1.0);
        double val = knob.descriptor.window_min;
        if (knob.descriptor.scale == KnobPerturbationScale::MultiplicativeLog &&
            knob.descriptor.window_min > 0.0 &&
            knob.descriptor.window_max > knob.descriptor.window_min) {
            double const log_lo = std::log(knob.descriptor.window_min);
            double const log_hi = std::log(knob.descriptor.window_max);
            val = std::exp(log_lo + (u * (log_hi - log_lo)));
        } else {
            val = knob.descriptor.window_min +
                  (u * (knob.descriptor.window_max - knob.descriptor.window_min));
        }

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
}

}// namespace

std::vector<PerturbableKnobDescriptor> discoverPerturbableKnobs(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        PerturbationWindowOptions const & window) {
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
    (void) normalizeAndDiscoverTree(schema, *obj, {}, {}, window, bindings);

    std::vector<PerturbableKnobDescriptor> out;
    out.reserve(bindings.size());
    for (KnobBinding & b: bindings) {
        out.push_back(std::move(b.descriptor));
    }
    return out;
}

std::optional<std::string> applyUnitHypercubePerturbation(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        std::span<double const> unit_coords,
        PerturbationWindowOptions const & window) {
    std::string const input = baseline_json.empty() ? "{}" : baseline_json;
    auto parsed = rfl::json::read<rfl::Generic>(input);
    if (!parsed) {
        return std::nullopt;
    }
    auto const * obj = std::get_if<rfl::Generic::Object>(&parsed->get());
    if (obj == nullptr) {
        return std::nullopt;
    }

    std::vector<KnobBinding> bindings;
    rfl::Generic::Object working_obj =
            normalizeAndDiscoverTree(schema, *obj, {}, {}, window, bindings);
    if (unit_coords.size() < bindings.size()) {
        return std::nullopt;
    }
    if (!bindings.empty()) {
        writeUnitPointIntoWorkingObject(bindings, unit_coords, working_obj);
    }
    return rfl::json::write(rfl::Generic{std::move(working_obj)});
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
            normalizeAndDiscoverTree(schema, *obj, {}, {}, options.window, bindings);

    std::vector<std::string> samples;
    samples.reserve(options.num_samples);

    if (bindings.empty()) {
        std::string const normalized = rfl::json::write(rfl::Generic{std::move(working_obj)});
        samples.assign(options.num_samples, normalized);
        return samples;
    }

    std::vector<double> unit_coords(bindings.size(), 0.0);
    for (std::size_t s = 0U; s < options.num_samples; ++s) {
        auto const seq_idx = static_cast<std::uint32_t>(options.start_index + s);
        fillSobolPoint(seq_idx, unit_coords, options.scramble_seed);
        writeUnitPointIntoWorkingObject(bindings, unit_coords, working_obj);
        samples.push_back(rfl::json::write(rfl::Generic{working_obj}));
    }

    return samples;
}

void TransformSensitivityRegistry::registerCustomSpec(
        std::string operation_key,
        CustomPerturbationSpec spec) {
    _custom_specs[std::move(operation_key)] = std::move(spec);
}

CustomPerturbationSpec const * TransformSensitivityRegistry::findCustomSpec(
        std::string_view operation_key) const noexcept {
    auto const it = _custom_specs.find(std::string{operation_key});
    return (it != _custom_specs.end()) ? &it->second : nullptr;
}

std::optional<std::string> TransformSensitivityRegistry::applyOperationPerturbation(
        std::string_view operation_key,
        ParameterSchema const & schema,
        std::string const & baseline_json,
        std::span<double const> unit_coords,
        PerturbationWindowOptions const & window) const {
    if (CustomPerturbationSpec const * custom = findCustomSpec(operation_key)) {
        if (!custom->apply_fn || unit_coords.size() < custom->dimension) {
            return std::nullopt;
        }
        return custom->apply_fn(baseline_json, unit_coords.subspan(0U, custom->dimension), window);
    }
    return applyUnitHypercubePerturbation(schema, baseline_json, unit_coords, window);
}

std::vector<std::string> TransformSensitivityRegistry::generateOperationSobolPerturbations(
        std::string_view operation_key,
        ParameterSchema const & schema,
        std::string const & baseline_json,
        SobolPerturbationOptions const & options) const {
    if (options.num_samples == 0U) {
        return {};
    }
    CustomPerturbationSpec const * custom = findCustomSpec(operation_key);
    if (custom == nullptr) {
        return generateSobolPerturbations(schema, baseline_json, options);
    }
    if (!custom->apply_fn) {
        return {};
    }

    std::vector<std::string> samples;
    samples.reserve(options.num_samples);
    std::vector<double> unit_coords(custom->dimension, 0.0);
    for (std::size_t s = 0U; s < options.num_samples; ++s) {
        if (custom->dimension > 0U) {
            auto const seq_idx = static_cast<std::uint32_t>(options.start_index + s);
            fillSobolPoint(seq_idx, unit_coords, options.scramble_seed);
        }
        if (auto out_json = custom->apply_fn(baseline_json, unit_coords, options.window)) {
            samples.push_back(std::move(*out_json));
        }
    }
    return samples;
}

}// namespace Neuralyzer::Diagnostics
