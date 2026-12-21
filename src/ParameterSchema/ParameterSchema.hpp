/**
 * @file ParameterSchema.hpp
 * @brief Runtime parameter schema types and type-string parsing helpers.
 *
 * Provides ParameterFieldDescriptor, VariantAlternative, ParameterSchema,
 * requireField, and type-string parsing helper declarations.
 * Lightweight header with no Qt or reflect-cpp dependency.
 *
 * For compile-time schema extraction from reflect-cpp structs, include
 * "ParameterSchema/ExtractParameterSchema.hpp".
 */
#ifndef NEURALYZER_V2_PARAMETER_SCHEMA_HPP
#define NEURALYZER_V2_PARAMETER_SCHEMA_HPP

#include "ParameterSchema/PathFieldKind.hpp"

#include <any>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <vector>

/**
 * @brief Open, type-indexed annotation bag attached to a ParameterFieldDescriptor.
 *
 * Allows strong domain field types (`FieldTypes.hpp`) and upper-layer subsystems
 * to attach and query typed metadata tags (`set<MyTag>(...)` / `get<MyTag>()`)
 * without coupling `ParameterSchema.hpp` to subsystem-specific enums or flags.
 */
class FieldAnnotations {
public:
    FieldAnnotations() = default;

    /**
     * @brief Attach or replace the annotation value of type @tparam Tag.
     */
    template<typename Tag>
    void set(Tag value) {
        static_assert(!std::is_reference_v<Tag>, "FieldAnnotations Tag must be a value type");
        static_assert(!std::is_const_v<Tag>, "FieldAnnotations Tag must be unqualified");
        std::type_index const key{typeid(Tag)};
        for (Entry & entry: _entries) {
            if (entry.type == key) {
                entry.payload = std::move(value);
                return;
            }
        }
        _entries.push_back(Entry{.type = key, .payload = std::move(value)});
    }

    /**
     * @brief Retrieve a pointer to the stored annotation of type @tparam Tag, or nullptr if absent.
     */
    template<typename Tag>
    [[nodiscard]] Tag const * get() const noexcept {
        static_assert(!std::is_reference_v<Tag>, "FieldAnnotations Tag must be a value type");
        static_assert(!std::is_const_v<Tag>, "FieldAnnotations Tag must be unqualified");
        std::type_index const key{typeid(Tag)};
        for (Entry const & entry: _entries) {
            if (entry.type == key) {
                return std::any_cast<Tag>(&entry.payload);
            }
        }
        return nullptr;
    }

    /**
     * @brief Return true if an annotation of type @tparam Tag is present.
     */
    template<typename Tag>
    [[nodiscard]] bool has() const noexcept {
        return get<Tag>() != nullptr;
    }

    [[nodiscard]] bool empty() const noexcept { return _entries.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return _entries.size(); }
    void clear() noexcept { _entries.clear(); }

private:
    struct Entry {
        std::type_index type;
        std::any payload;
    };
    std::vector<Entry> _entries;
};

// ============================================================================
// ParameterFieldDescriptor — Runtime schema for a single parameter field
// ============================================================================

/**
 * @brief Describes a single field in a parameter struct
 *
 * Created at compile-time via rfl::fields<T>() and augmented with
 * validator constraint parsing and optional UI hints.
 */

// Forward declarations to break circular dependency:
// VariantAlternative → ParameterSchema → ParameterFieldDescriptor → VariantAlternative
struct ParameterSchema;

/**
 * @brief Describes one alternative in a tagged-union variant field
 *
 * Each alternative has a tag string (the discriminator value) and a
 * sub-schema describing the fields for that alternative's struct.
 * Uses unique_ptr to break the circular type dependency.
 */
struct VariantAlternative {
    std::string tag;                        ///< Discriminator value (e.g., "LinearMotionParams")
    std::unique_ptr<ParameterSchema> schema;///< Sub-schema for this alternative's fields

    VariantAlternative();
    ~VariantAlternative();
    VariantAlternative(VariantAlternative const & other);
    VariantAlternative & operator=(VariantAlternative const & other);
    VariantAlternative(VariantAlternative && other) noexcept;
    VariantAlternative & operator=(VariantAlternative && other) noexcept;
};

/**
 * @brief Deep-copying owning pointer to a nested ParameterSchema.
 *
 * Breaks the circular type dependency between ParameterFieldDescriptor and
 * ParameterSchema while keeping ParameterFieldDescriptor's defaulted copy/move
 * semantics intact.
 */
struct NestedSchemaPtr {
    std::unique_ptr<ParameterSchema> ptr;

    NestedSchemaPtr() = default;
    ~NestedSchemaPtr();
    explicit NestedSchemaPtr(std::unique_ptr<ParameterSchema> p) noexcept;
    NestedSchemaPtr(NestedSchemaPtr const & other);
    NestedSchemaPtr & operator=(NestedSchemaPtr const & other);
    NestedSchemaPtr(NestedSchemaPtr && other) noexcept;
    NestedSchemaPtr & operator=(NestedSchemaPtr && other) noexcept;

    [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(ptr); }
    [[nodiscard]] ParameterSchema * get() const noexcept { return ptr.get(); }
    [[nodiscard]] ParameterSchema * operator->() const noexcept { return ptr.get(); }
    [[nodiscard]] ParameterSchema & operator*() const noexcept { return *ptr; }
};

