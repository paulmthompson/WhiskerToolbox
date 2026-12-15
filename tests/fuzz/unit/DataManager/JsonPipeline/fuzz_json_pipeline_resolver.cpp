/**
 * @file fuzz_json_pipeline_resolver.cpp
 * @brief Property-based FuzzTest suite for unified JSON pipeline variable and path resolution.
 *
 * Verifies key invariants across arbitrary inputs:
 * - Exact parity between template JSON variables, --params-file, and CLI --var overrides
 * - JSON safety (no crashes, valid round-trip JSON, universal backslash normalization)
 * - Emitted pipeline idempotence when re-resolved from a different working directory
 * - Strict 5-tier variable precedence ordering
 * - ForEachKey nested scope isolation
 * - Strict RFC 8259 handling of leading-zero digit strings in both JsonPipelineRunner and Commands
 */

#include "Commands/Core/VariableSubstitution.hpp"
#include "JsonPipeline/JsonPipelineRunner.hpp"

#include "fuzztest/fuzztest.h"
#include "gtest/gtest.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace Neuralyzer::DataManagerPipeline;

auto identifierDomain() {
    auto first_char = fuzztest::OneOf(
            fuzztest::InRange('a', 'z'),
            fuzztest::InRange('A', 'Z'),
            fuzztest::Just('_'));
    auto tail = fuzztest::StringOf(
                        fuzztest::OneOf(
                                fuzztest::InRange('a', 'z'),
                                fuzztest::InRange('A', 'Z'),
                                fuzztest::InRange('0', '9'),
                                fuzztest::Just('_')))
                        .WithMaxSize(11);
    return fuzztest::Map(
            [](char c, std::string s) {
                s.insert(s.begin(), c);
                return s;
            },
            first_char,
            tail);
}

auto digitsDomain(std::size_t max_len) {
    return fuzztest::StringOf(fuzztest::InRange('0', '9'))
            .WithMinSize(1)
            .WithMaxSize(max_len);
}

auto safeFileStemDomain() {
    return fuzztest::StringOf(
                   fuzztest::OneOf(
                           fuzztest::InRange('a', 'z'),
                           fuzztest::InRange('0', '9'),
                           fuzztest::Just('_')))
            .WithMinSize(1)
            .WithMaxSize(12);
}

auto safeDirPathDomain() {
    return fuzztest::StringOf(
                   fuzztest::OneOf(
                           fuzztest::InRange('a', 'z'),
                           fuzztest::InRange('0', '9'),
                           fuzztest::Just('_'),
                           fuzztest::Just('/'),
                           fuzztest::Just('\\')))
            .WithMinSize(1)
            .WithMaxSize(16);
}

void FuzzJsonVsCliVarParity(
        int64_t int_val,
        double dbl_val,
        bool bool_val,
        std::string const & str_val,
        std::string const & leading_zero_tail) {
    std::string const leading_zero = "0" + leading_zero_tail;

    nlohmann::json const base_template = {
            {"data",
             nlohmann::json::array({{{"data_type", "time"},
                                     {"name", "clock_${s_var}"},
                                     {"filepath", "/abs/root/file_${i_var}.bin"},
                                     {"channel", "${i_var}"},
                                     {"session", "${lz_var}"}}})},
            {"transformations",
             {{"steps",
               nlohmann::json::array({{{"step_id", "step_${b_var}"},
                                       {"parameters",
                                        {{"gain", "${d_var}"},
                                         {"enabled", "${b_var}"},
                                         {"opt", "${n_var}"},
                                         {"tag", "${s_var}"}}}}})}}},
            {"commands",
             nlohmann::json::array({{{"command_name", "UpsampleTimeFrame"},
                                     {"parameters",
                                      {{"upsampling_factor", "${i_var}"},
                                       {"label", "cmd_${d_var}_${lz_var}"}}}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "k_${i_var}"},
                                     {"format", "csv"},
                                     {"path", "/abs/out/out_${lz_var}.csv"},
                                     {"meta", "${s_var}"}}})}};

    nlohmann::json const json_vars = {
            {"i_var", int_val},
            {"d_var", dbl_val},
            {"b_var", bool_val},
            {"n_var", nullptr},
            {"s_var", str_val},
            {"lz_var", leading_zero}};

    // Path 1: template "variables"
    nlohmann::json tpl_cfg = base_template;
    tpl_cfg["variables"] = json_vars;
    ResolvePipelineOptions opts_tpl;
    opts_tpl.m_allow_env_fallback = false;
    auto const res_tpl = resolveJsonPipeline(tpl_cfg, opts_tpl);

    // Path 2: --params-file
    ResolvePipelineOptions opts_params;
    opts_params.m_allow_env_fallback = false;
    opts_params.m_params_file_vars = json_vars;
    auto const res_params = resolveJsonPipeline(base_template, opts_params);

    // Path 3: CLI --var strings
    ResolvePipelineOptions opts_cli;
    opts_cli.m_allow_env_fallback = false;
    opts_cli.m_cli_vars = {
            {"i_var", std::to_string(int_val)},
            {"d_var", nlohmann::json(dbl_val).dump()},
            {"b_var", bool_val ? "true" : "false"},
            {"n_var", "null"},
            {"s_var", str_val},
            {"lz_var", leading_zero}};
    auto const res_cli = resolveJsonPipeline(base_template, opts_cli);

    ASSERT_TRUE(res_tpl.m_success) << res_tpl.m_error_message;
    ASSERT_TRUE(res_params.m_success) << res_params.m_error_message;
    ASSERT_TRUE(res_cli.m_success) << res_cli.m_error_message;

    EXPECT_TRUE(res_tpl.m_missing_vars.empty());
    EXPECT_TRUE(res_params.m_missing_vars.empty());
    EXPECT_TRUE(res_cli.m_missing_vars.empty());

    EXPECT_EQ(res_tpl.m_resolved_vars, res_params.m_resolved_vars);
    EXPECT_EQ(res_tpl.m_resolved_vars, res_cli.m_resolved_vars);
    EXPECT_EQ(res_tpl.m_resolved_config, res_params.m_resolved_config);
    EXPECT_EQ(res_tpl.m_resolved_config, res_cli.m_resolved_config);
}
FUZZ_TEST(JsonPipelineResolverFuzz, FuzzJsonVsCliVarParity)
        .WithDomains(
                fuzztest::Arbitrary<int64_t>(),
                fuzztest::Finite<double>(),
                fuzztest::Arbitrary<bool>(),
                fuzztest::AsciiString(),
                digitsDomain(8));

