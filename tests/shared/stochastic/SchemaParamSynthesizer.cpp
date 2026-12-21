/**
 * @file SchemaParamSynthesizer.cpp
 * @brief Implementation of workspace-aware ParameterSchema JSON synthesis for contract fuzzing
 */
#include "stochastic/SchemaParamSynthesizer.hpp"

#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/ScratchArtifactPool.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <unordered_set>
#include <utility>

namespace Neuralyzer::TestStochastic {

namespace {

[[nodiscard]] bool containsString(
        std::vector<std::string> const & haystack,
        std::string_view needle) noexcept {
    return std::ranges::any_of(haystack, [&](std::string const & s) { return s == needle; });
}

[[nodiscard]] bool matchesAllowedDataTypes(
        DM_DataType dt,
        std::vector<DM_DataType> const & allowed) noexcept {
    if (allowed.empty()) {
        return dt != DM_DataType::Unknown && dt != DM_DataType::Time;
    }
    return std::ranges::find(allowed, dt) != allowed.end();
}

[[nodiscard]] FuzzFieldBinding const & lookupFieldBinding(
        ContractFuzzSynthesisOptions const & options,
        std::string const & field_name) noexcept {
    static FuzzFieldBinding const kDefaultBinding{};
    if (options.field_bindings == nullptr) {
        return kDefaultBinding;
    }
    auto const it = options.field_bindings->find(field_name);
    return (it != options.field_bindings->end()) ? it->second : kDefaultBinding;
}

struct LiveContainerEntry {
    EntityId container_id{0};
    std::string key;
    DM_DataType data_type{DM_DataType::Unknown};
    EntityId clock_id{0};
};

[[nodiscard]] std::vector<LiveContainerEntry> collectLiveContainers(DataManager & dm) {
    std::vector<LiveContainerEntry> out;
    EntityRegistry const * reg = dm.getEntityRegistry();
    if (reg == nullptr) {
        return out;
    }
    auto const cids = dm.getAllContainerIds();
    out.reserve(cids.size());
    for (EntityId const cid: cids) {
        std::string key = reg->containerName(cid);
        if (key.empty()) {
            continue;
        }
        out.push_back(LiveContainerEntry{
                .container_id = cid,
                .key = std::move(key),
                .data_type = dm.getType(cid),
                .clock_id = dm.getClockId(cid)});
    }
    std::ranges::sort(out, [](LiveContainerEntry const & a, LiveContainerEntry const & b) {
        return a.key < b.key;
    });
    return out;
}

[[nodiscard]] std::vector<std::string> collectLiveClockKeys(DataManager & dm) {
    std::vector<std::string> out;
    for (TimeKey const & tk: dm.getTimeFrameKeys()) {
        if (!tk.empty()) {
            out.push_back(tk.str());
        }
    }
    std::ranges::sort(out);
    return out;
}

[[nodiscard]] std::vector<EntityId> collectOwnedDiscreteElements(
        DataManager & dm,
        EntityId container_id) {
    std::vector<EntityId> out;
    if (!container_id.isValid()) {
        return out;
    }
    if (auto const pts = dm.getData<PointData>(container_id)) {
        for (auto const elem: pts->elementsView()) {
            if (elem.id().isValid()) {
                out.push_back(elem.id());
            }
        }
    } else if (auto const lines = dm.getData<LineData>(container_id)) {
        for (auto const elem: lines->elementsView()) {
            if (elem.id().isValid()) {
                out.push_back(elem.id());
            }
        }
    } else if (auto const masks = dm.getData<MaskData>(container_id)) {
        for (auto const elem: masks->elementsView()) {
            if (elem.id().isValid()) {
                out.push_back(elem.id());
            }
        }
    } else if (auto const ev = dm.getData<DigitalEventSeries>(container_id)) {
        out.reserve(ev->size());
        for (std::size_t i = 0U; i < ev->size(); ++i) {
            EntityId const id = ev->getStoredEntityId(i);
            if (id.isValid()) {
                out.push_back(id);
            }
        }
    } else if (auto const iv = dm.getData<DigitalIntervalSeries>(container_id)) {
        out.reserve(iv->size());
        for (std::size_t i = 0U; i < iv->size(); ++i) {
            EntityId const id = iv->getStoredEntityId(i);
            if (id.isValid()) {
                out.push_back(id);
            }
        }
    }
    return out;
}

[[nodiscard]] std::string mintFreshDataKey(
        DataManager & dm,
        std::uint64_t & next_symbol_serial) {
    EntityRegistry const * reg = dm.getEntityRegistry();
    for (std::size_t attempt = 0U; attempt < 1024U; ++attempt) {
        std::string candidate = "d_s3_" + std::to_string(++next_symbol_serial);
        if (!dm.hasData(candidate) &&
            (reg == nullptr || !reg->findContainerByKey(candidate).isValid())) {
            return candidate;
        }
    }
    return "d_s3_fallback_" + std::to_string(++next_symbol_serial);
}

[[nodiscard]] std::string mintFreshClockKey(
        DataManager & dm,
        std::uint64_t & next_symbol_serial) {
    EntityRegistry const * reg = dm.getEntityRegistry();
    for (std::size_t attempt = 0U; attempt < 1024U; ++attempt) {
        std::string candidate = "t_s3_" + std::to_string(++next_symbol_serial);
        if (!dm.hasTime(TimeKey(candidate)) &&
            (reg == nullptr || !reg->findTimeFrameByKey(candidate).isValid())) {
            return candidate;
        }
    }
    return "t_s3_fallback_" + std::to_string(++next_symbol_serial);
}

[[nodiscard]] std::optional<std::string> getObjectString(
        rfl::Generic::Object const & obj,
        std::string const & field_name) {
    auto const val = obj.get(field_name);
    if (!val) {
        return std::nullopt;
    }
    if (auto const * s = std::get_if<std::string>(&val->get())) {
        return *s;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<bool> getObjectBool(
        rfl::Generic::Object const & obj,
        std::string const & field_name) {
    auto const val = obj.get(field_name);
    if (!val) {
        return std::nullopt;
    }
    if (auto const * b = std::get_if<bool>(&val->get())) {
        return *b;
    }
    return std::nullopt;
}

void setOrReplaceObjectField(
        rfl::Generic::Object & obj,
        std::string const & key,
        rfl::Generic value) {
    obj[key] = std::move(value);
}

void eraseObjectField(
        rfl::Generic::Object & obj,
        std::string const & key) {
    rfl::Generic::Object rebuilt;
    for (auto const & [k, v]: obj) {
        if (k != key) {
            rebuilt[k] = v;
        }
    }
    obj = std::move(rebuilt);
}

[[nodiscard]] std::optional<double> parseDefaultNumeric(
        ParameterFieldDescriptor const & field) {
    if (!field.default_value_json.has_value() || field.default_value_json->empty()) {
        return std::nullopt;
    }
    auto const parsed = rfl::json::read<rfl::Generic>(*field.default_value_json);
    if (!parsed) {
        return std::nullopt;
    }
    std::optional<double> out;
    std::visit(
            [&](auto const & v) {
                using V = std::decay_t<decltype(v)>;
                if constexpr ((std::is_integral_v<V> || std::is_floating_point_v<V>) &&
                              !std::is_same_v<V, bool>) {
                    out = static_cast<double>(v);
                }
            },
            parsed->get());
    return out;
}

[[nodiscard]] DynamicGeneratorSpec const * findGeneratorSpec(
        ContractFuzzSynthesisOptions const & options,
        std::string_view generator_name) noexcept {
    if (options.available_generators == nullptr || generator_name.empty()) {
        return nullptr;
    }
    for (DynamicGeneratorSpec const & spec: *options.available_generators) {
        if (spec.generator_name == generator_name) {
            return &spec;
        }
    }
    return nullptr;
}

[[nodiscard]] rfl::Generic synthesizeScalarPlainValue(
        ParameterFieldDescriptor const & field,
        FuzzFieldBinding const & binding,
        std::string const & scalar_type,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        bool use_compact_generator_defaults = false) {
    std::vector<std::string> const & choices =
            !binding.allowed_values_override.empty()
                    ? binding.allowed_values_override
                    : field.allowed_values;
    if (!choices.empty()) {
        return rfl::Generic{choices[randomIndex(rng, choices.size())]};
    }
    if (scalar_type == "bool") {
        return rfl::Generic{(rng() & 1ULL) != 0ULL};
    }

    std::optional<double> const eff_min =
            binding.min_value_override.has_value() ? binding.min_value_override : field.min_value;
    std::optional<double> const eff_max =
            binding.max_value_override.has_value() ? binding.max_value_override : field.max_value;
    bool const eff_excl_min = !binding.min_value_override.has_value() && field.is_exclusive_min;
    bool const eff_excl_max = !binding.max_value_override.has_value() && field.is_exclusive_max;

    if (scalar_type == "int") {
        if (use_compact_generator_defaults &&
            !eff_min.has_value() &&
            !eff_max.has_value()) {
            auto const def_num = parseDefaultNumeric(field);
            if (!def_num.has_value()) {
                return rfl::Generic{static_cast<int>(randomInt64(rng, 1, 16))};
            }
            std::int64_t const d = static_cast<std::int64_t>(std::llround(*def_num));
            if (field.name.find("image_") != std::string::npos) {
                return rfl::Generic{static_cast<int>(randomInt64(rng, 32, 80))};
            }
            if (field.name.find("num_frames") != std::string::npos ||
                field.name.find("num_samples") != std::string::npos) {
                return rfl::Generic{static_cast<int>(randomInt64(rng, 4, 16))};
            }
            if (d > 1) {
                return rfl::Generic{static_cast<int>(randomInt64(rng, 2, 12))};
            }
            if (d == 1) {
                return rfl::Generic{static_cast<int>(randomInt64(rng, 1, 8))};
            }
            return rfl::Generic{static_cast<int>(randomInt64(rng, 0, 8))};
        }
        std::int64_t lo = -16;
        std::int64_t hi = 64;
        if (eff_min.has_value()) {
            double const raw_min = *eff_min;
            lo = static_cast<std::int64_t>(
                    eff_excl_min ? (std::floor(raw_min) + 1.0) : std::ceil(raw_min));
        }
        if (eff_max.has_value()) {
            double const raw_max = *eff_max;
            hi = static_cast<std::int64_t>(
                    eff_excl_max ? (std::ceil(raw_max) - 1.0) : std::floor(raw_max));
        } else if (lo >= 1) {
            hi = lo + 3;
        } else if (lo > hi) {
            hi = lo + 32;
        }
        if (lo > hi) {
            std::swap(lo, hi);
        }
        constexpr auto kIntMin = static_cast<std::int64_t>(std::numeric_limits<int>::min() / 2);
        constexpr auto kIntMax = static_cast<std::int64_t>(std::numeric_limits<int>::max() / 2);
        lo = std::clamp(lo, kIntMin, kIntMax);
        hi = std::clamp(hi, lo, kIntMax);
        if (hi - lo > 64) {
            std::int64_t const soft_hi =
                    ((rng() % 10ULL) == 0ULL) ? std::min<std::int64_t>(hi, lo + 192) : (lo + 63);
            return rfl::Generic{static_cast<int>(randomInt64(rng, lo, soft_hi))};
        }
        return rfl::Generic{static_cast<int>(randomInt64(rng, lo, hi))};
    }
    if (scalar_type == "float" || scalar_type == "double") {
        if (use_compact_generator_defaults &&
            !eff_min.has_value() &&
            !eff_max.has_value()) {
            auto const def_num = parseDefaultNumeric(field);
            if (!def_num.has_value()) {
                std::uniform_real_distribution<double> opt_dist(0.05, 0.95);
                return rfl::Generic{opt_dist(rng)};
            }
            double const d = *def_num;
            if (d > 200.0) {
                std::uniform_real_distribution<double> hi_dist(40.0, 80.0);
                return rfl::Generic{hi_dist(rng)};
            }
            if (d > 20.0) {
                std::uniform_real_distribution<double> mid_dist(6.0, 24.0);
                return rfl::Generic{mid_dist(rng)};
            }
            if (d > 0.0) {
                std::uniform_real_distribution<double> pos_dist(0.5 * d, 1.5 * d);
                return rfl::Generic{pos_dist(rng)};
            }
            if (d < 0.0) {
                std::uniform_real_distribution<double> neg_dist(1.5 * d, 0.5 * d);
                return rfl::Generic{neg_dist(rng)};
            }
            std::uniform_real_distribution<double> zero_dist(0.0, 2.0);
            return rfl::Generic{zero_dist(rng)};
        }
        double lo = -10.0;
        double hi = 10.0;
        if (eff_min.has_value()) {
            double const eps = std::max(1e-5, std::abs(*eff_min) * 1e-4);
            lo = eff_excl_min ? (*eff_min + eps) : *eff_min;
        }
        if (eff_max.has_value()) {
            double const eps = std::max(1e-5, std::abs(*eff_max) * 1e-4);
            hi = eff_excl_max ? (*eff_max - eps) : *eff_max;
        } else if (lo >= hi) {
            hi = lo + 10.0;
        }
        if (lo > hi) {
            std::swap(lo, hi);
        }
        std::uniform_real_distribution<double> dist(lo, hi);
        return rfl::Generic{dist(rng)};
    }
    if (field.default_value_json.has_value() && (rng() & 1ULL) != 0ULL) {
        if (auto parsed = rfl::json::read<rfl::Generic>(*field.default_value_json)) {
            if (std::holds_alternative<std::string>(parsed->get())) {
                return std::move(*parsed);
            }
        }
    }
    return rfl::Generic{"s_" + std::to_string(++next_symbol_serial)};
}

// NOLINTNEXTLINE(misc-no-recursion)
void synthesizeObjectFromSchema(
        ParameterSchema const & schema,
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        ContractFuzzSynthesisOptions const & options,
        std::vector<LiveContainerEntry> const & live_containers,
        std::vector<std::string> const & live_clocks,
        rfl::Generic::Object & out_obj,
        bool & io_satisfies_workspace);

// NOLINTNEXTLINE(misc-no-recursion)
[[nodiscard]] rfl::Generic synthesizeComplexOrPlainField(
        ParameterFieldDescriptor const & field,
        FuzzFieldBinding const & binding,
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        ContractFuzzSynthesisOptions const & options,
        std::vector<LiveContainerEntry> const & live_containers,
        std::vector<std::string> const & live_clocks,
        bool & io_satisfies_workspace) {
    if (field.is_variant && !field.variant_alternatives.empty()) {
        VariantAlternative const & alt =
                field.variant_alternatives[randomIndex(rng, field.variant_alternatives.size())];
        rfl::Generic::Object sub_obj;
        sub_obj[field.variant_discriminator] = rfl::Generic{alt.tag};
        if (alt.schema) {
            ContractFuzzSynthesisOptions sub_opts = options;
            sub_opts.field_bindings = nullptr;
            synthesizeObjectFromSchema(
                    *alt.schema,
                    dm,
                    rng,
                    next_symbol_serial,
                    sub_opts,
                    live_containers,
                    live_clocks,
                    sub_obj,
                    io_satisfies_workspace);
        }
        return rfl::Generic{std::move(sub_obj)};
    }
    if (field.type_name == "struct" && field.nested_schema) {
        ContractFuzzSynthesisOptions sub_opts = options;
        sub_opts.field_bindings = nullptr;
        rfl::Generic::Object sub_obj;
        synthesizeObjectFromSchema(
                *field.nested_schema,
                dm,
                rng,
                next_symbol_serial,
                sub_opts,
                live_containers,
                live_clocks,
                sub_obj,
                io_satisfies_workspace);
        return rfl::Generic{std::move(sub_obj)};
    }
    if (field.is_vector) {
        rfl::Generic::Array arr;
        std::size_t const len = randomIndex(rng, 4U);
        arr.reserve(len);
        for (std::size_t i = 0U; i < len; ++i) {
            arr.push_back(synthesizeScalarPlainValue(
                    field,
                    binding,
                    field.vector_element_type,
                    rng,
                    next_symbol_serial,
                    options.use_compact_generator_defaults));
        }
        return rfl::Generic{std::move(arr)};
    }
    return synthesizeScalarPlainValue(
            field,
            binding,
            field.type_name,
            rng,
            next_symbol_serial,
            options.use_compact_generator_defaults);
}

// NOLINTNEXTLINE(misc-no-recursion)
void synthesizeObjectFromSchema(
        ParameterSchema const & schema,
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        ContractFuzzSynthesisOptions const & options,
        std::vector<LiveContainerEntry> const & live_containers,
        std::vector<std::string> const & live_clocks,
        rfl::Generic::Object & out_obj,
        bool & io_satisfies_workspace) {
    std::vector<ParameterFieldDescriptor const *> entity_list_fields;
    std::vector<ParameterFieldDescriptor const *> group_id_fields;
    std::vector<ParameterFieldDescriptor const *> dependent_fields;

    // Pass 1: Independent fields
    for (ParameterFieldDescriptor const & field: schema.fields) {
        FuzzFieldBinding const & binding = lookupFieldBinding(options, field.name);

        if (binding.role == FuzzFieldRole::EntityIdList) {
            entity_list_fields.push_back(&field);
            continue;
        }
        if (binding.role == FuzzFieldRole::EntityGroupId) {
            group_id_fields.push_back(&field);
            continue;
        }
        if (!binding.related_field.empty()) {
            dependent_fields.push_back(&field);
            continue;
        }

        if (field.is_optional &&
            binding.role != FuzzFieldRole::ExistingTimeKey &&
            (rng() % 3ULL) == 0ULL) {
            continue;
        }

        switch (binding.role) {
            case FuzzFieldRole::PlainValue: {
                setOrReplaceObjectField(
                        out_obj,
                        field.name,
                        synthesizeComplexOrPlainField(
                                field,
                                binding,
                                dm,
                                rng,
                                next_symbol_serial,
                                options,
                                live_containers,
                                live_clocks,
                                io_satisfies_workspace));
                break;
            }
            case FuzzFieldRole::ExistingDataKey: {
                std::vector<LiveContainerEntry const *> candidates;
                for (LiveContainerEntry const & entry: live_containers) {
                    if (!containsString(options.excluded_primary_keys, entry.key) &&
                        matchesAllowedDataTypes(entry.data_type, binding.allowed_data_types)) {
                        candidates.push_back(&entry);
                    }
                }
                if (candidates.empty()) {
                    io_satisfies_workspace = false;
                    if (field.is_vector) {
                        setOrReplaceObjectField(
                                out_obj, field.name, rfl::Generic{rfl::Generic::Array{}});
                    } else {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{"__missing_data_" +
                                             std::to_string(++next_symbol_serial)});
                    }
                } else if (field.is_vector) {
                    rfl::Generic::Array arr;
                    std::size_t const k =
                            1U + randomIndex(rng, std::min<std::size_t>(3U, candidates.size()));
                    for (std::size_t i = 0U; i < k; ++i) {
                        arr.emplace_back(candidates[randomIndex(rng, candidates.size())]->key);
                    }
                    setOrReplaceObjectField(out_obj, field.name, rfl::Generic{std::move(arr)});
                } else {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{candidates[randomIndex(rng, candidates.size())]->key});
                }
                break;
            }
            case FuzzFieldRole::TargetDataKey: {
                if (binding.target_must_not_exist) {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{mintFreshDataKey(dm, next_symbol_serial)});
                } else {
                    std::vector<LiveContainerEntry const *> compatible;
                    for (LiveContainerEntry const & entry: live_containers) {
                        if (!containsString(options.excluded_primary_keys, entry.key) &&
                            matchesAllowedDataTypes(entry.data_type, binding.allowed_data_types)) {
                            compatible.push_back(&entry);
                        }
                    }
                    if (!compatible.empty() && (rng() & 1ULL) != 0ULL) {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{compatible[randomIndex(rng, compatible.size())]->key});
                    } else {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{mintFreshDataKey(dm, next_symbol_serial)});
                    }
                }
                break;
            }
            case FuzzFieldRole::ExistingTimeKey: {
                if (live_clocks.empty()) {
                    io_satisfies_workspace = false;
                    setOrReplaceObjectField(out_obj, field.name, rfl::Generic{"time"});
                } else {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{live_clocks[randomIndex(rng, live_clocks.size())]});
                }
                break;
            }
            case FuzzFieldRole::NewTimeKey: {
                setOrReplaceObjectField(
                        out_obj,
                        field.name,
                        rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                break;
            }
            case FuzzFieldRole::FrameIndex: {
                if (options.allow_runtime_frame_variables &&
                    field.type_name == "std::string" &&
                    (rng() % 5ULL) == 0ULL) {
                    char const * var_expr =
                            ((rng() & 1ULL) != 0ULL) ? "${mark_frame}" : "${current_frame}";
                    setOrReplaceObjectField(
                            out_obj, field.name, rfl::Generic{std::string{var_expr}});
                    break;
                }
                std::int64_t max_frame = kDefaultMaxFrameIndex;
                for (ParameterFieldDescriptor const & other: schema.fields) {
                    FuzzFieldBinding const & other_b = lookupFieldBinding(options, other.name);
                    if (other_b.role == FuzzFieldRole::ExistingDataKey) {
                        if (auto const k = getObjectString(out_obj, other.name)) {
                            EntityId const cid = dm.resolveDataKey(*k);
                            if (auto const tf = dm.getClock(dm.getClockId(cid));
                                tf && tf->getTotalFrameCount() > 0) {
                                max_frame = std::min<std::int64_t>(
                                        kDefaultMaxFrameIndex, tf->getTotalFrameCount() - 1);
                            }
                        }
                        break;
                    }
                }
                int const frame_val =
                        static_cast<int>(randomInt64(rng, 0, std::max<std::int64_t>(0, max_frame)));
                if (field.type_name == "std::string") {
                    setOrReplaceObjectField(
                            out_obj, field.name, rfl::Generic{std::to_string(frame_val)});
                } else {
                    setOrReplaceObjectField(out_obj, field.name, rfl::Generic{frame_val});
                }
                break;
            }
            case FuzzFieldRole::ScratchFilePath: {
                if (options.scratch_pool != nullptr &&
                    field.path_field_kind == PathFieldKind::FilePath &&
                    !options.scratch_pool->artifacts().empty()) {
                    auto const arts = options.scratch_pool->artifacts();
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{arts[randomIndex(rng, arts.size())].filepath});
                } else if (options.scratch_pool != nullptr) {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{options.scratch_pool->allocateSavePath(
                                    DM_DataType::Unknown, next_symbol_serial, rng)});
                } else {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{"/tmp/wt_scratch_" +
                                         std::to_string(++next_symbol_serial) + ".tmp"});
                }
                break;
            }
            case FuzzFieldRole::GeneratorName: {
                if (options.available_generators != nullptr &&
                    !options.available_generators->empty()) {
                    auto const & gens = *options.available_generators;
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{gens[randomIndex(rng, gens.size())].generator_name});
                } else {
                    std::vector<std::string> const & choices =
                            !binding.allowed_values_override.empty()
                                    ? binding.allowed_values_override
                                    : field.allowed_values;
                    if (!choices.empty()) {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{choices[randomIndex(rng, choices.size())]});
                    } else {
                        setOrReplaceObjectField(out_obj, field.name, rfl::Generic{"SineWave"});
                    }
                }
                break;
            }
            case FuzzFieldRole::FormatIdentifier:
            case FuzzFieldRole::DataTypeIdentifier: {
                std::vector<std::string> const & choices =
                        !binding.allowed_values_override.empty()
                                ? binding.allowed_values_override
                                : field.allowed_values;
                if (!choices.empty()) {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{choices[randomIndex(rng, choices.size())]});
                } else {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{
                                    (binding.role == FuzzFieldRole::FormatIdentifier)
                                            ? "csv"
                                            : "PointData"});
                }
                break;
            }
            case FuzzFieldRole::DynamicSubParams: {
                setOrReplaceObjectField(out_obj, field.name, rfl::Generic{rfl::Generic::Object{}});
                break;
            }
            case FuzzFieldRole::EntityGroupId:
            case FuzzFieldRole::EntityIdList:
                break;
        }
    }

    // Topologically order dependent_fields so 2-hop chains (filepath -> data_type -> data_key)
    // resolve cleanly regardless of C++ struct member declaration order.
    if (dependent_fields.size() > 1U) {
        std::vector<ParameterFieldDescriptor const *> ordered_deps;
        ordered_deps.reserve(dependent_fields.size());
        std::vector<std::uint8_t> placed(dependent_fields.size(), 0U);

        auto is_in_dependent_set = [&](std::string_view name) {
            for (std::size_t idx = 0U; idx < dependent_fields.size(); ++idx) {
                if (placed[idx] == 0U && dependent_fields[idx]->name == name) {
                    return true;
                }
            }
            return false;
        };

        while (ordered_deps.size() < dependent_fields.size()) {
            bool progress = false;
            for (std::size_t idx = 0U; idx < dependent_fields.size(); ++idx) {
                FuzzFieldBinding const & dep_b =
                        lookupFieldBinding(options, dependent_fields[idx]->name);
                if (placed[idx] == 0U && !is_in_dependent_set(dep_b.related_field)) {
                    placed[idx] = 1U;
                    ordered_deps.push_back(dependent_fields[idx]);
                    progress = true;
                }
            }
            if (!progress) {
                for (std::size_t idx = 0U; idx < dependent_fields.size(); ++idx) {
                    if (placed[idx] == 0U) {
                        placed[idx] = 1U;
                        ordered_deps.push_back(dependent_fields[idx]);
                    }
                }
            }
        }
        dependent_fields = std::move(ordered_deps);
    }

    // Pass 2a: Dependent fields referencing an already-synthesized sibling field
    for (ParameterFieldDescriptor const * field_ptr: dependent_fields) {
        ParameterFieldDescriptor const & field = *field_ptr;
        FuzzFieldBinding const & binding = lookupFieldBinding(options, field.name);
        auto const related_val = getObjectString(out_obj, binding.related_field);
        auto const related_bool = getObjectBool(out_obj, binding.related_field);

        switch (binding.role) {
            case FuzzFieldRole::PlainValue: {
                if (field.is_optional && !out_obj.get(binding.related_field)) {
                    break;
                }
                setOrReplaceObjectField(
                        out_obj,
                        field.name,
                        synthesizeComplexOrPlainField(
                                field,
                                binding,
                                dm,
                                rng,
                                next_symbol_serial,
                                options,
                                live_containers,
                                live_clocks,
                                io_satisfies_workspace));
                break;
            }
            case FuzzFieldRole::TargetDataKey: {
                if (related_bool.has_value()) {
                    std::vector<LiveContainerEntry const *> compatible;
                    for (LiveContainerEntry const & entry: live_containers) {
                        if (!containsString(options.excluded_primary_keys, entry.key) &&
                            matchesAllowedDataTypes(entry.data_type, binding.allowed_data_types)) {
                            compatible.push_back(&entry);
                        }
                    }
                    if (!*related_bool) {
                        if (!compatible.empty()) {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{
                                            compatible[randomIndex(rng, compatible.size())]->key});
                        } else {
                            io_satisfies_workspace = false;
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{"__missing_target_" +
                                                 std::to_string(++next_symbol_serial)});
                        }
                    } else if (!compatible.empty() && (rng() & 1ULL) != 0ULL) {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{compatible[randomIndex(rng, compatible.size())]->key});
                    } else {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{mintFreshDataKey(dm, next_symbol_serial)});
                    }
                    break;
                }
                if (lookupFieldBinding(options, binding.related_field).role ==
                            FuzzFieldRole::DataTypeIdentifier &&
                    related_val.has_value()) {
                    if (*related_val == "TimeFrame") {
                        bool const allow_ow = getObjectBool(out_obj, "overwrite").value_or(true);
                        if (allow_ow && !live_clocks.empty() && (rng() % 3ULL) == 0ULL) {
                            std::vector<std::string const *> non_shrinking;
                            for (std::string const & tk: live_clocks) {
                                if (auto const tf = dm.getTime(TimeKey(tk));
                                    tf && tf->getTotalFrameCount() <= 32) {
                                    non_shrinking.push_back(&tk);
                                }
                            }
                            if (!non_shrinking.empty()) {
                                setOrReplaceObjectField(
                                        out_obj,
                                        field.name,
                                        rfl::Generic{*non_shrinking[randomIndex(
                                                rng, non_shrinking.size())]});
                            } else {
                                setOrReplaceObjectField(
                                        out_obj,
                                        field.name,
                                        rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                            }
                        } else {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                        }
                    } else {
                        std::vector<LiveContainerEntry const *> candidates;
                        for (LiveContainerEntry const & entry: live_containers) {
                            if (!containsString(options.excluded_primary_keys, entry.key) &&
                                matchesAllowedDataTypes(
                                        entry.data_type, binding.allowed_data_types)) {
                                candidates.push_back(&entry);
                            }
                        }
                        if (!candidates.empty() && (rng() % 5ULL) < 2ULL) {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{
                                            candidates[randomIndex(rng, candidates.size())]->key});
                        } else {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{mintFreshDataKey(dm, next_symbol_serial)});
                        }
                    }
                    break;
                }
                if (binding.target_must_not_exist) {
                    if (related_val.has_value() && !related_val->empty() &&
                        (rng() % 12ULL) == 0ULL) {
                        setOrReplaceObjectField(out_obj, field.name, rfl::Generic{*related_val});
                    } else {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{mintFreshDataKey(dm, next_symbol_serial)});
                    }
                } else {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{mintFreshDataKey(dm, next_symbol_serial)});
                }
                break;
            }
            case FuzzFieldRole::NewTimeKey: {
                if (related_bool.has_value()) {
                    std::int64_t src_frames = 0;
                    for (ParameterFieldDescriptor const & sib: schema.fields) {
                        if (lookupFieldBinding(options, sib.name).role ==
                            FuzzFieldRole::ExistingTimeKey) {
                            if (auto const src_tk = getObjectString(out_obj, sib.name)) {
                                if (auto const tf = dm.getTime(TimeKey(*src_tk))) {
                                    src_frames = tf->getTotalFrameCount();
                                }
                            }
                            break;
                        }
                    }
                    if (src_frames > 128) {
                        for (ParameterFieldDescriptor const & sib: schema.fields) {
                            if (lookupFieldBinding(options, sib.name).role ==
                                        FuzzFieldRole::PlainValue &&
                                sib.type_name == "int" &&
                                sib.min_value.value_or(0.0) >= 1.0 &&
                                !sib.max_value.has_value()) {
                                setOrReplaceObjectField(
                                        out_obj,
                                        sib.name,
                                        rfl::Generic{(src_frames > 512) ? 1 : 2});
                            }
                        }
                    }

                    if (*related_bool && !live_clocks.empty() && (rng() & 1ULL) != 0ULL) {
                        std::vector<std::string const *> non_shrinking;
                        for (std::string const & tk: live_clocks) {
                            auto const tf = dm.getTime(TimeKey(tk));
                            if (tf &&
                                tf->getTotalFrameCount() <= std::max<std::int64_t>(src_frames, 1)) {
                                non_shrinking.push_back(&tk);
                            }
                        }
                        if (!non_shrinking.empty()) {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{*non_shrinking[randomIndex(
                                            rng, non_shrinking.size())]});
                        } else {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{live_clocks[randomIndex(rng, live_clocks.size())]});
                        }
                    } else {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                    }
                    break;
                }
                if (auto const * rel_desc = schema.field(binding.related_field);
                    rel_desc != nullptr &&
                    !rel_desc->allowed_values.empty() &&
                    containsString(rel_desc->allowed_values, "use_existing")) {
                    std::string const mode = related_val.value_or("create_new");
                    if (mode == "use_existing") {
                        std::vector<std::string const *> compatible_clocks;
                        for (std::string const & tk: live_clocks) {
                            if (auto const tf = dm.getTime(TimeKey(tk));
                                tf && tf->getTotalFrameCount() >= 20) {
                                compatible_clocks.push_back(&tk);
                            }
                        }
                        if (!compatible_clocks.empty()) {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{*compatible_clocks[randomIndex(
                                            rng, compatible_clocks.size())]});
                        } else {
                            setOrReplaceObjectField(
                                    out_obj, binding.related_field, rfl::Generic{"create_new"});
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                        }
                    } else if (mode == "overwrite") {
                        std::vector<std::string const *> non_shrinking;
                        for (std::string const & tk: live_clocks) {
                            if (auto const tf = dm.getTime(TimeKey(tk));
                                tf && tf->getTotalFrameCount() <= 8) {
                                non_shrinking.push_back(&tk);
                            }
                        }
                        if (!non_shrinking.empty() && (rng() % 3ULL) == 0ULL) {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{*non_shrinking[randomIndex(
                                            rng, non_shrinking.size())]});
                        } else {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                        }
                    } else {
                        bool can_omit = false;
                        if (field.is_optional) {
                            if (auto const out_k = getObjectString(out_obj, "output_key");
                                out_k.has_value() && !out_k->empty() &&
                                !dm.hasTime(TimeKey(*out_k + "_time"))) {
                                can_omit = ((rng() % 3ULL) == 0ULL);
                            }
                        }
                        if (!can_omit) {
                            setOrReplaceObjectField(
                                    out_obj,
                                    field.name,
                                    rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                        }
                    }
                    break;
                }
                if (related_val.has_value() && !related_val->empty() && (rng() % 12ULL) == 0ULL) {
                    setOrReplaceObjectField(out_obj, field.name, rfl::Generic{*related_val});
                } else {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                }
                break;
            }
            case FuzzFieldRole::ExistingDataKey: {
                EntityId const src_cid =
                        related_val.has_value() ? dm.resolveDataKey(*related_val) : EntityId{0};
                if (!src_cid.isValid()) {
                    io_satisfies_workspace = false;
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{"__missing_dst_" + std::to_string(++next_symbol_serial)});
                    break;
                }

                DM_DataType const required_dt = dm.getType(src_cid);
                EntityId const src_clock_id = dm.getClockId(src_cid);
                bool allow_cross_clock = true;
                if (!binding.cross_clock_flag_field.empty()) {
                    allow_cross_clock =
                            getObjectBool(out_obj, binding.cross_clock_flag_field).value_or(false);
                }

                std::vector<LiveContainerEntry const *> distinct_same_clock;
                std::vector<LiveContainerEntry const *> distinct_any_clock;
                for (LiveContainerEntry const & entry: live_containers) {
                    if (entry.data_type != required_dt || entry.container_id == src_cid) {
                        continue;
                    }
                    distinct_any_clock.push_back(&entry);
                    if (entry.clock_id == src_clock_id) {
                        distinct_same_clock.push_back(&entry);
                    }
                }

                std::vector<LiveContainerEntry const *> const & preferred =
                        allow_cross_clock ? distinct_any_clock : distinct_same_clock;
                if (!preferred.empty() &&
                    (!binding.prefer_distinct_from_related || (rng() % 12ULL) != 0ULL)) {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{preferred[randomIndex(rng, preferred.size())]->key});
                } else if (!allow_cross_clock && !distinct_any_clock.empty() &&
                           !binding.cross_clock_flag_field.empty()) {
                    setOrReplaceObjectField(
                            out_obj, binding.cross_clock_flag_field, rfl::Generic{true});
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{distinct_any_clock[randomIndex(
                                                                    rng, distinct_any_clock.size())]
                                                 ->key});
                } else {
                    setOrReplaceObjectField(out_obj, field.name, rfl::Generic{*related_val});
                }
                break;
            }
            case FuzzFieldRole::FrameIndex: {
                if (related_val.has_value() && related_val->starts_with("${")) {
                    if (*related_val == "${mark_frame}") {
                        char const * end_var =
                                ((rng() % 4ULL) == 0ULL) ? "${mark_frame}" : "${current_frame}";
                        setOrReplaceObjectField(
                                out_obj, field.name, rfl::Generic{std::string{end_var}});
                    } else {
                        setOrReplaceObjectField(out_obj, field.name, rfl::Generic{*related_val});
                    }
                    break;
                }
                std::int64_t lo = 0;
                if (auto const start_val = out_obj.get(binding.related_field)) {
                    std::visit(
                            [&](auto const & v) {
                                using V = std::decay_t<decltype(v)>;
                                if constexpr (std::is_integral_v<V> && !std::is_same_v<V, bool>) {
                                    lo = std::max<std::int64_t>(0, static_cast<std::int64_t>(v));
                                }
                            },
                            start_val->get());
                }
                std::int64_t const hi = std::max(lo, kDefaultMaxFrameIndex);
                int const frame_val = static_cast<int>(randomInt64(rng, lo, hi));
                if (field.type_name == "std::string") {
                    setOrReplaceObjectField(
                            out_obj, field.name, rfl::Generic{std::to_string(frame_val)});
                } else {
                    setOrReplaceObjectField(out_obj, field.name, rfl::Generic{frame_val});
                }
                break;
            }
            case FuzzFieldRole::ScratchFilePath: {
                DM_DataType dt = DM_DataType::Unknown;
                if (related_val.has_value()) {
                    dt = dm.getType(*related_val);
                }
                if (options.scratch_pool != nullptr) {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{options.scratch_pool->allocateSavePath(
                                    dt, next_symbol_serial, rng)});
                } else {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{"/tmp/wt_scratch_" +
                                         std::to_string(++next_symbol_serial) + ".csv"});
                }
                break;
            }
            case FuzzFieldRole::DataTypeIdentifier: {
                if (related_val.has_value()) {
                    if (DynamicGeneratorSpec const * gen_spec =
                                findGeneratorSpec(options, *related_val)) {
                        setOrReplaceObjectField(
                                out_obj, field.name, rfl::Generic{gen_spec->output_type});
                        break;
                    }
                    if (options.scratch_pool != nullptr) {
                        if (ScratchArtifactEntry const * art =
                                    options.scratch_pool->findByPath(*related_val)) {
                            setOrReplaceObjectField(
                                    out_obj, field.name, rfl::Generic{art->data_type_name});
                            break;
                        }
                    }
                }
                setOrReplaceObjectField(out_obj, field.name, rfl::Generic{"PointData"});
                break;
            }
            case FuzzFieldRole::FormatIdentifier: {
                if (related_val.has_value() && options.scratch_pool != nullptr) {
                    if (ScratchArtifactEntry const * art =
                                options.scratch_pool->findByPath(*related_val)) {
                        setOrReplaceObjectField(out_obj, field.name, rfl::Generic{art->format});
                        break;
                    }
                }
                setOrReplaceObjectField(out_obj, field.name, rfl::Generic{"csv"});
                break;
            }
            case FuzzFieldRole::DynamicSubParams: {
                if (related_val.has_value()) {
                    if (DynamicGeneratorSpec const * gen_spec =
                                findGeneratorSpec(options, *related_val)) {
                        ContractFuzzSynthesisOptions sub_opts = options;
                        sub_opts.use_compact_generator_defaults = true;
                        sub_opts.field_bindings = gen_spec->field_bindings.empty()
                                                          ? nullptr
                                                          : &gen_spec->field_bindings;
                        rfl::Generic::Object sub_obj;
                        synthesizeObjectFromSchema(
                                gen_spec->parameter_schema,
                                dm,
                                rng,
                                next_symbol_serial,
                                sub_opts,
                                live_containers,
                                live_clocks,
                                sub_obj,
                                io_satisfies_workspace);
                        setOrReplaceObjectField(
                                out_obj, field.name, rfl::Generic{std::move(sub_obj)});
                        break;
                    }
                    if (options.scratch_pool != nullptr) {
                        if (ScratchArtifactEntry const * art =
                                    options.scratch_pool->findByPath(*related_val)) {
                            if (!art->load_format_options_json.empty()) {
                                if (auto parsed = rfl::json::read<rfl::Generic>(
                                            art->load_format_options_json)) {
                                    setOrReplaceObjectField(
                                            out_obj, field.name, std::move(*parsed));
                                }
                            }
                            break;
                        }
                    }
                    DM_DataType const dt = dm.getType(*related_val);
                    std::string const save_opts_json =
                            ScratchArtifactPool::saveFormatOptionsJsonFor(dt);
                    if (!save_opts_json.empty()) {
                        if (auto parsed = rfl::json::read<rfl::Generic>(save_opts_json)) {
                            setOrReplaceObjectField(out_obj, field.name, std::move(*parsed));
                        }
                    } else if (!field.is_optional) {
                        setOrReplaceObjectField(
                                out_obj, field.name, rfl::Generic{rfl::Generic::Object{}});
                    }
                    break;
                }
                if (!field.is_optional) {
                    setOrReplaceObjectField(
                            out_obj, field.name, rfl::Generic{rfl::Generic::Object{}});
                }
                break;
            }
            default:
                break;
        }
    }

    // Pass 2b: Coordinated EntityIdList & EntityGroupId selection
    if (!entity_list_fields.empty() || !group_id_fields.empty()) {
        std::vector<GroupId> live_groups;
        if (auto const * gm = dm.getEntityGroupManager()) {
            live_groups = gm->getAllGroupIds();
            std::ranges::sort(live_groups);
        }

        bool use_entity_list = !entity_list_fields.empty();
        bool use_group_id = !group_id_fields.empty() && !live_groups.empty();
        if (use_entity_list && use_group_id) {
            std::uint64_t const mode = rng() % 4ULL;
            if (mode == 0ULL) {
                use_entity_list = false;
            } else if (mode == 1ULL || mode == 2ULL) {
                use_group_id = false;
            }
        }

        if (use_entity_list) {
            EntityId const max_alloc =
                    (dm.getEntityRegistry() != nullptr)
                            ? EntityId{static_cast<std::uint64_t>(
                                      dm.getEntityRegistry()->slotCount())}
                            : EntityId{8};
            for (ParameterFieldDescriptor const * ef: entity_list_fields) {
                FuzzFieldBinding const & ef_b = lookupFieldBinding(options, ef->name);
                EntityId bound_cid{0};
                if (!ef_b.related_field.empty()) {
                    if (auto const bound_key = getObjectString(out_obj, ef_b.related_field)) {
                        bound_cid = dm.resolveDataKey(*bound_key);
                    }
                }
                auto const owned_ids = collectOwnedDiscreteElements(dm, bound_cid);
                auto const picked_set = pickRandomEntityIdSubset(owned_ids, max_alloc, rng, 3U);
                rfl::Generic::Array id_arr;
                id_arr.reserve(picked_set.size());
                for (EntityId const eid: picked_set) {
                    if (eid.id <= static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
                        id_arr.emplace_back(static_cast<int>(eid.id));
                    }
                }
                setOrReplaceObjectField(out_obj, ef->name, rfl::Generic{std::move(id_arr)});
            }
        }

        if (use_group_id) {
            for (ParameterFieldDescriptor const * gf: group_id_fields) {
                GroupId const gid = live_groups[randomIndex(rng, live_groups.size())];
                setOrReplaceObjectField(
                        out_obj,
                        gf->name,
                        rfl::Generic{static_cast<int>(gid.id)});
            }
        }
    }
}

