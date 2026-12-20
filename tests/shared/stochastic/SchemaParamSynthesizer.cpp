/**
 * @file SchemaParamSynthesizer.cpp
 * @brief Implementation of dual-mode ParameterSchema JSON synthesis (FullRangeContractFuzz + Sobol)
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

[[nodiscard]] rfl::Generic synthesizeScalarPlainValue(
        ParameterFieldDescriptor const & field,
        std::string const & scalar_type,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial) {
    if (!field.allowed_values.empty()) {
        return rfl::Generic{field.allowed_values[randomIndex(rng, field.allowed_values.size())]};
    }
    if (scalar_type == "bool") {
        return rfl::Generic{(rng() & 1ULL) != 0ULL};
    }
    if (scalar_type == "int") {
        std::int64_t lo = -16;
        std::int64_t hi = 64;
        if (field.min_value.has_value()) {
            double const raw_min = *field.min_value;
            lo = static_cast<std::int64_t>(
                    field.is_exclusive_min ? (std::floor(raw_min) + 1.0) : std::ceil(raw_min));
        }
        if (field.max_value.has_value()) {
            double const raw_max = *field.max_value;
            hi = static_cast<std::int64_t>(
                    field.is_exclusive_max ? (std::ceil(raw_max) - 1.0) : std::floor(raw_max));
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
        return rfl::Generic{static_cast<int>(randomInt64(rng, lo, hi))};
    }
    if (scalar_type == "float" || scalar_type == "double") {
        double lo = -10.0;
        double hi = 10.0;
        if (field.min_value.has_value()) {
            double const eps = std::max(1e-5, std::abs(*field.min_value) * 1e-4);
            lo = field.is_exclusive_min ? (*field.min_value + eps) : *field.min_value;
        }
        if (field.max_value.has_value()) {
            double const eps = std::max(1e-5, std::abs(*field.max_value) * 1e-4);
            hi = field.is_exclusive_max ? (*field.max_value - eps) : *field.max_value;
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
        sub_obj.insert(field.variant_discriminator, rfl::Generic{alt.tag});
        if (alt.schema) {
            synthesizeObjectFromSchema(
                    *alt.schema,
                    dm,
                    rng,
                    next_symbol_serial,
                    options,
                    live_containers,
                    live_clocks,
                    sub_obj,
                    io_satisfies_workspace);
        }
        return rfl::Generic{std::move(sub_obj)};
    }
    if (field.type_name == "struct" && field.nested_schema) {
        rfl::Generic::Object sub_obj;
        synthesizeObjectFromSchema(
                *field.nested_schema,
                dm,
                rng,
                next_symbol_serial,
                options,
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
                    field, field.vector_element_type, rng, next_symbol_serial));
        }
        return rfl::Generic{std::move(arr)};
    }
    return synthesizeScalarPlainValue(field, field.type_name, rng, next_symbol_serial);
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

    // Pass 1: Independent fields (PlainValue, independent ExistingDataKey / ExistingTimeKey / TargetDataKey / NewTimeKey / FrameIndex)
    for (ParameterFieldDescriptor const & field: schema.fields) {
        if (field.semantic == SchemaFieldSemantic::EntityIdList) {
            entity_list_fields.push_back(&field);
            continue;
        }
        if (field.semantic == SchemaFieldSemantic::EntityGroupId) {
            group_id_fields.push_back(&field);
            continue;
        }
        if (!field.related_field.empty()) {
            dependent_fields.push_back(&field);
            continue;
        }

        if (field.is_optional && (rng() % 3ULL) == 0ULL) {
            continue;
        }

        switch (field.semantic) {
            case SchemaFieldSemantic::PlainValue: {
                setOrReplaceObjectField(
                        out_obj,
                        field.name,
                        synthesizeComplexOrPlainField(
                                field,
                                dm,
                                rng,
                                next_symbol_serial,
                                options,
                                live_containers,
                                live_clocks,
                                io_satisfies_workspace));
                break;
            }
            case SchemaFieldSemantic::ExistingDataKey: {
                std::vector<LiveContainerEntry const *> candidates;
                for (LiveContainerEntry const & entry: live_containers) {
                    if (!containsString(options.excluded_primary_keys, entry.key) &&
                        matchesAllowedDataTypes(entry.data_type, field.allowed_data_types)) {
                        candidates.push_back(&entry);
                    }
                }
                if (candidates.empty()) {
                    io_satisfies_workspace = false;
                    if (field.is_vector) {
                        setOrReplaceObjectField(out_obj, field.name, rfl::Generic{rfl::Generic::Array{}});
                    } else {
                        setOrReplaceObjectField(
                                out_obj,
                                field.name,
                                rfl::Generic{"__missing_data_" + std::to_string(++next_symbol_serial)});
                    }
                } else if (field.is_vector) {
                    rfl::Generic::Array arr;
                    std::size_t const k = 1U + randomIndex(rng, std::min<std::size_t>(3U, candidates.size()));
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
            case SchemaFieldSemantic::TargetDataKey: {
                if (field.target_must_not_exist) {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{mintFreshDataKey(dm, next_symbol_serial)});
                } else {
                    std::vector<LiveContainerEntry const *> compatible;
                    for (LiveContainerEntry const & entry: live_containers) {
                        if (!containsString(options.excluded_primary_keys, entry.key) &&
                            matchesAllowedDataTypes(entry.data_type, field.allowed_data_types)) {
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
            case SchemaFieldSemantic::ExistingTimeKey: {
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
            case SchemaFieldSemantic::NewTimeKey: {
                setOrReplaceObjectField(
                        out_obj,
                        field.name,
                        rfl::Generic{mintFreshClockKey(dm, next_symbol_serial)});
                break;
            }
            case SchemaFieldSemantic::FrameIndex: {
                std::int64_t max_frame = kDefaultMaxFrameIndex;
                if (!live_clocks.empty()) {
                    if (auto const tf = dm.getTime(TimeKey(live_clocks.front()))) {
                        if (tf->getTotalFrameCount() > 0) {
                            max_frame = static_cast<std::int64_t>(tf->getTotalFrameCount()) - 1;
                        }
                    }
                }
                setOrReplaceObjectField(
                        out_obj,
                        field.name,
                        rfl::Generic{static_cast<int>(randomInt64(rng, 0, std::max<std::int64_t>(0, max_frame)))});
                break;
            }
            case SchemaFieldSemantic::ScratchFilePath: {
                setOrReplaceObjectField(
                        out_obj,
                        field.name,
                        rfl::Generic{"/tmp/wt_scratch_" + std::to_string(++next_symbol_serial) + ".tmp"});
                break;
            }
            case SchemaFieldSemantic::EntityGroupId:
            case SchemaFieldSemantic::EntityIdList:
                break;
        }
    }

    // Pass 2a: Dependent fields referencing an already-synthesized sibling field
    for (ParameterFieldDescriptor const * field_ptr: dependent_fields) {
        ParameterFieldDescriptor const & field = *field_ptr;
        auto const related_val = getObjectString(out_obj, field.related_field);

        switch (field.semantic) {
            case SchemaFieldSemantic::TargetDataKey: {
                if (field.target_must_not_exist) {
                    // ~8% chance of self-rename no-op (old_key == new_key), 92% fresh non-colliding alias
                    if (related_val.has_value() && !related_val->empty() && (rng() % 12ULL) == 0ULL) {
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
            case SchemaFieldSemantic::NewTimeKey: {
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
            case SchemaFieldSemantic::ExistingDataKey: {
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
                if (!field.cross_clock_flag_field.empty()) {
                    allow_cross_clock = getObjectBool(out_obj, field.cross_clock_flag_field).value_or(false);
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
                    (!field.prefer_distinct_from_related || (rng() % 12ULL) != 0ULL)) {
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{preferred[randomIndex(rng, preferred.size())]->key});
                } else if (!allow_cross_clock && !distinct_any_clock.empty() &&
                           !field.cross_clock_flag_field.empty()) {
                    // Upgrade convert_clock to true so cross-clock sibling containers can transfer validly!
                    setOrReplaceObjectField(out_obj, field.cross_clock_flag_field, rfl::Generic{true});
                    setOrReplaceObjectField(
                            out_obj,
                            field.name,
                            rfl::Generic{distinct_any_clock[randomIndex(rng, distinct_any_clock.size())]->key});
                } else {
                    // Fallback to self-key (idempotent no-op transfer) when only 1 container of required_dt lives
                    setOrReplaceObjectField(out_obj, field.name, rfl::Generic{*related_val});
                }
                break;
            }
            case SchemaFieldSemantic::FrameIndex: {
                std::int64_t lo = 0;
                if (auto const start_val = out_obj.get(field.related_field)) {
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
                setOrReplaceObjectField(
                        out_obj,
                        field.name,
                        rfl::Generic{static_cast<int>(randomInt64(rng, lo, hi))});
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
                use_entity_list = false;// group_id only
            } else if (mode == 1ULL || mode == 2ULL) {
                use_group_id = false;// entity_ids only
            }
            // mode == 3 -> engage BOTH entity_ids and group_id!
        }

        if (use_entity_list) {
            EntityId const max_alloc =
                    (dm.getEntityRegistry() != nullptr)
                            ? EntityId{static_cast<std::uint64_t>(dm.getEntityRegistry()->slotCount())}
                            : EntityId{8};
            for (ParameterFieldDescriptor const * ef: entity_list_fields) {
                EntityId bound_cid{0};
                if (!ef->related_field.empty()) {
                    if (auto const bound_key = getObjectString(out_obj, ef->related_field)) {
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
        std::vector<LiveContainerEntry> const & live_containers,
        std::vector<std::string> const & live_clocks,
        std::mt19937_64 & rng,
        rfl::Generic::Object & obj) {
    struct FaultCandidate {
        enum Kind : std::uint8_t {
            MissingExistingDataKey,
            EmptyExistingDataKey,
            CollidingNewDataKey,
            MissingExistingTimeKey,
            CollidingNewTimeKey,
            CrossClockWithoutFlag,
            MismatchedDestinationType,
            OmitBothEntityAndGroupSelection,
            UnknownGroupId
        } kind;
        std::string field_a;
        std::string field_b;
        std::string payload;
    };

    std::vector<FaultCandidate> faults;
    bool has_opt_entity_list = false;
    bool has_opt_group_id = false;
    std::string entity_list_name;
    std::string group_id_name;

    for (ParameterFieldDescriptor const & field: schema.fields) {
        if (field.semantic == SchemaFieldSemantic::ExistingDataKey && !field.is_vector) {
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

            if (!field.related_field.empty()) {
                if (auto const src_key = getObjectString(obj, field.related_field)) {
                    // Find a different-type container or cross-clock container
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
                        if (!field.cross_clock_flag_field.empty()) {
                            for (LiveContainerEntry const & other_e: live_containers) {
                                if (other_e.data_type == src_e.data_type &&
                                    other_e.clock_id != src_e.clock_id) {
                                    faults.push_back(FaultCandidate{
                                            .kind = FaultCandidate::CrossClockWithoutFlag,
                                            .field_a = field.name,
                                            .field_b = field.cross_clock_flag_field,
                                            .payload = other_e.key});
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
            }
        } else if (field.semantic == SchemaFieldSemantic::TargetDataKey &&
                   field.target_must_not_exist) {
            auto const old_key = field.related_field.empty()
                                         ? std::nullopt
                                         : getObjectString(obj, field.related_field);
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
        } else if (field.semantic == SchemaFieldSemantic::ExistingTimeKey) {
            faults.push_back(FaultCandidate{
                    .kind = FaultCandidate::MissingExistingTimeKey,
                    .field_a = field.name,
                    .field_b = {},
                    .payload = "__nonexistent_clock_key__"});
        } else if (field.semantic == SchemaFieldSemantic::NewTimeKey) {
            auto const old_tk = field.related_field.empty()
                                        ? std::nullopt
                                        : getObjectString(obj, field.related_field);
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
        } else if (field.semantic == SchemaFieldSemantic::EntityIdList && field.is_optional) {
            has_opt_entity_list = true;
            entity_list_name = field.name;
        } else if (field.semantic == SchemaFieldSemantic::EntityGroupId && field.is_optional) {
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
        case FaultCandidate::MissingExistingTimeKey:
        case FaultCandidate::CollidingNewTimeKey:
        case FaultCandidate::MismatchedDestinationType:
            setOrReplaceObjectField(obj, chosen.field_a, rfl::Generic{chosen.payload});
            return true;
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
            injected_fault =
                    injectNegativeDomainFault(schema, live_containers, live_clocks, rng, obj);
        }
    }

    SynthesizedParamDraw draw;
    draw.params_json = rfl::json::write(rfl::Generic{std::move(obj)});
    draw.workspace_satisfies_schema = satisfies;
    draw.injected_negative_fault = injected_fault;
    return draw;
}

std::vector<std::string> SchemaParamSynthesizer::synthesizeSobolHypercube(
        ParameterSchema const & schema,
        std::string const & baseline_json,
        parameter_schema::SobolPerturbationOptions const & options) {
    return parameter_schema::generateSobolPerturbations(schema, baseline_json, options);
}

}// namespace Neuralyzer::TestStochastic
