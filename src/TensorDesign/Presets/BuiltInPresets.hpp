/**
 * @file BuiltInPresets.hpp
 * @brief Built-in `TensorDesign` column preset descriptors lowering directly to `ColumnSpec` entries
 *
 * Declares the standard scalar and keypoint-expanding column presets registered by
 * `createBuiltInColumnRecipePresetRegistry()`, lowering parameterized templates (with optional
 * onset/window row alignment) into typed `ColumnSpec` pipeline descriptors.
 *
 * @note Owns built-in preset descriptor implementations only; catalog lookup and JSON argument
 *       parsing live in `ColumnRecipePresetRegistry`.
 */
#ifndef TENSORDESIGN_BUILTINPRESETS_HPP
#define TENSORDESIGN_BUILTINPRESETS_HPP

#include "PresetInterfaces.hpp"

namespace Neuralyzer::TensorDesign {

class MeanValueAggregator final : public IColumnAggregator {
public:
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] std::string display_name() const override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] ParameterSchema parameters() const override;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expand(
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id) const override;
};

class EventCountAggregator final : public IColumnAggregator {
public:
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] std::string display_name() const override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] ParameterSchema parameters() const override;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expand(
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id) const override;
};

class EventPresenceAggregator final : public IColumnAggregator {
public:
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] std::string display_name() const override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] ParameterSchema parameters() const override;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expand(
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id) const override;
};

class AnalogSampleAggregator final : public IColumnAggregator {
public:
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] std::string display_name() const override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] ParameterSchema parameters() const override;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expand(
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id) const override;
};

class PointXyAggregator final : public IColumnAggregator {
public:
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] std::string display_name() const override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] ParameterSchema parameters() const override;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expand(
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id) const override;
};

class MultiPointXyAggregator final : public IColumnAggregator {
public:
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] std::string display_name() const override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] ParameterSchema parameters() const override;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expand(
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id) const override;
    [[nodiscard]] std::vector<std::string> getDynamicOptions(
            std::string const & field_name,
            DataManager const * data_manager) const override;
};

class TrialRelativeEventCountAggregator final : public IColumnAggregator {
public:
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] std::string display_name() const override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] ParameterSchema parameters() const override;
    [[nodiscard]] std::optional<std::vector<ColumnSpec>> expand(
            ColumnRecipePresetArgs const & args,
            std::string_view row_modifier_id) const override;
};

}// namespace Neuralyzer::TensorDesign

#endif// TENSORDESIGN_BUILTINPRESETS_HPP