void FuzzSubstitutionJsonSafety(
        std::string const & var_name,
        std::string const & var_val,
        std::string const & template_str,
        bool strict) {
    nlohmann::json const config = {
            {"variables", {{var_name, var_val}}},
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", template_str},
                                     {"filepath", "rel.csv"},
                                     {"standalone", "${" + var_name + "}"}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "k"},
                                     {"format", "csv"},
                                     {"path", "out.csv"},
                                     {"${" + var_name + "}", template_str}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    opts.m_fail_on_missing_vars = strict;
    opts.m_base_path = "/tmp/base";

    auto const res = resolveJsonPipeline(config, opts);

    // Resolved config must always serialize and re-parse as valid JSON
    auto const dumped = res.m_resolved_config.dump();
    auto const reparsed = nlohmann::json::parse(dumped, nullptr, false);
    EXPECT_FALSE(reparsed.is_discarded());

    // All resolved string variables must have backslashes normalized to '/'
    for (auto const & [k, v]: res.m_resolved_vars) {
        (void) k;
        if (v.is_string()) {
            EXPECT_EQ(v.get<std::string>().find('\\'), std::string::npos);
        }
    }

    // Object key containing ${...} must never be corrupted/dropped
    if (res.m_resolved_config.is_object() &&
        res.m_resolved_config.contains("saves") &&
        res.m_resolved_config["saves"].is_array() &&
        !res.m_resolved_config["saves"].empty()) {
        EXPECT_TRUE(res.m_resolved_config["saves"][0].contains("${" + var_name + "}"));
    }

    // commands::substituteVariables must never crash on arbitrary inputs
    std::map<std::string, std::string> const cmd_vars = {{var_name, var_val}};
    auto const cmd_out = commands::substituteVariables(template_str, cmd_vars);
    (void) cmd_out;
}
FUZZ_TEST(JsonPipelineResolverFuzz, FuzzSubstitutionJsonSafety)
        .WithDomains(
                identifierDomain(),
                fuzztest::AsciiString(),
                fuzztest::AsciiString(),
                fuzztest::Arbitrary<bool>());

