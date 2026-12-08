/**
 * @file LoadConfigBuilder.cpp
 * @brief Implementation of Qt-free session load configuration extraction and JSON serialization.
 */

#include "LoadConfigBuilder.hpp"

#include "Core/CommandRecorder.hpp"
#include "Core/SequenceExecution.hpp"
#include "DataObjects/ChangeImageSize.hpp"
#include "IO/LoadData.hpp"
#include "UpsampleTimeFrame.hpp"

#include "DataManager/DataManager.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <rfl/json.hpp>
#include <utility>

namespace commands {

namespace {

[[nodiscard]] bool hasTemplatePlaceholder(std::string const & value) {
    return value.find("${") != std::string::npos;
}

/// Convert integral double values (e.g. 0.0 from rfl::Generic round-trips) back to JSON integers.
void normalizeJsonNumbers(nlohmann::json & root) {
    std::vector<nlohmann::json *> stack;
    stack.push_back(&root);

    while (!stack.empty()) {
        nlohmann::json * current = stack.back();
        stack.pop_back();

        if (current->is_object()) {
            for (auto & [k, v]: current->items()) {
                stack.push_back(&v);
            }
        } else if (current->is_array()) {
            for (auto & elem: *current) {
                stack.push_back(&elem);
            }
        } else if (current->is_number_float()) {
            double const d = current->get<double>();
            if (std::isfinite(d) && std::trunc(d) == d &&
                d >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
                d <= static_cast<double>(std::numeric_limits<int64_t>::max())) {
                *current = static_cast<int64_t>(d);
            }
        }
    }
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

    struct TrackedEntry {
        std::size_t order = 0;
        int tier = 2;// 0 = LoadData(TimeFrame), 1 = UpsampleTimeFrame, 2 = LoadData(data)
        LoadConfigItem item;
        std::optional<int> first_original_width;
        std::optional<int> first_original_height;
    };

    std::map<EntryKey, TrackedEntry> tracked;
    std::size_t next_order = 0;

    for (auto const & desc: recorder.trace()) {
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
                    .tier = is_tf ? 0 : 2,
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
                    .tier = 1,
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

    // Sort topologically: TimeFrames (tier 0) -> Upsampled TimeFrames (tier 1) -> Data (tier 2)
    std::vector<TrackedEntry> ordered;
    ordered.reserve(tracked.size());
    for (auto & [k, entry]: tracked) {
        ordered.push_back(std::move(entry));
    }
    std::ranges::sort(ordered, [](TrackedEntry const & a, TrackedEntry const & b) {
        if (a.tier != b.tier) {
            return a.tier < b.tier;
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

    for (auto const & item: items) {
        if (!item.selected) {
            continue;
        }
        seq.commands.push_back(item.load_command);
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