[[nodiscard]] bool injectNegativeDomainFault(
        ParameterSchema const & schema,
        ContractFuzzSynthesisOptions const & options,
        std::vector<LiveContainerEntry> const & live_containers,
        std::vector<std::string> const & live_clocks,
        std::mt19937_64 & rng,
        rfl::Generic::Object & obj) {
    struct FaultCandidate {
        enum Kind : std::uint8_t {
            MissingExistingDataKey,
            EmptyExistingDataKey,
            CollidingNewDataKey,
            MissingTargetWithoutCreateFlag,
            MismatchedTargetDataType,
            MissingExistingTimeKey,
            CollidingNewTimeKey,
            CollidingNewTimeKeyWithoutOverwrite,
            CrossClockWithoutFlag,
            MismatchedDestinationType,
            MismatchedExistingDataType,
            OmitBothEntityAndGroupSelection,
            UnknownGroupId,
            InvertedFrameRange,
            BelowMinIntegerValue,
            UnpairedOptionalPlainValue,
            UnknownGeneratorName,
            UnsupportedFormatIdentifier,
            UnknownDataTypeIdentifier,
            NonexistentScratchOpenFile
        } kind;
        std::string field_a;
        std::string field_b;
        std::string payload;
        int int_payload = 0;
    };

    std::vector<FaultCandidate> faults;
    bool has_opt_entity_list = false;
    bool has_opt_group_id = false;
    std::string entity_list_name;
    std::string group_id_name;

    for (ParameterFieldDescriptor const & field: schema.fields) {
        FuzzFieldBinding const & binding = lookupFieldBinding(options, field.name);

        if (binding.role == FuzzFieldRole::ExistingDataKey && !field.is_vector) {
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::MissingExistingDataKey,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = "__nonexistent_data_key__"});
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::EmptyExistingDataKey,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = ""});

            if (!binding.allowed_data_types.empty()) {
                for (LiveContainerEntry const & other_e: live_containers) {
                    if (!matchesAllowedDataTypes(other_e.data_type, binding.allowed_data_types)) {
                        faults.push_back(FaultCandidate{
                                .kind = FaultCandidate::MismatchedExistingDataType,
                                .field_a = field.name,
                                .field_b = {},
                                .payload = other_e.key});
                        break;
                    }
                }
            }

            if (!binding.related_field.empty()) {
                if (auto const src_key = getObjectString(obj, binding.related_field)) {
                    for (LiveContainerEntry const & src_e: live_containers) {
                        if (src_e.key != *src_key) {
                            continue;
                        }
                        for (LiveContainerEntry const & other_e: live_containers) {
                            if (other_e.data_type != src_e.data_type) {
                                faults.push_back(FaultCandidate{
                                        .kind = FaultCandidate::MismatchedDestinationType,
                                        .field_a = field.name,
                                        .field_b = {},
                                        .payload = other_e.key});
                                break;
                            }
                        }
                        if (!binding.cross_clock_flag_field.empty()) {
                            for (LiveContainerEntry const & other_e: live_containers) {
                                if (other_e.data_type == src_e.data_type &&
                                    other_e.clock_id != src_e.clock_id) {
                                    faults.push_back(FaultCandidate{
                                            .kind = FaultCandidate::CrossClockWithoutFlag,
                                            .field_a = field.name,
                                            .field_b = binding.cross_clock_flag_field,
                                            .payload = other_e.key});
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
            }
        } else if (binding.role == FuzzFieldRole::TargetDataKey) {
            if (binding.target_must_not_exist) {
                auto const old_key = binding.related_field.empty()
                                             ? std::nullopt
                                             : getObjectString(obj, binding.related_field);
                for (LiveContainerEntry const & entry: live_containers) {
                    if (!old_key.has_value() || entry.key != *old_key) {
                        faults.push_back(FaultCandidate{
                                .kind = FaultCandidate::CollidingNewDataKey,
                                .field_a = field.name,
                                .field_b = {},
                                .payload = entry.key});
                        break;
                    }
                }
            } else if (!binding.related_field.empty() &&
                       getObjectBool(obj, binding.related_field).has_value()) {
                faults.push_back(FaultCandidate{
                        .kind = FaultCandidate::MissingTargetWithoutCreateFlag,
                        .field_a = field.name,
                        .field_b = binding.related_field,
                        .payload = "__nonexistent_target_key__"});
                if (!binding.allowed_data_types.empty()) {
                    for (LiveContainerEntry const & entry: live_containers) {
                        if (!matchesAllowedDataTypes(entry.data_type, binding.allowed_data_types)) {
                            faults.push_back(FaultCandidate{
                                    .kind = FaultCandidate::MismatchedTargetDataType,
                                    .field_a = field.name,
                                    .field_b = {},
                                    .payload = entry.key});
                            break;
                        }
                    }
                }
            }
        } else if (binding.role == FuzzFieldRole::ExistingTimeKey) {
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::MissingExistingTimeKey,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = "__nonexistent_clock_key__"});
        } else if (binding.role == FuzzFieldRole::NewTimeKey) {
            if (!binding.related_field.empty() &&
                getObjectBool(obj, binding.related_field).has_value()) {
                if (!live_clocks.empty()) {
                    faults.push_back(FaultCandidate{
                            .kind = FaultCandidate::CollidingNewTimeKeyWithoutOverwrite,
                            .field_a = field.name,
                            .field_b = binding.related_field,
                            .payload = live_clocks.front()});
                }
            } else {
                auto const old_tk = binding.related_field.empty()
                                            ? std::nullopt
                                            : getObjectString(obj, binding.related_field);
                for (std::string const & tk: live_clocks) {
                    if (!old_tk.has_value() || tk != *old_tk) {
                        faults.push_back(FaultCandidate{
                                .kind = FaultCandidate::CollidingNewTimeKey,
                                .field_a = field.name,
                                .field_b = {},
                                .payload = tk});
                        break;
                    }
                }
            }
        } else if (binding.role == FuzzFieldRole::FrameIndex && !binding.related_field.empty()) {
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::InvertedFrameRange,
                    .field_a = binding.related_field,
                    .field_b = field.name,
                    .payload = {}});
        } else if (binding.role == FuzzFieldRole::PlainValue) {
            std::optional<double> const eff_min =
                    binding.min_value_override.has_value()
                            ? binding.min_value_override
                            : field.min_value;
            bool const eff_excl_min =
                    !binding.min_value_override.has_value() && field.is_exclusive_min;
            if (!field.is_optional && !field.is_vector && field.type_name == "int" &&
                eff_min.has_value()) {
                int const bad_val =
                        static_cast<int>(std::floor(*eff_min)) - (eff_excl_min ? 0 : 1);
                faults.push_back(FaultCandidate{
                        .kind = FaultCandidate::BelowMinIntegerValue,
                        .field_a = field.name,
                        .field_b = {},
                        .payload = {},
                        .int_payload = bad_val});
            }
            if (field.is_optional && !binding.related_field.empty() && field.type_name == "int") {
                faults.push_back(FaultCandidate{
                        .kind = FaultCandidate::UnpairedOptionalPlainValue,
                        .field_a = binding.related_field,
                        .field_b = field.name,
                        .payload = {},
                        .int_payload = 64});
            }
        } else if (binding.role == FuzzFieldRole::GeneratorName) {
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::UnknownGeneratorName,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = "__nonexistent_generator__"});
        } else if (binding.role == FuzzFieldRole::FormatIdentifier) {
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::UnsupportedFormatIdentifier,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = "__unsupported_format__"});
        } else if (binding.role == FuzzFieldRole::DataTypeIdentifier &&
                   binding.related_field != "generator_name") {
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::UnknownDataTypeIdentifier,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = "__UnknownDataType__"});
        } else if (binding.role == FuzzFieldRole::ScratchFilePath &&
                   field.path_field_kind == PathFieldKind::FilePath) {
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::NonexistentScratchOpenFile,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = "/tmp/__wt_definitely_missing_scratch_file_999999__.bin"});
        } else if (binding.role == FuzzFieldRole::EntityIdList && field.is_optional) {
            has_opt_entity_list = true;
            entity_list_name = field.name;
        } else if (binding.role == FuzzFieldRole::EntityGroupId && field.is_optional) {
            has_opt_group_id = true;
            group_id_name = field.name;
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::UnknownGroupId,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = {}});
        }
    }

    if (has_opt_entity_list && has_opt_group_id) {
        faults.push_back(FaultCandidate{
                .kind = FaultCandidate::OmitBothEntityAndGroupSelection,
                .field_a = entity_list_name,
                .field_b = group_id_name,
                .payload = {}});
    }

    if (faults.empty()) {
        return false;
    }

    FaultCandidate const & chosen = faults[randomIndex(rng, faults.size())];
    switch (chosen.kind) {
        case FaultCandidate::MissingExistingDataKey:
        case FaultCandidate::EmptyExistingDataKey:
        case FaultCandidate::CollidingNewDataKey:
        case FaultCandidate::MismatchedTargetDataType:
        case FaultCandidate::MissingExistingTimeKey:
        case FaultCandidate::CollidingNewTimeKey:
        case FaultCandidate::MismatchedDestinationType:
        case FaultCandidate::MismatchedExistingDataType:
        case FaultCandidate::UnknownGeneratorName:
        case FaultCandidate::UnsupportedFormatIdentifier:
        case FaultCandidate::UnknownDataTypeIdentifier:
            setOrReplaceObjectField(obj, chosen.field_a, rfl::Generic{chosen.payload});
            return true;
        case FaultCandidate::NonexistentScratchOpenFile:
            setOrReplaceObjectField(obj, chosen.field_a, rfl::Generic{chosen.payload});
            if (obj.get("format")) {
                setOrReplaceObjectField(obj, "format", rfl::Generic{"uint16_length"});
            }
            if (obj.get("data_type")) {
                setOrReplaceObjectField(obj, "data_type", rfl::Generic{"TimeFrame"});
            }
            return true;
        case FaultCandidate::MissingTargetWithoutCreateFlag:
        case FaultCandidate::CollidingNewTimeKeyWithoutOverwrite:
        case FaultCandidate::CrossClockWithoutFlag:
            setOrReplaceObjectField(obj, chosen.field_a, rfl::Generic{chosen.payload});
            setOrReplaceObjectField(obj, chosen.field_b, rfl::Generic{false});
            return true;
        case FaultCandidate::OmitBothEntityAndGroupSelection:
            eraseObjectField(obj, chosen.field_a);
            eraseObjectField(obj, chosen.field_b);
            return true;
        case FaultCandidate::UnknownGroupId:
            setOrReplaceObjectField(obj, chosen.field_a, rfl::Generic{999999});
            return true;
        case FaultCandidate::InvertedFrameRange:
            setOrReplaceObjectField(obj, chosen.field_a, rfl::Generic{20});
            setOrReplaceObjectField(obj, chosen.field_b, rfl::Generic{5});
            return true;
        case FaultCandidate::BelowMinIntegerValue:
            setOrReplaceObjectField(obj, chosen.field_a, rfl::Generic{chosen.int_payload});
            return true;
        case FaultCandidate::UnpairedOptionalPlainValue:
            setOrReplaceObjectField(obj, chosen.field_a, rfl::Generic{chosen.int_payload});
            eraseObjectField(obj, chosen.field_b);
            return true;
    }
    return false;
}

}// namespace

SynthesizedParamDraw SchemaParamSynthesizer::synthesizeContractFuzz(
        ParameterSchema const & schema,
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        ContractFuzzSynthesisOptions const & options) {
    auto const live_containers = collectLiveContainers(dm);
    auto const live_clocks = collectLiveClockKeys(dm);

    rfl::Generic::Object obj;
    bool satisfies = true;
    synthesizeObjectFromSchema(
            schema,
            dm,
            rng,
            next_symbol_serial,
            options,
            live_containers,
            live_clocks,
            obj,
            satisfies);

    bool injected_fault = false;
    if (options.negative_fault_probability > 0.0) {
        std::uniform_real_distribution<double> u01(0.0, 1.0);
        if (u01(rng) < options.negative_fault_probability) {
            injected_fault = injectNegativeDomainFault(
                    schema, options, live_containers, live_clocks, rng, obj);
        }
    }

    SynthesizedParamDraw draw;
    draw.params_json = rfl::json::write(rfl::Generic{std::move(obj)});
    draw.workspace_satisfies_schema = satisfies;
    draw.injected_negative_fault = injected_fault;
    return draw;
}

}// namespace Neuralyzer::TestStochastic