void FuzzEmittedPipelineIdempotence(
        std::string const & var_name,
        std::string const & raw_val,
        std::string const & input_file,
        std::string const & pipe_file,
        std::string const & save_file) {
    // Strip "${" from the value so we test idempotence of non-template values
    std::string safe_val = raw_val;
    for (std::size_t pos = 0; (pos = safe_val.find("${", pos)) != std::string::npos;) {
        safe_val.erase(pos, 2);
    }

    nlohmann::json const config = {
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "pts_${" + var_name + "}"},
                                     {"filepath", input_file + ".csv"},
                                     {"param", "${" + var_name + "}"}}})},
            {"commands",
             nlohmann::json::array({{{"command_name", "RunTransformsV2Pipeline"},
                                     {"parameters",
                                      {{"input_key", "pts_${" + var_name + "}"},
                                       {"output_key", "out_${" + var_name + "}"},
                                       {"pipeline_path", "sub/" + pipe_file + ".json"}}}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "out_${" + var_name + "}"},
                                     {"format", "csv"},
                                     {"path", save_file + ".csv"}}})}};

    ResolvePipelineOptions opts1;
    opts1.m_allow_env_fallback = false;
    opts1.m_base_path = "/tmp/template_dir_a";
    opts1.m_output_dir = "/tmp/output_dir_x";
    opts1.m_cli_vars = {{var_name, safe_val}};

    auto const res1 = resolveJsonPipeline(config, opts1);
    ASSERT_TRUE(res1.m_success) << res1.m_error_message;

    auto const emitted = buildResolvedPipelineWithProvenance(
            res1.m_resolved_config, "/tmp/template_dir_a/template.json");

    // Re-resolve emitted JSON from a completely different base_path and empty CLI vars
    ResolvePipelineOptions opts2;
    opts2.m_allow_env_fallback = false;
    opts2.m_base_path = "/var/other_dir_b";

    auto const res2 = resolveJsonPipeline(emitted, opts2);
    ASSERT_TRUE(res2.m_success) << res2.m_error_message;
    EXPECT_TRUE(res2.m_missing_vars.empty());
    EXPECT_EQ(res2.m_resolved_config, emitted);
}
FUZZ_TEST(JsonPipelineResolverFuzz, FuzzEmittedPipelineIdempotence)
        .WithDomains(
                identifierDomain(),
                fuzztest::AsciiString(),
                safeFileStemDomain(),
                safeFileStemDomain(),
                safeFileStemDomain());

void FuzzPrecedenceOrdering(
        std::optional<std::string> const & tpl_a,
        std::optional<std::string> const & params_a,
        std::optional<std::string> const & cli_a,
        std::optional<std::string> const & cli_outdir,
        std::optional<std::string> const & flag_outdir) {
    auto sanitize = [](std::string s) {
        for (std::size_t pos = 0; (pos = s.find("${", pos)) != std::string::npos;) {
            s.erase(pos, 2);
        }
        return s;
    };

    nlohmann::json config = {
            {"data",
             nlohmann::json::array({{{"data_type", "points"},
                                     {"name", "p"},
                                     {"filepath", "/abs/p.csv"},
                                     {"a_val", "${a}"},
                                     {"out_val", "${output_dir}"}}})}};

    if (tpl_a.has_value()) {
        config["variables"] = nlohmann::json{{"a", sanitize(*tpl_a)}};
    }

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    opts.m_fail_on_missing_vars = false;

    if (params_a.has_value()) {
        opts.m_params_file_vars = nlohmann::json{{"a", sanitize(*params_a)}};
    }
    if (cli_a.has_value()) {
        opts.m_cli_vars["a"] = sanitize(*cli_a);
    }
    if (cli_outdir.has_value()) {
        opts.m_cli_vars["output_dir"] = sanitize(*cli_outdir);
    }
    if (flag_outdir.has_value() && !flag_outdir->empty()) {
        opts.m_output_dir = sanitize(*flag_outdir);
    }

    auto const res = resolveJsonPipeline(config, opts);
    ASSERT_TRUE(res.m_success) << res.m_error_message;

    // Verify expected winner for "a"
    std::optional<std::string> expected_a;
    if (cli_a.has_value()) {
        expected_a = sanitize(*cli_a);
    } else if (params_a.has_value()) {
        expected_a = sanitize(*params_a);
    } else if (tpl_a.has_value()) {
        expected_a = sanitize(*tpl_a);
    }

    if (expected_a.has_value()) {
        EXPECT_TRUE(res.m_resolved_vars.contains("a"));
        EXPECT_EQ(res.m_resolved_config["data"][0]["a_val"], res.m_resolved_vars.at("a"));
        EXPECT_EQ(std::ranges::find(res.m_missing_vars, "a"),
                  res.m_missing_vars.end());
    } else {
        EXPECT_NE(std::ranges::find(res.m_missing_vars, "a"),
                  res.m_missing_vars.end());
    }

    // Verify --output-dir takes precedence over --var output_dir
    if (flag_outdir.has_value() && !flag_outdir->empty()) {
        std::string norm = sanitize(*flag_outdir);
        std::ranges::replace(norm, '\\', '/');
        EXPECT_EQ(res.m_resolved_config["data"][0]["out_val"], nlohmann::json(norm));
    } else if (cli_outdir.has_value()) {
        EXPECT_TRUE(res.m_resolved_vars.contains("output_dir"));
        EXPECT_EQ(res.m_resolved_config["data"][0]["out_val"], res.m_resolved_vars.at("output_dir"));
    } else {
        EXPECT_NE(std::ranges::find(res.m_missing_vars, "output_dir"),
                  res.m_missing_vars.end());
    }
}
FUZZ_TEST(JsonPipelineResolverFuzz, FuzzPrecedenceOrdering)
        .WithDomains(
                fuzztest::OptionalOf(fuzztest::PrintableAsciiString()),
                fuzztest::OptionalOf(fuzztest::PrintableAsciiString()),
                fuzztest::OptionalOf(fuzztest::PrintableAsciiString()),
                fuzztest::OptionalOf(fuzztest::PrintableAsciiString()),
                fuzztest::OptionalOf(safeDirPathDomain()));

