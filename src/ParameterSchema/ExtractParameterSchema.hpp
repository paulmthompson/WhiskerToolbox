/**
 * @file ExtractParameterSchema.hpp
 * @brief Compile-time parameter schema extraction for reflect-cpp structs.
 *
 * Separated from ParameterSchema.hpp so consumers that only hold or render
 * runtime ParameterSchema values (e.g., IFormatLoader, LoaderInfo, SaverInfo,
 * AutoParamWidget) do not transitively pull in <rfl.hpp> or <rfl/json.hpp>.
 *
 * Provides:
 * - parameter_schema::detail::extractRawParameterSchema<Params>():
 *     Reflect-cpp extraction without UI annotations.
 * - parameter_schema::detail::extractParameterSchema<Params>(annotator):
 *     Reflect-cpp extraction followed by an explicit annotator callable.
 * - parameter_schema::detail::extractParameterSchema<Params>(NoUIHints):
 *     Explicitly opt into raw extraction without UI hints.
 */
#ifndef NEURALYZER_V2_EXTRACT_PARAMETER_SCHEMA_HPP
#define NEURALYZER_V2_EXTRACT_PARAMETER_SCHEMA_HPP

#include <rfl.hpp>
#include <rfl/json.hpp>

#include "ParameterSchema/ParameterSchema.hpp"
#include "TimeFrame/TimeFrameIndexReflector.hpp"

#include <concepts>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

