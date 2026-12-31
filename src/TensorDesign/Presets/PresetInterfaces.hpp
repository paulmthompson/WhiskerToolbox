/**
 * @file PresetInterfaces.hpp
 * @brief Descriptor interface and parameter structs for reusable `TensorDesign` column presets
 *
 * Defines the polymorphic metadata and `ColumnSpec`-lowering contract (`IColumnAggregator`)
 * consumed by `ColumnRecipePresetRegistry` so domain authoring templates expose
 * `ParameterSchema` descriptors and lower directly into typed `ColumnSpec` pipelines.
 *
 * @note Owns pure preset metadata and `ColumnSpec` lowering interfaces; pipeline validation and
 *       tensor evaluation live in `CompiledTensorDesignPlan`.
 */
#ifndef TENSORDESIGN_PRESETINTERFACES_HPP
#define TENSORDESIGN_PRESETINTERFACES_HPP

#include "ParameterSchema/ParameterSchema.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class DataManager;

namespace Neuralyzer::TensorDesign {

enum class ColumnRecipePresetSource : std::uint8_t {
    BuiltIn,
    User
};

struct ColumnRecipePresetArgs {
    std::string output_name;
    std::string source_key;
    std::string name_prefix;
    std::vector<std::string> source_keys;
    int64_t pre = 0;
    int64_t post = 0;
    double window_start = 0.0;
    double window_end = 0.0;
};

class IColumnAggregator {
public:
    virtual ~IColumnAggregator() = default;

    [[nodiscard]] virtual std::string id() const = 0;
    [[nodiscard]] virtual std::string display_name() const = 0;
    [[nodiscard]] virtual std::string description() const = 0;
    [[nodiscard]] virtual ParameterSchema parameters() const = 0;
    [[nodiscard]] virtual ColumnRecipePresetSource source() const {
        return ColumnRecipePresetSource::BuiltIn;
    }

    [[nodiscard]] virtual std::optional<std::vector<ColumnSpec>> expand(
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id) const = 0;

    [[nodiscard]] virtual std::vector<std::string> getDynamicOptions(
            std::string const & /*field_name*/,
            DataManager const * /*data_manager*/) const {
        return {};
    }
};

}// namespace Neuralyzer::TensorDesign

#endif// TENSORDESIGN_PRESETINTERFACES_HPP