struct ParameterFieldDescriptor {
    std::string name;         ///< Field name from reflect-cpp (e.g., "scale_factor")
    std::string type_name;    ///< Underlying type: "float", "int", "std::string", "bool", "enum", "variant"
    std::string raw_type_name;///< Full raw type string from reflect-cpp
    std::string display_name; ///< snake_case → "Title Case" for UI display

    // Value range (from rfl::Validator constraints or manual UI hints)
    std::optional<double> min_value;
    std::optional<double> max_value;
    bool is_exclusive_min = false;
    bool is_exclusive_max = false;

    // For enum-like string fields (e.g., {"positive", "negative", "absolute"})
    std::vector<std::string> allowed_values;
    /// Optional human-readable display labels parallel to allowed_values.
    /// When entry i is present and non-empty, UI widgets display allowed_value_labels[i]
    /// while serializing allowed_values[i] (useful for "\t", "\n", "\r\n", " ").
    std::vector<std::string> allowed_value_labels;

    // Default value as JSON string for type-erased storage
    std::optional<std::string> default_value_json;

    // UI hints
    std::string tooltip;
    std::string group;       ///< For grouping fields in the UI
    bool is_advanced = false;///< Collapsed by default in the UI
    /// When true, AutoParamWidget omits the row but still serializes the field
    /// (using default widget state) so rfl JSON round-trips stay valid.
    bool is_hidden = false;
    int display_order = 0;

    bool is_optional = false;///< True for std::optional<T> fields
    bool is_bound = false;   ///< True if typically populated from PipelineValueStore

    // Vector support (for std::vector<T> fields)
    bool is_vector = false;         ///< True for std::vector<T> fields
    std::string vector_element_type;///< Inner type: "float", "int", "std::string" (only valid when is_vector)

    // Dynamic combo support (for fields populated at runtime, e.g. DataManager keys)
    bool dynamic_combo = false;        ///< If true, create QComboBox even with empty allowed_values
    bool include_none_sentinel = false;///< If true, prepend "(None)" sentinel to combo

    // Path field support (for file/directory browse in AutoParamWidget)
    PathFieldKind path_field_kind = PathFieldKind::None;
    std::string file_dialog_id;///< AppFileDialog session id when path_field_kind != None
    std::string file_filter;   ///< Optional Qt file dialog filter (e.g., "CSV Files (*.csv);;All Files (*)")

    // Nested plain struct support (populated when type_name == "struct")
    NestedSchemaPtr nested_schema;///< Sub-schema for a plain nested reflectable struct field

    // Variant support (populated only when type_name == "variant")
    bool is_variant = false;                             ///< True for rfl::TaggedUnion fields
    std::string variant_discriminator;                   ///< Discriminator field name (e.g., "model")
    std::vector<VariantAlternative> variant_alternatives;///< One entry per union alternative

    // Open type-indexed annotations (populated by strong FieldTypes or upper-layer subsystems)
    FieldAnnotations annotations;
};

// ============================================================================
// ParameterSchema — Complete schema for a parameter struct
// ============================================================================

/**
 * @brief Runtime schema describing all fields in a parameter struct
 *
 * Built from rfl::fields<T>() at registration time with optional
 * ParameterUIHints<T> annotations applied.
 */
struct ParameterSchema {
    std::string params_type_name;
    std::vector<ParameterFieldDescriptor> fields;

    /// Find a mutable field descriptor by name (for annotation)
    ParameterFieldDescriptor * field(std::string const & name) {
        for (auto & f: fields) {
            if (f.name == name) return &f;
        }
        return nullptr;
    }

    /// Find a const field descriptor by name
    [[nodiscard]] ParameterFieldDescriptor const * field(std::string const & name) const {
        for (auto const & f: fields) {
            if (f.name == name) return &f;
        }
        return nullptr;
    }
};

// ============================================================================
// Helper Functions (declared here, defined in ParameterSchema.cpp)
// ============================================================================

/// Convert snake_case field name to "Title Case" for display
std::string snakeCaseToDisplay(std::string const & snake);

/// Parse a reflect-cpp type string to determine the underlying type name
/// e.g., "std::optional<rfl::Validator<float, ...>>" → "float"
std::string parseUnderlyingType(std::string const & type_str);

/// Check if a type string represents an optional field
bool isOptionalType(std::string const & type_str);

/// Check if a type string represents a std::vector field
bool isVectorType(std::string const & type_str);

/// Check if a type string contains an rfl::Validator
bool hasValidator(std::string const & type_str);

/// Constraint information extracted from a type string
struct ConstraintInfo {
    std::optional<double> min_value;
    std::optional<double> max_value;
    bool is_exclusive_min = false;
    bool is_exclusive_max = false;
};

/// Extract validator constraint information from a type string
ConstraintInfo extractConstraints(std::string const & type_str);

namespace parameter_schema::detail {

/**
 * @brief Look up a field descriptor by name, failing loudly if it does not exist.
 *
 * Prefer this over `if (auto * f = schema.field("..."))` inside schema
 * annotators so renaming a struct field catches stale annotations immediately
 * instead of silently dropping tooltips or constraints.
 *
 * @param schema Schema being annotated
 * @param name   Exact C++ member name in the parameter struct
 * @return Mutable reference to the matching ParameterFieldDescriptor
 */
[[nodiscard]] ParameterFieldDescriptor & requireField(
        ParameterSchema & schema,
        std::string const & name);

}// namespace parameter_schema::detail

#endif// NEURALYZER_V2_PARAMETER_SCHEMA_HPP