namespace parameter_schema::detail {

// ============================================================================
// Compile-Time Type Traits
// ============================================================================

/// Detect std::optional<T> at compile time.
template<typename T>
struct is_std_optional : std::false_type {};

template<typename T>
struct is_std_optional<std::optional<T>> : std::true_type {};

template<typename T>
inline constexpr bool is_std_optional_v = is_std_optional<T>::value;

/// Unwrap std::optional<T> to T; identity for non-optional types.
template<typename T>
struct unwrap_optional {
    using type = T;
};

template<typename T>
struct unwrap_optional<std::optional<T>> {
    using type = T;
};

template<typename T>
using unwrap_optional_t = typename unwrap_optional<T>::type;

/// Detect rfl::Flatten<T> at compile time.
template<typename T>
struct is_rfl_flatten : std::false_type {};

template<typename T>
struct is_rfl_flatten<rfl::Flatten<T>> : std::true_type {};

template<typename T>
inline constexpr bool is_rfl_flatten_v = is_rfl_flatten<T>::value;

/// Concept for strong field types that describe their own ParameterFieldDescriptor metadata.
template<typename T>
concept SelfDescribingFieldType = requires(ParameterFieldDescriptor & desc) {
    T::describeField(desc);
};

/// Concept for field types that provide non-throwing runtime validation.
template<typename T>
concept ValidatableFieldType = requires(T const & v) {
    { v.isValid() } -> std::convertible_to<bool>;
};

/// Concept for validatable field types that also format a descriptive error message.
template<typename T>
concept HasValidationError = ValidatableFieldType<T> && requires(T const & v, std::string_view name) {
    { v.validationError(name) } -> std::convertible_to<std::string>;
};

/// Detect std::vector<T> at compile time.
template<typename T>
struct is_std_vector : std::false_type {};

template<typename T, typename A>
struct is_std_vector<std::vector<T, A>> : std::true_type {};

template<typename T>
inline constexpr bool is_std_vector_v = is_std_vector<T>::value;

/// Extract the element type from std::vector<T>.
template<typename T>
struct vector_element {};

template<typename T, typename A>
struct vector_element<std::vector<T, A>> {
    using type = T;
};

template<typename T>
using vector_element_t = typename vector_element<T>::type;

/// Detect rfl::TaggedUnion<_discriminator, Ts...> via SFINAE.
template<typename T, typename = void>
struct is_tagged_union : std::false_type {};

template<typename T>
struct is_tagged_union<T, std::void_t<
                                  typename T::VariantType,
                                  decltype(T::discrimininator_)>> : std::true_type {};

template<typename T>
inline constexpr bool is_tagged_union_v = is_tagged_union<T>::value;

/// Concept for plain nested reflectable structs (aggregates without custom ReflectionType/Reflector).
template<typename T>
concept PlainNestedStruct =
        std::is_class_v<T> &&
        std::is_aggregate_v<T> &&
        std::is_default_constructible_v<T> &&
        !std::is_empty_v<T> &&
        !std::is_array_v<T> &&
        !rfl::internal::has_reflection_type_v<T> &&
        !rfl::internal::has_read_reflector<T> &&
        !SelfDescribingFieldType<T> &&
        !is_tagged_union_v<T> &&
        !is_std_vector_v<T> &&
        !is_rfl_flatten_v<T> &&
        !is_std_optional_v<T>;

/// Extract the first alternative type from a TaggedUnion (for default construction).
/// TaggedUnion has no default constructor; we use the first alternative.
/// Disc is a non-type template parameter (StringLiteral), so use auto.
template<typename T>
struct first_tagged_union_alt {};

template<auto Disc, typename First, typename... Rest>
struct first_tagged_union_alt<rfl::TaggedUnion<Disc, First, Rest...>> {
    using type = First;
};

/// Return a default instance of Params for schema extraction.
/// TaggedUnion is not default-constructible; use first alternative.
template<typename Params>
Params getDefaultInstance() {
    if constexpr (is_tagged_union_v<Params>) {
        using FirstAlt = typename first_tagged_union_alt<Params>::type;
        return Params{FirstAlt{}};
    } else {
        return Params{};
    }
}

// Forward declaration for recursive use in makeVariantAlternative and inspectFields.
template<typename Params>
ParameterSchema extractSchemaImpl();

/// @brief Process a single alternative type in a TaggedUnion.
///
/// Extracts the tag name by serializing a default-constructed TaggedUnion holding
/// the alternative, and recursively extracts the sub-schema for that alternative.
template<typename TaggedUnionType, typename AltType>
VariantAlternative makeVariantAlternative(std::string_view disc_str) {
    VariantAlternative alt;
    // Extract tag name: serialize a TaggedUnion holding a default-constructed AltType
    TaggedUnionType tu{AltType{}};
    auto json_str = rfl::json::write(tu);
    auto parsed = rfl::json::read<rfl::Generic>(json_str);
    if (parsed) {
        auto const * obj = std::get_if<rfl::Generic::Object>(&parsed.value().get());
        if (obj) {
            auto disc_val = obj->get(std::string(disc_str));
            if (disc_val) {
                if (auto const * s = std::get_if<std::string>(&disc_val.value().get())) {
                    alt.tag = *s;
                }
            }
        }
    }
    // Recursively extract sub-schema for the alternative struct
    *alt.schema = extractSchemaImpl<AltType>();
    return alt;
}

/// @brief Process all alternatives in a TaggedUnion and populate the field descriptor.
template<rfl::internal::StringLiteral _disc, typename... Ts>
void processTaggedUnion(
        rfl::TaggedUnion<_disc, Ts...> const * /*type_tag*/,
        ParameterFieldDescriptor & desc) {
    using TU = rfl::TaggedUnion<_disc, Ts...>;
    constexpr auto disc_sv = _disc.string_view();
    desc.is_variant = true;
    desc.type_name = "variant";
    desc.variant_discriminator = std::string(disc_sv);
    desc.variant_alternatives.clear();
    desc.allowed_values.clear();

    // Fold expression: process each alternative type
    (([&] {
         auto alt = makeVariantAlternative<TU, Ts>(disc_sv);
         desc.allowed_values.push_back(alt.tag);
         desc.variant_alternatives.push_back(std::move(alt));
     }()),
     ...);
}

/// Recursively inspect compile-time field types via rfl::to_view, flattening rfl::Flatten<Sub>
/// in lockstep with rfl::fields<Params>().
template<typename T>
void inspectFields(T const & instance, ParameterSchema & schema, size_t & field_idx) {
    if constexpr (std::is_empty_v<T>) {
        return;
    } else {
        auto view = rfl::to_view(instance);
        view.apply([&](auto const & field) {
            using PtrType = std::remove_cvref_t<decltype(field.value())>;
            using RawFieldType = std::remove_cv_t<std::remove_pointer_t<PtrType>>;

            if constexpr (is_rfl_flatten_v<RawFieldType>) {
                inspectFields(field.value()->get(), schema, field_idx);
                return;
            } else {
                using InnerType = unwrap_optional_t<RawFieldType>;

                if (field_idx < schema.fields.size()) {
                    auto & fd = schema.fields[field_idx];

                    if constexpr (SelfDescribingFieldType<InnerType>) {
                        InnerType::describeField(fd);
                    } else if constexpr (is_tagged_union_v<InnerType>) {
                        processTaggedUnion(
                                static_cast<InnerType const *>(nullptr),
                                fd);
                    } else if constexpr (is_std_vector_v<InnerType>) {
                        fd.is_vector = true;
                        using ElemType = vector_element_t<InnerType>;
                        if constexpr (std::is_same_v<ElemType, float>) {
                            fd.vector_element_type = "float";
                        } else if constexpr (std::is_same_v<ElemType, double>) {
                            fd.vector_element_type = "double";
                        } else if constexpr (std::is_same_v<ElemType, int>) {
                            fd.vector_element_type = "int";
                        } else if constexpr (std::is_same_v<ElemType, bool>) {
                            fd.vector_element_type = "bool";
                        } else if constexpr (std::is_same_v<ElemType, std::string>) {
                            fd.vector_element_type = "std::string";
                        } else if constexpr (std::is_integral_v<ElemType>) {
                            fd.vector_element_type = "int";
                        } else if constexpr (std::is_floating_point_v<ElemType>) {
                            fd.vector_element_type = "float";
                        } else {
                            fd.vector_element_type = "unknown";
                        }
                    } else if constexpr (std::is_enum_v<InnerType>) {
                        fd.type_name = "enum";
                        fd.allowed_values.clear();
                        constexpr auto enumerators = rfl::get_enumerator_array<InnerType>();
                        for (auto const & [name, val]: enumerators) {
                            fd.allowed_values.emplace_back(std::string(name));
                        }
                    } else if constexpr (PlainNestedStruct<InnerType>) {
                        fd.type_name = "struct";
                        fd.nested_schema = NestedSchemaPtr{
                                std::make_unique<ParameterSchema>(extractSchemaImpl<InnerType>())};
                    } else if constexpr (std::is_same_v<InnerType, bool>) {
                        fd.type_name = "bool";
                    } else if constexpr (std::is_integral_v<InnerType>) {
                        fd.type_name = "int";
                        if constexpr (std::is_unsigned_v<InnerType>) {
                            if (!fd.min_value.has_value()) {
                                fd.min_value = 0.0;
                            }
                        }
                    } else if constexpr (std::is_same_v<InnerType, float>) {
                        fd.type_name = "float";
                    } else if constexpr (std::is_same_v<InnerType, double>) {
                        fd.type_name = "double";
                    }
                }
                ++field_idx;
            }
        });
    }
}

// ============================================================================
// Core Extraction Implementation
// ============================================================================

template<typename Params>
ParameterSchema extractSchemaImpl() {
    ParameterSchema schema;
    schema.params_type_name = typeid(Params).name();

    if constexpr (std::is_empty_v<Params>) {
        return schema;
    } else {
        auto meta_fields = rfl::fields<Params>();

        // Default-construct a Params instance and serialize to JSON to extract defaults.
        // TaggedUnion has no default constructor; use first alternative.
        auto const defaults_instance = getDefaultInstance<Params>();
        auto const defaults_json = rfl::json::write(defaults_instance);
        auto const defaults_parsed = rfl::json::read<rfl::Generic>(defaults_json);
        rfl::Generic::Object const * defaults_obj = nullptr;
        if (defaults_parsed) {
            defaults_obj = std::get_if<rfl::Generic::Object>(&defaults_parsed.value().get());
        }

        int order = 0;
        for (auto const & mf: meta_fields) {
            ParameterFieldDescriptor desc;
            desc.name = mf.name();
            desc.raw_type_name = mf.type();
            desc.type_name = parseUnderlyingType(mf.type());
            desc.display_name = snakeCaseToDisplay(mf.name());
            desc.is_optional = isOptionalType(mf.type());
            desc.display_order = order++;

            // Extract validator constraints if present
            if (hasValidator(mf.type())) {
                auto constraints = extractConstraints(mf.type());
                desc.min_value = constraints.min_value;
                desc.max_value = constraints.max_value;
                desc.is_exclusive_min = constraints.is_exclusive_min;
                desc.is_exclusive_max = constraints.is_exclusive_max;
            }

            // Extract default value from the default-constructed instance
            if (defaults_obj) {
                auto field_val = defaults_obj->get(desc.name);
                if (field_val) {
                    desc.default_value_json = rfl::json::write(field_val.value());
                }
            }

            schema.fields.push_back(std::move(desc));
        }

        // Typed reflection pass via rfl::to_view() (handles SelfDescribingFieldType,
        // TaggedUnion, std::vector, enum, PlainNestedStruct, rfl::Flatten, unsigned ints).
        size_t field_idx = 0;
        inspectFields(defaults_instance, schema, field_idx);

        return schema;
    }
}

// ============================================================================
// Explicit-Annotator Extraction Entry Points
// ============================================================================

/// Tag type used to explicitly opt into raw schema extraction without UI hints.
struct NoUIHintsTag {};

/// Pass to extractParameterSchema<Params>(NoUIHints) when no UI annotations are needed.
inline constexpr NoUIHintsTag NoUIHints{};

/**
 * @brief Extract a raw ParameterSchema from a reflect-cpp struct without UI annotations.
 *
 * @tparam Params The parameter struct type (must be reflectable by reflect-cpp)
 * @return ParameterSchema populated from reflect-cpp fields, validators, enums, and defaults
 */
template<typename Params>
[[nodiscard]] ParameterSchema extractRawParameterSchema() {
    return extractSchemaImpl<Params>();
}

/**
 * @brief Extract a ParameterSchema and apply an explicit annotator callable.
 *
 * Schema producers own their annotations explicitly without relying on global
 * template specializations or header-inclusion order.
 *
 * @tparam Params The parameter struct type (must be reflectable by reflect-cpp)
 * @tparam Annotator Callable invocable as `void(ParameterSchema &)`
 * @param annotate Callable that populates tooltips, allowed values, groups, etc.
 * @return Annotated ParameterSchema
 */
template<typename Params, typename Annotator>
    requires std::invocable<Annotator, ParameterSchema &>
[[nodiscard]] ParameterSchema extractParameterSchema(Annotator && annotate) {
    auto schema = extractRawParameterSchema<Params>();
    std::forward<Annotator>(annotate)(schema);
    return schema;
}

/**
 * @brief Explicitly extract a ParameterSchema with no UI hints.
 *
 * @tparam Params The parameter struct type (must be reflectable by reflect-cpp)
 * @return Unannotated ParameterSchema
 */
template<typename Params>
[[nodiscard]] ParameterSchema extractParameterSchema(NoUIHintsTag /*tag*/) {
    return extractRawParameterSchema<Params>();
}

template<typename Params>
void validateFieldsImpl(Params const & obj,
                        std::string const & prefix,
                        std::optional<std::string> & first_error) {
    if constexpr (std::is_empty_v<Params>) {
        return;
    } else {
        auto view = rfl::to_view(obj);
        view.apply([&](auto const & field) {
            if (first_error.has_value()) {
                return;
            }
            using PtrType = std::remove_cvref_t<decltype(field.value())>;
            using RawFieldType = std::remove_cv_t<std::remove_pointer_t<PtrType>>;

            if constexpr (is_rfl_flatten_v<RawFieldType>) {
                validateFieldsImpl(field.value()->get(), prefix, first_error);
                return;
            } else {
                std::string const qualified_name =
                        prefix.empty() ? std::string(field.name())
                                       : (prefix + "." + std::string(field.name()));

                auto checkValue = [&](auto const & val) {
                    using ValType = std::remove_cvref_t<decltype(val)>;
                    if constexpr (ValidatableFieldType<ValType>) {
                        if (!val.isValid()) {
                            if constexpr (HasValidationError<ValType>) {
                                first_error = val.validationError(qualified_name);
                            } else {
                                first_error = qualified_name + " has an invalid value";
                            }
                        }
                    } else if constexpr (PlainNestedStruct<ValType>) {
                        validateFieldsImpl(val, qualified_name, first_error);
                    }
                };

                if constexpr (is_std_optional_v<RawFieldType>) {
                    auto const & opt = *field.value();
                    if (opt.has_value()) {
                        checkValue(*opt);
                    }
                } else {
                    checkValue(*field.value());
                }
            }
        });
    }
}

/**
 * @brief Validate all fields in a reflectable parameter struct that satisfy ValidatableFieldType.
 *
 * Walks `rfl::to_view(obj)` recursively (including `rfl::Flatten<Sub>`, plain nested structs,
 * and engaged `std::optional<T>` fields) and checks `isValid()` on every validatable field.
 * Returns the first validation error message, or `std::nullopt` if every field is valid.
 *
 * @tparam Params Reflectable struct type
 * @param obj Instance to validate
 * @return Error message on first invalid field, or std::nullopt when valid
 */
template<typename Params>
[[nodiscard]] std::optional<std::string> validateFields(Params const & obj) {
    std::optional<std::string> first_error;
    validateFieldsImpl(obj, {}, first_error);
    return first_error;
}

}// namespace parameter_schema::detail

#endif// NEURALYZER_V2_EXTRACT_PARAMETER_SCHEMA_HPP