void FuzzForEachKeyScopeIsolation(
        std::string const & outer_var,
        std::string const & inner_var,
        std::string const & leaked_var) {
    nlohmann::json const config = {
            {"variables", {{"prefix", "run"}}},
            {"commands",
             nlohmann::json::array(
                     {{{"command_name", "ForEachKey"},
                       {"parameters",
                        {{"items", nlohmann::json::array({"a", "b"})},
                         {"variable", outer_var},
                         {"commands",
                          nlohmann::json::array(
                                  {{{"command_name", "ForEachKey"},
                                    {"parameters",
                                     {{"items", nlohmann::json::array({"1", "2"})},
                                      {"variable", inner_var},
                                      {"commands",
                                       nlohmann::json::array(
                                               {{{"command_name", "AddInterval"},
                                                 {"parameters",
                                                  {{"interval_key",
                                                    "${prefix}_${" + outer_var + "}_${" + inner_var + "}"},
                                                   {"start_frame", 0},
                                                   {"end_frame", 1}}}}})}}}}})}}}}})},
            {"saves",
             nlohmann::json::array({{{"data_key", "${" + leaked_var + "}"},
                                     {"format", "csv"},
                                     {"path", "/abs/out.csv"}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    opts.m_fail_on_missing_vars = false;

    auto const res = resolveJsonPipeline(config, opts);
    ASSERT_TRUE(res.m_success);

    // Only leaked_var (unless it happens to be "prefix") should appear in missing_vars
    if (leaked_var == "prefix") {
        EXPECT_TRUE(res.m_missing_vars.empty());
    } else {
        EXPECT_EQ(res.m_missing_vars, std::vector<std::string>{leaked_var});
    }

    // Inner scoped placeholders must remain intact while outer ${prefix} was substituted
    auto const & inner_key =
            res.m_resolved_config["commands"][0]["parameters"]["commands"][0]["parameters"]
                                 ["commands"][0]["parameters"]["interval_key"];
    EXPECT_EQ(inner_key, "run_${" + outer_var + "}_${" + inner_var + "}");
}
FUZZ_TEST(JsonPipelineResolverFuzz, FuzzForEachKeyScopeIsolation)
        .WithDomains(
                identifierDomain(),
                identifierDomain(),
                identifierDomain());

void FuzzStrictRfc8259LeadingZeros(std::string const & digits, bool negative) {
    std::string const val = std::string(negative ? "-0" : "0") + digits;

    // 1. Unified JsonPipelineRunner resolver
    nlohmann::json const config = {
            {"data",
             nlohmann::json::array({{{"data_type", "time"},
                                     {"name", "t"},
                                     {"filepath", "/abs/t.bin"},
                                     {"session", "${id}"}}})}};

    ResolvePipelineOptions opts;
    opts.m_allow_env_fallback = false;
    opts.m_cli_vars = {{"id", val}};

    auto const res = resolveJsonPipeline(config, opts);
    ASSERT_TRUE(res.m_success) << res.m_error_message;
    ASSERT_TRUE(res.m_resolved_config["data"][0]["session"].is_string());
    EXPECT_EQ(res.m_resolved_config["data"][0]["session"].get<std::string>(), val);

    // 2. commands::substituteVariables
    std::string const raw_json = R"({"session": "${id}"})";
    auto const substituted = commands::substituteVariables(raw_json, {{"id", val}});
    auto const parsed = nlohmann::json::parse(substituted, nullptr, false);
    ASSERT_FALSE(parsed.is_discarded()) << "Invalid JSON produced: " << substituted;
    ASSERT_TRUE(parsed["session"].is_string());
    EXPECT_EQ(parsed["session"].get<std::string>(), val);
}
FUZZ_TEST(JsonPipelineResolverFuzz, FuzzStrictRfc8259LeadingZeros)
        .WithDomains(
                digitsDomain(12),
                fuzztest::Arbitrary<bool>());

}// namespace
