/**
 * @file LoadConfigBuilder.cpp
 * @brief Implementation of Qt-free session load configuration extraction and JSON serialization.
 */

#include "LoadConfigBuilder.hpp"

#include "Core/CommandRecorder.hpp"
#include "Core/SequenceExecution.hpp"
#include "Core/VariableSubstitution.hpp"
#include "CreateDerivedTimeFrame.hpp"
#include "CreateLinearTimeFrame.hpp"
#include "CreateMaxValueTimeFrame.hpp"
#include "DataObjects/ChangeImageSize.hpp"
#include "DeclareTimeFrame.hpp"
#include "IO/LoadData.hpp"
#include "UpsampleTimeFrame.hpp"

#include "DataManager/DataManager.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <queue>
#include <rfl/json.hpp>
#include <set>
#include <unordered_map>
#include <utility>

namespace commands {

namespace {

[[nodiscard]] bool hasTemplatePlaceholder(std::string const & value) {
    return value.find("${") != std::string::npos;
}

/// Parse a CommandDescriptor's parameters into a normalized nlohmann::json object.
[[nodiscard]] std::optional<nlohmann::json> parseParamsObject(CommandDescriptor const & desc) {
    if (!desc.parameters.has_value()) {
        return std::nullopt;
    }
    auto const json_str = rfl::json::write(desc.parameters.value());
    auto parsed = nlohmann::json::parse(json_str, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return std::nullopt;
    }
    normalizeJsonNumbers(parsed);
    return parsed;
}

/// Build a CommandDescriptor from a command name and a normalized nlohmann::json parameter object.
[[nodiscard]] std::optional<CommandDescriptor> makeDescriptor(
        std::string const & command_name,
        nlohmann::json const & params_obj,
        std::optional<std::string> const & description = std::nullopt) {
    auto parsed_generic = rfl::json::read<rfl::Generic>(params_obj.dump());
    if (!parsed_generic) {
        return std::nullopt;
    }
    CommandDescriptor desc;
    desc.command_name = command_name;
    desc.parameters = std::move(parsed_generic.value());
    desc.description = description;
    return desc;
}

/// Rewrite absolute filepath fields under @p common_root to "${<var>}/<relative>".
void parameterizeSequencePaths(CommandSequenceDescriptor & seq,
                               std::filesystem::path const & common_root,
                               std::string const & variable_name) {
    auto const norm_root = std::filesystem::absolute(common_root).lexically_normal();
    std::string const prefix = "${" + variable_name + "}/";

    for (auto & desc: seq.commands) {
        if (desc.command_name != "LoadData") {
            continue;
        }
        auto params_opt = parseParamsObject(desc);
        if (!params_opt || !params_opt->contains("filepath") || !(*params_opt)["filepath"].is_string()) {
            continue;
        }
        auto const raw = (*params_opt)["filepath"].get<std::string>();
        if (raw.empty() || hasTemplatePlaceholder(raw)) {
            continue;
        }
        std::filesystem::path const p(raw);
        if (!p.is_absolute()) {
            continue;
        }
        auto const rel = p.lexically_normal().lexically_relative(norm_root);
        if (!rel.empty()) {
            auto const rel_str = rel.generic_string();
            if (!rel_str.starts_with("..")) {
                (*params_opt)["filepath"] = prefix + rel_str;
                if (auto updated = makeDescriptor(desc.command_name, *params_opt, desc.description)) {
                    desc = std::move(*updated);
                }
            }
        }
    }
}

/// Compute the longest common directory prefix between two normalized absolute directory paths.
[[nodiscard]] std::filesystem::path intersectDirectoryPaths(
        std::filesystem::path const & a,
        std::filesystem::path const & b) {
    std::filesystem::path common;
    auto it_a = a.begin();
    auto it_b = b.begin();
    while (it_a != a.end() && it_b != b.end() && *it_a == *it_b) {
        common /= *it_a;
        ++it_a;
        ++it_b;
    }
    return common;
}

}// namespace

std::vector<LoadConfigItem> extractLoadConfigItems(
        CommandRecorder const & recorder,
        DataManager * dm) {
    struct EntryKey {
        bool is_timeframe = false;
        std::string key;
        auto operator<=>(EntryKey const &) const = default;
    };

    enum class TrackedKind : std::uint8_t {
        Tier0Clock,        // LoadData(TimeFrame) or CreateLinearTimeFrame
        UpsampleClock,     // UpsampleTimeFrame (classified post-dedup into Tier 1 or Tier 3)
        DataLoad,          // LoadData(non-TimeFrame) -> Tier 2
        SyntheticDataClock,// CreateMaxValueTimeFrame or CreateDerivedTimeFrame -> Tier 3
    };

    struct TrackedEntry {
        std::size_t order = 0;
        TrackedKind kind = TrackedKind::DataLoad;
        int tier = 2;
        std::size_t topo_rank = 0;
        std::string upstream_clock_dep;
        LoadConfigItem item;
        std::optional<int> first_original_width;
        std::optional<int> first_original_height;
    };

    std::map<EntryKey, TrackedEntry> tracked;
    std::size_t next_order = 0;

    for (auto const & desc: recorder.trace()) {
        if (desc.command_name == "DeclareTimeFrame") {
            continue;// Synthesized on demand by buildLoadConfigSequence
        }
        if (desc.command_name == "LoadData") {
            auto params_opt = parseParamsObject(desc);
            if (!params_opt) {
                continue;
            }
            auto parsed = rfl::json::read<LoadDataParams, rfl::DefaultIfMissing>(params_opt->dump());
            if (!parsed) {
                continue;
            }
            auto const & p = parsed.value();
            if (p.data_key.empty() || p.data_type.empty() || p.filepath.empty() || p.format.empty()) {
                continue;
            }

            bool const is_tf = (p.data_type == "TimeFrame");
            EntryKey const ek{.is_timeframe = is_tf, .key = p.data_key};

            LoadConfigItem item;
            item.data_key = p.data_key;
            item.data_type = p.data_type;
            item.format = p.format;
            item.filepath = p.filepath;
            item.time_key = is_tf ? std::nullopt : p.time_key;
            item.load_command = desc;
            item.selected = true;

            // Replacing an existing entry automatically drops any pre-reload ChangeImageSize.
            tracked[ek] = TrackedEntry{
                    .order = next_order++,
                    .kind = is_tf ? TrackedKind::Tier0Clock : TrackedKind::DataLoad,
                    .tier = is_tf ? 0 : 2,
                    .item = std::move(item),
            };
        } else if (desc.command_name == "CreateLinearTimeFrame") {
            auto params_opt = parseParamsObject(desc);
            if (!params_opt) {
                continue;
            }
            auto parsed =
                    rfl::json::read<CreateLinearTimeFrameParams, rfl::DefaultIfMissing>(
                            params_opt->dump());
            if (!parsed) {
                continue;
            }
            auto const & p = parsed.value();
            if (p.output_time_key.empty() || p.count <= 0) {
                continue;
            }

            EntryKey const ek{.is_timeframe = true, .key = p.output_time_key};

            LoadConfigItem item;
            item.data_key = p.output_time_key;
            item.data_type = "TimeFrame";
            item.format = "linear";
            item.load_command = desc;
            item.selected = true;

            tracked[ek] = TrackedEntry{
                    .order = next_order++,
                    .kind = TrackedKind::Tier0Clock,
                    .tier = 0,
                    .item = std::move(item),
            };
        } else if (desc.command_name == "UpsampleTimeFrame") {
            auto params_opt = parseParamsObject(desc);
            if (!params_opt) {
                continue;
            }
            auto parsed = rfl::json::read<UpsampleTimeFrameParams, rfl::DefaultIfMissing>(params_opt->dump());
            if (!parsed) {
                continue;
            }
            auto const & p = parsed.value();
            if (p.output_time_key.empty() || p.source_time_key.empty()) {
                continue;
            }

            EntryKey const ek{.is_timeframe = true, .key = p.output_time_key};

            LoadConfigItem item;
            item.data_key = p.output_time_key;
            item.data_type = "TimeFrame";
            item.format = "upsample";
            item.time_key = p.source_time_key;
            item.load_command = desc;
            item.selected = true;

            tracked[ek] = TrackedEntry{
                    .order = next_order++,
                    .kind = TrackedKind::UpsampleClock,
                    .tier = 1,
                    .upstream_clock_dep = p.source_time_key,
                    .item = std::move(item),
            };
        } else if (desc.command_name == "CreateMaxValueTimeFrame") {
            auto params_opt = parseParamsObject(desc);
            if (!params_opt) {
                continue;
            }
            auto parsed =
                    rfl::json::read<CreateMaxValueTimeFrameParams, rfl::DefaultIfMissing>(
                            params_opt->dump());
            if (!parsed) {
                continue;
            }
            auto const & p = parsed.value();
            if (p.output_time_key.empty() || p.source_data_key.empty()) {
                continue;
            }

            EntryKey const ek{.is_timeframe = true, .key = p.output_time_key};

            LoadConfigItem item;
            item.data_key = p.output_time_key;
            item.data_type = "TimeFrame";
            item.format = "max_value";
            item.load_command = desc;
            item.selected = true;

            tracked[ek] = TrackedEntry{
                    .order = next_order++,
                    .kind = TrackedKind::SyntheticDataClock,
                    .tier = 3,
                    .item = std::move(item),
            };
        } else if (desc.command_name == "CreateDerivedTimeFrame") {
            auto params_opt = parseParamsObject(desc);
            if (!params_opt) {
                continue;
            }
            auto parsed =
                    rfl::json::read<CreateDerivedTimeFrameParams, rfl::DefaultIfMissing>(
                            params_opt->dump());
            if (!parsed) {
                continue;
            }
            auto const & p = parsed.value();
            if (p.output_time_key.empty() || p.source_time_key.empty() ||
                p.source_series_key.empty() || p.source_type.empty()) {
                continue;
            }

            EntryKey const ek{.is_timeframe = true, .key = p.output_time_key};

            LoadConfigItem item;
            item.data_key = p.output_time_key;
            item.data_type = "TimeFrame";
            item.format = "derived";
            item.time_key = p.source_time_key;
            item.load_command = desc;
            item.selected = true;

            tracked[ek] = TrackedEntry{
                    .order = next_order++,
                    .kind = TrackedKind::SyntheticDataClock,
                    .tier = 3,
                    .upstream_clock_dep = p.source_time_key,
                    .item = std::move(item),
            };
        } else if (desc.command_name == "ChangeImageSize") {
            auto params_opt = parseParamsObject(desc);
            if (!params_opt) {
                continue;
            }
            auto parsed = rfl::json::read<ChangeImageSizeParams, rfl::DefaultIfMissing>(params_opt->dump());
            if (!parsed) {
                continue;
            }
            auto const & p = parsed.value();
            if (p.data_key.empty() || p.width <= 0 || p.height <= 0) {
                continue;
            }

            EntryKey const ek{.is_timeframe = false, .key = p.data_key};
            auto it = tracked.find(ek);
            if (it == tracked.end()) {
                continue;// Ignore resizes for keys not loaded via LoadData
            }

            auto & entry = it->second;
            if (!entry.first_original_width.has_value() && p.original_width.has_value()) {
                entry.first_original_width = p.original_width;
            }
            if (!entry.first_original_height.has_value() && p.original_height.has_value()) {
                entry.first_original_height = p.original_height;
            }

            // Build collapsed final ChangeImageSize preserving initial original dims if present.
            ChangeImageSizeParams collapsed;
            collapsed.data_key = p.data_key;
            collapsed.width = p.width;
            collapsed.height = p.height;
            collapsed.original_width = entry.first_original_width;
            collapsed.original_height = entry.first_original_height;

            auto collapsed_json = nlohmann::json::parse(rfl::json::write(collapsed), nullptr, false);
            if (!collapsed_json.is_discarded() && collapsed_json.is_object()) {
                if (auto collapsed_desc = makeDescriptor("ChangeImageSize", collapsed_json, desc.description)) {
                    entry.item.resize_command = std::move(*collapsed_desc);
                }
            }
        }
    }

    // Reconcile against live DataManager state when available
    if (dm != nullptr) {
        auto const all_keys = dm->getAllKeys();
        for (auto it = tracked.begin(); it != tracked.end();) {
            auto & entry = it->second;
            if (it->first.is_timeframe) {
                if (!dm->getTime(TimeKey(entry.item.data_key))) {
                    it = tracked.erase(it);
                    continue;
                }
                ++it;
                continue;
            }

            bool const direct_exists = dm->getDataVariant(entry.item.data_key).has_value();
            std::string const batch_prefix = entry.item.data_key + "_";
            std::string first_batch_key;
            for (auto const & k: all_keys) {
                if (k.starts_with(batch_prefix)) {
                    first_batch_key = k;
                    break;
                }
            }
            bool const batch_exists = !first_batch_key.empty();

            if (!direct_exists && !batch_exists) {
                it = tracked.erase(it);
                continue;
            }

            entry.item.is_batch = (!direct_exists && batch_exists);

            // Sync current TimeKey binding if the user changed clocks after loading
            std::string const & probe_key = direct_exists ? entry.item.data_key : first_batch_key;
            std::string const live_time_key = dm->getTimeKey(probe_key).str();
            std::string const recorded_time_key = entry.item.time_key.value_or("time");
            if (!live_time_key.empty() && live_time_key != recorded_time_key) {
                entry.item.time_key = live_time_key;
                if (auto params_opt = parseParamsObject(entry.item.load_command)) {
                    (*params_opt)["time_key"] = live_time_key;
                    if (auto updated = makeDescriptor(
                                entry.item.load_command.command_name,
                                *params_opt,
                                entry.item.load_command.description)) {
                        entry.item.load_command = std::move(*updated);
                    }
                }
            }

            ++it;
        }
    }

    // Post-dedup tier classification:
    //   Tier 0: LoadData(TimeFrame), CreateLinearTimeFrame
    //   Tier 1: UpsampleTimeFrame chains depending solely on Tier-0 or external clocks
    //   Tier 2: LoadData(data)
    //   Tier 3: CreateMaxValueTimeFrame, CreateDerivedTimeFrame, and UpsampleTimeFrame
    //           chains transitively depending on any Tier-3 clock
    std::vector<TrackedEntry> ordered;
    ordered.reserve(tracked.size());
    for (auto & [k, entry]: tracked) {
        (void) k;
        ordered.push_back(std::move(entry));
    }

    std::set<std::string> tier3_clocks;
    for (auto const & entry: ordered) {
        if (entry.kind == TrackedKind::SyntheticDataClock) {
            tier3_clocks.insert(entry.item.data_key);
        }
    }
    bool promoted = true;
    while (promoted) {
        promoted = false;
        for (auto & entry: ordered) {
            if (entry.kind == TrackedKind::UpsampleClock && entry.tier != 3 &&
                !entry.upstream_clock_dep.empty() &&
                tier3_clocks.contains(entry.upstream_clock_dep)) {
                entry.tier = 3;
                tier3_clocks.insert(entry.item.data_key);
                promoted = true;
            }
        }
    }

    auto assignTopoRanksForTier = [&](int const target_tier) {
        std::vector<std::size_t> tier_indices;
        std::unordered_map<std::string, std::size_t> index_by_clock;
        for (std::size_t i = 0; i < ordered.size(); ++i) {
            if (ordered[i].tier == target_tier) {
                tier_indices.push_back(i);
                index_by_clock.emplace(ordered[i].item.data_key, i);
            }
        }
        if (tier_indices.size() <= 1U) {
            return;
        }

        std::unordered_map<std::size_t, std::vector<std::size_t>> adj;
        std::unordered_map<std::size_t, std::size_t> in_degree;
        for (std::size_t const idx: tier_indices) {
            in_degree.emplace(idx, 0U);
        }
        for (std::size_t const idx: tier_indices) {
            auto const & dep = ordered[idx].upstream_clock_dep;
            if (!dep.empty()) {
                if (auto const it = index_by_clock.find(dep);
                    it != index_by_clock.end() && it->second != idx) {
                    adj[it->second].push_back(idx);
                    ++in_degree[idx];
                }
            }
        }

        using OrderPair = std::pair<std::size_t, std::size_t>;// (order, index)
        std::priority_queue<OrderPair, std::vector<OrderPair>, std::greater<>> ready;
        for (std::size_t const idx: tier_indices) {
            if (in_degree[idx] == 0U) {
                ready.emplace(ordered[idx].order, idx);
            }
        }

        std::size_t next_rank = 1U;
        std::set<std::size_t> visited;
        while (!ready.empty()) {
            auto const [ord, u] = ready.top();
            (void) ord;
            ready.pop();
            ordered[u].topo_rank = next_rank++;
            visited.insert(u);
            if (auto const adj_it = adj.find(u); adj_it != adj.end()) {
                for (std::size_t const v: adj_it->second) {
                    if (--in_degree[v] == 0U) {
                        ready.emplace(ordered[v].order, v);
                    }
                }
            }
        }

        // Cycle fallback: append any remaining unvisited nodes in recorded order
        if (visited.size() < tier_indices.size()) {
            std::vector<std::size_t> remaining;
            for (std::size_t const idx: tier_indices) {
                if (!visited.contains(idx)) {
                    remaining.push_back(idx);
                }
            }
            std::ranges::sort(remaining, [&](std::size_t const a, std::size_t const b) {
                return ordered[a].order < ordered[b].order;
            });
            for (std::size_t const idx: remaining) {
                ordered[idx].topo_rank = next_rank++;
            }
        }
    };

    assignTopoRanksForTier(1);
    assignTopoRanksForTier(3);

    std::ranges::sort(ordered, [](TrackedEntry const & a, TrackedEntry const & b) {
        if (a.tier != b.tier) {
            return a.tier < b.tier;
        }
        if (a.topo_rank != b.topo_rank) {
            return a.topo_rank < b.topo_rank;
        }
        return a.order < b.order;
    });

    std::vector<LoadConfigItem> result;
    result.reserve(ordered.size());
    for (auto & entry: ordered) {
        result.push_back(std::move(entry.item));
    }
    return result;
}

std::optional<std::filesystem::path> findCommonParentDir(
        std::vector<LoadConfigItem> const & items) {
    std::optional<std::filesystem::path> common;

    for (auto const & item: items) {
        if (!item.selected || item.filepath.empty() || hasTemplatePlaceholder(item.filepath)) {
            continue;
        }
        std::filesystem::path const p(item.filepath);
        if (!p.is_absolute()) {
            continue;
        }
        auto const norm_parent = p.lexically_normal().parent_path();
        if (norm_parent.empty()) {
            continue;
        }

        if (!common.has_value()) {
            common = norm_parent;
        } else {
            common = intersectDirectoryPaths(*common, norm_parent);
        }
    }

    if (!common.has_value() || common->empty()) {
        return std::nullopt;
    }

    // Do not treat bare filesystem root ("/" or "C:/") as a useful session root
    if (*common == common->root_path()) {
        return std::nullopt;
    }

    return common;
}

CommandSequenceDescriptor buildLoadConfigSequence(
        std::vector<LoadConfigItem> const & items,
        LoadConfigBuildOptions const & opts) {
    CommandSequenceDescriptor seq;
    if (!opts.sequence_name.empty()) {
        seq.name = opts.sequence_name;
    }

    // Identify selected Tier-3 clocks (data-derived clocks + transitive upsamples)
    std::set<std::string> selected_tier3_clocks;
    for (auto const & item: items) {
        if (!item.selected) {
            continue;
        }
        if (item.load_command.command_name == "CreateMaxValueTimeFrame" ||
            item.load_command.command_name == "CreateDerivedTimeFrame") {
            if (!item.data_key.empty()) {
                selected_tier3_clocks.insert(item.data_key);
            }
        }
    }
    bool added_upsample = true;
    while (added_upsample) {
        added_upsample = false;
        for (auto const & item: items) {
            if (!item.selected || item.load_command.command_name != "UpsampleTimeFrame" ||
                item.data_key.empty() || selected_tier3_clocks.contains(item.data_key)) {
                continue;
            }
            std::string src_tk = item.time_key.value_or("");
            if (src_tk.empty()) {
                if (auto const params_opt = parseParamsObject(item.load_command);
                    params_opt && params_opt->contains("source_time_key") &&
                    (*params_opt)["source_time_key"].is_string()) {
                    src_tk = (*params_opt)["source_time_key"].get<std::string>();
                }
            }
            if (!src_tk.empty() && selected_tier3_clocks.contains(src_tk)) {
                selected_tier3_clocks.insert(item.data_key);
                added_upsample = true;
            }
        }
    }

    // Prepend DeclareTimeFrame(clock, reject_if_populated=false) ONLY when a selected
    // Tier-2 LoadData(data) entry binds to a clock produced by a selected Tier-3 item.
    std::set<std::string> predeclared_clocks;
    for (auto const & item: items) {
        if (!item.selected || item.load_command.command_name != "LoadData" ||
            item.data_type == "TimeFrame") {
            continue;
        }
        std::string target_tk = item.time_key.value_or("");
        if (target_tk.empty()) {
            if (auto const params_opt = parseParamsObject(item.load_command);
                params_opt && params_opt->contains("time_key") &&
                (*params_opt)["time_key"].is_string()) {
                target_tk = (*params_opt)["time_key"].get<std::string>();
            }
        }
        if (target_tk.empty()) {
            target_tk = "time";
        }
        if (selected_tier3_clocks.contains(target_tk) &&
            predeclared_clocks.insert(target_tk).second) {
            if (auto decl_desc = makeDescriptor(
                        "DeclareTimeFrame",
                        nlohmann::json{{"time_key", target_tk},
                                       {"reject_if_populated", false}})) {
                seq.commands.push_back(std::move(*decl_desc));
            }
        }
    }

    for (auto const & item: items) {
        if (!item.selected) {
            continue;
        }
        CommandDescriptor cmd_to_emit = item.load_command;
        if (item.data_type == "TimeFrame" && predeclared_clocks.contains(item.data_key)) {
            if (auto params_opt = parseParamsObject(cmd_to_emit)) {
                (*params_opt)["overwrite"] = true;
                if (auto updated = makeDescriptor(
                            cmd_to_emit.command_name,
                            *params_opt,
                            cmd_to_emit.description)) {
                    cmd_to_emit = std::move(*updated);
                }
            }
        }
        seq.commands.push_back(std::move(cmd_to_emit));
        if (item.resize_command.has_value()) {
            seq.commands.push_back(*item.resize_command);
        }
    }

    switch (opts.path_mode) {
        case LoadConfigPathMode::RelativeToOutputFile: {
            if (opts.output_json_dir.has_value() && !opts.output_json_dir->empty()) {
                seq = relativizeSequencePaths(seq, *opts.output_json_dir);
            }
            break;
        }
        case LoadConfigPathMode::ParameterizeCommonRoot: {
            std::string const var_name =
                    opts.root_variable_name.empty() ? "session_dir" : opts.root_variable_name;
            if (auto common = findCommonParentDir(items)) {
                std::map<std::string, std::string> vars;
                vars[var_name] = common->generic_string();
                seq.variables = std::move(vars);
                parameterizeSequencePaths(seq, *common, var_name);
            }
            break;
        }
        case LoadConfigPathMode::Absolute:
            break;
    }

    return seq;
}

std::string serializeLoadConfigJson(CommandSequenceDescriptor const & seq) {
    auto root = nlohmann::json::parse(rfl::json::write(seq), nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return "{}";
    }

    normalizeJsonNumbers(root);

    // Strip null optional top-level fields and empty variables map for clean output
    for (auto it = root.begin(); it != root.end();) {
        bool const is_empty_vars =
                (it.key() == "variables" && it.value().is_object() && it.value().empty());
        if (it.value().is_null() || is_empty_vars) {
            it = root.erase(it);
        } else {
            ++it;
        }
    }

    // Strip null optional fields on individual command descriptors (e.g. description: null)
    if (root.contains("commands") && root["commands"].is_array()) {
        for (auto & cmd: root["commands"]) {
            if (!cmd.is_object()) {
                continue;
            }
            for (auto it = cmd.begin(); it != cmd.end();) {
                if (it.value().is_null()) {
                    it = cmd.erase(it);
                } else {
                    ++it;
                }
            }
            if (cmd.contains("parameters") && cmd["parameters"].is_object()) {
                auto & params = cmd["parameters"];
                for (auto it = params.begin(); it != params.end();) {
                    if (it.value().is_null()) {
                        it = params.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
        }
    }

    return root.dump(2);
}

}// namespace commands
