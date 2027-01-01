#!/usr/bin/env python3
"""Unit tests for tools/ci/run_nightly_fuzz.py."""

from __future__ import annotations

import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

CI_DIR = pathlib.Path(__file__).resolve().parent
if str(CI_DIR) not in sys.path:
    sys.path.insert(0, str(CI_DIR))

import run_nightly_fuzz as runner


class ParseFuzzTestStatsTest(unittest.TestCase):
    def test_scientific_notation_and_final_integer_no_summing(self) -> None:
        sample = """\
[ RUN      ] Suite.MyFuzz
[*] Fuzzing timeout set to: 60s
[.] Sanitizer coverage enabled. Counter map size: 12000
Total runs: 500
Edges covered: 120
Total runs: 1.24e+04
Edges covered: 350
Total runs: 12380
Edges covered: 350
Total edges: 12000
[       OK ] Suite.MyFuzz (1234 ms)
[  PASSED  ] 1 test.
"""
        stats = runner._parse_fuzztest_stats(sample)
        self.assertEqual(stats["total_runs"], 12380)
        self.assertEqual(stats["max_edges_covered"], 350)
        self.assertEqual(stats["total_edges"], 12000)
        self.assertEqual(stats["tests_passed"], 1)

    def test_scientific_notation_without_final_integer(self) -> None:
        sample = """\
[ RUN      ] Suite.MyFuzz
Total runs: 950
Total runs: 1.23e+04
Total runs: 2.5e+05
"""
        stats = runner._parse_fuzztest_stats(sample)
        self.assertEqual(stats["total_runs"], 250000)

    def test_multi_test_binary_sums_per_test_max(self) -> None:
        sample = """\
[ RUN      ] Suite.First
Total runs: 100
Total runs: 1.5e+03
Total runs: 1505
[       OK ] Suite.First (10 ms)
[ RUN      ] Suite.Second
Total runs: 200
Total runs: 2.0e+03
[       OK ] Suite.Second (20 ms)
[  PASSED  ] 2 tests.
"""
        stats = runner._parse_fuzztest_stats(sample)
        self.assertEqual(stats["total_runs"], 3505)
        self.assertEqual(stats["tests_passed"], 2)


class CrashOutputRegexTest(unittest.TestCase):
    def test_benign_strings_do_not_false_trigger(self) -> None:
        benign_lines = [
            "INFO: non-fatal parse warning on fuzzed payload",
            "WARNING: encountered non-FATAL token in JSON",
            "debug: parsed lowercase fatal keyword from fuzzed input",
            "Fuzzing completed cleanly with 0 fatal errors",
        ]
        for text in benign_lines:
            with self.subTest(text=text):
                self.assertIsNone(runner.CRASH_OUTPUT_RE.search(text))

    def test_real_crash_markers_match(self) -> None:
        crash_lines = [
            "[  FAILED  ] Suite.Test",
            "ERROR: AddressSanitizer: heap-buffer-overflow on address 0x123",
            "ERROR: libFuzzer: deadly signal",
            "SUMMARY: AddressSanitizer: heap-use-after-free",
            "SUMMARY: UndefinedBehaviorSanitizer: signed-integer-overflow",
            "FuzzTest found a bug in Suite.Test",
            "=== Found a bug ===",
            "FATAL: invariant violated",
            "FATAL ERROR: unhandled abort",
            "Check failed: x > 0",
            "Segmentation fault (core dumped)",
        ]
        for text in crash_lines:
            with self.subTest(text=text):
                self.assertIsNotNone(runner.CRASH_OUTPUT_RE.search(text))


class ShadowOracleHelpersTest(unittest.TestCase):
    def test_date_seed_matches_cpp_splitmix64_salts(self) -> None:
        # Cross-checked against actual C++ FuzzCampaignEnv output from 2027-01-01.
        self.assertEqual(
            runner._resolve_date_base_seed_for_suite(20270101, "RegistryCommandFuzzer"),
            "0xe8f3d4b5bb44b10e",
        )
        self.assertEqual(
            runner._resolve_date_base_seed_for_suite(20270101, "DataObjectMethodTable"),
            "0xc5478fb977b18b2a",
        )
        self.assertEqual(
            runner._resolve_date_base_seed_for_suite(20270101, "TransformFuzzCoverage"),
            "0x1a07db64db86ab35",
        )

    def test_catch2_wrapped_dedup_key_and_4dp_swarm_precision(self) -> None:
        sample = """\
[WT_FUZZ] suite=RegistryCommandFuzzer seeds=100 steps=64 base_seed=0x0000000000000001 (1) swarm_fraction=0.3333 threads=4 max_failures=10
  === Unique Failure 1/1 (hits=3) ===
  DedupKey: BuildTensorDesign | metamorphic | Invariant | TensorDesign Law M<N>
  violation at row=<N> when perturbing <N> non-ancestor element(s) in root
  container EntityId{<N>}
  Failing seed=12345 step=71
"""
        details, repro = runner._parse_shadow_oracle_output(
            sample, "my-clang-fuzz", "ShadowOracle - Test"
        )
        self.assertEqual(
            details["unique_failures"][0]["dedup_key"],
            "BuildTensorDesign | metamorphic | Invariant | TensorDesign Law M<N> "
            "violation at row=<N> when perturbing <N> non-ancestor element(s) in root "
            "container EntityId{<N>}",
        )
        self.assertIsNotNone(repro)
        assert repro is not None
        self.assertIn("WT_FUZZ_SWARM_FRACTION=0.3333", repro)

    def test_merge_asan_options_preserves_defaults_and_applies_overrides(self) -> None:
        merged = runner._merge_asan_options(
            runner.DEFAULT_FUZZTEST_ASAN_OPTIONS,
            "symbolize=1:hard_rss_limit_mb=8192",
            "malloc_context_size=1",
        )
        kv = dict(item.split("=", 1) for item in merged.split(":"))
        self.assertEqual(kv["allow_user_poisoning"], "0")
        self.assertEqual(kv["detect_leaks"], "0")
        self.assertEqual(kv["protect_shadow_gap"], "0")
        self.assertEqual(kv["symbolize"], "1")
        self.assertEqual(kv["hard_rss_limit_mb"], "8192")
        self.assertEqual(kv["malloc_context_size"], "1")

    def test_shadow_oracle_stage_handles_timeout_and_resolves_date_once(self) -> None:
        seen_base_seeds: list[str] = []

        def fake_run(cmd, *, cwd, env, stdout, stderr, encoding, errors, timeout, check):
            seen_base_seeds.append(env.get("WT_FUZZ_BASE_SEED", ""))
            if len(seen_base_seeds) == 1:
                raise subprocess.TimeoutExpired(cmd=cmd, timeout=timeout, output="partial log")
            return subprocess.CompletedProcess(cmd, 0, stdout="100% tests passed\n")

        with mock.patch.object(runner.subprocess, "run", side_effect=fake_run):
            results = runner.run_shadow_oracle_stage(
                ctest_bin="ctest",
                preset="my-clang-fuzz",
                seeds=10,
                steps=10,
                base_seed="date",
                swarm_fraction=0.7,
                threads=2,
                max_failures=1,
                fail_fast=False,
                shadow_timeout_sec=12,
            )

        self.assertEqual(len(results), len(runner.SHADOW_ORACLE_SUITES))
        self.assertFalse(results[0].ok)
        self.assertEqual(results[0].returncode, 124)
        self.assertEqual(results[0].details.get("timeout_sec"), 12)
        self.assertTrue(all(s.startswith("0x") for s in seen_base_seeds))
        self.assertEqual(len(set(seen_base_seeds)), len(runner.SHADOW_ORACLE_SUITES))


class FuzzTestRunnerGuardsTest(unittest.TestCase):
    def _make_dummy_script(self, directory: pathlib.Path, name: str, body: str) -> pathlib.Path:
        path = directory / name
        path.write_text(f"#!/usr/bin/env python3\n{body}\n", encoding="utf-8")
        path.chmod(0o755)
        return path

    def test_discover_fuzztest_binaries_uses_shlex_split(self) -> None:
        ctest_out = """\
1: Test command: "/tmp/path with spaces/fuzz_demo" "--flag=1"
1: Working Directory: /tmp/path with spaces
1: Environment variables:
1:  FOO=bar
  Test  #1: fuzz_demo_all
"""
        proc = subprocess.CompletedProcess(["ctest"], 0, stdout=ctest_out)
        with mock.patch.object(runner.subprocess, "run", return_value=proc):
            specs = runner.discover_fuzztest_binaries("ctest", "p", pathlib.Path("/tmp"))
        self.assertEqual(len(specs), 1)
        self.assertEqual(specs[0].executable, pathlib.Path("/tmp/path with spaces/fuzz_demo"))
        self.assertEqual(specs[0].extra_env, {"FOO": "bar"})

    def test_replay_only_is_strictly_readonly_and_supports_suite_test_filter(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = pathlib.Path(tmp)
            corpus_dir = tmp_path / "corpus"
            cov = corpus_dir / "fuzz_fake" / "Suite.TargetA" / "coverage"
            cov.mkdir(parents=True)
            seed_file = cov / "seed0"
            seed_file.write_bytes(b"abc" * 1024)

            exe = self._make_dummy_script(
                tmp_path,
                "fuzz_fake",
                """\
import sys
if "--list_fuzz_tests" in sys.argv:
    print("[*] Fuzz test: Suite.TargetA")
    print("[*] Fuzz test: Suite.TargetB")
    sys.exit(0)
print("[.] Replaying seed0")
print("[  PASSED  ] 1 test.")
""",
            )
            spec = runner.FuzzBinarySpec(
                ctest_name="fuzz_fake_all",
                binary_name="fuzz_fake",
                executable=exe,
                working_dir=tmp_path,
                extra_env={},
            )

            with (
                mock.patch.object(runner, "discover_fuzztest_binaries", return_value=[spec]),
                mock.patch.object(runner, "run_corpus_minimization_pass") as mock_min,
                mock.patch.object(runner, "prune_coverage_corpus") as mock_prune,
            ):
                results, prune_info, meta, min_summary = runner.run_fuzztest_stage(
                    ctest_bin="ctest",
                    preset="p",
                    build_dir=tmp_path,
                    fuzz_for_sec=0,
                    corpus_dir=corpus_dir,
                    jobs=2,
                    name_filter="Suite.TargetA",
                    fail_fast=False,
                    max_corpus_mb=1,
                    plateau=runner.PlateauStopConfig(enabled=False),
                    maintenance=runner.CorpusMaintenanceConfig(
                        replay_only=True,
                        minimize_corpus=False,
                        minimize_threshold_files=1,
                    ),
                )

            self.assertEqual(len(results), 1)
            self.assertTrue(results[0].ok)
            self.assertIn("--gtest_filter=Suite.TargetA", results[0].command)
            mock_min.assert_not_called()
            mock_prune.assert_not_called()
            self.assertIsNone(prune_info)
            self.assertIsNone(min_summary)
            self.assertTrue(seed_file.is_file())
            self.assertEqual(meta["replay_binaries_run"], 1)

    def test_smoke_mode_and_no_plateau_do_not_create_orphaned_dirs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = pathlib.Path(tmp)
            env_log = tmp_path / "env_dump.txt"
            exe = self._make_dummy_script(
                tmp_path,
                "fuzz_smoke",
                f"""\
import os, sys
with open({str(env_log)!r}, "w", encoding="utf-8") as f:
    f.write(os.environ.get("FUZZTEST_TESTSUITE_OUT_DIR", "<UNSET>"))
print("[  PASSED  ] 1 test.")
""",
            )
            spec = runner.FuzzBinarySpec(
                ctest_name="fuzz_smoke_all",
                binary_name="fuzz_smoke",
                executable=exe,
                working_dir=tmp_path,
                extra_env={},
            )

            # 1. Smoke mode (effective_cap == 0): corpus_dir is not even created
            smoke_corpus = tmp_path / "smoke_corpus"
            res_smoke = runner._run_one_fuzztest_item(
                runner.FuzzWorkItem(spec=spec, fuzz_test_name=None),
                fuzz_for_sec=0,
                corpus_dir=smoke_corpus,
                plateau=runner.PlateauStopConfig(enabled=False),
                stage_deadline=None,
            )
            self.assertTrue(res_smoke.ok)
            self.assertFalse(smoke_corpus.exists())
            self.assertEqual(env_log.read_text(encoding="utf-8"), "<UNSET>")

            # 2. --no-plateau-stop (effective_cap > 0, fuzz_test_name=None):
            #    no orphaned <corpus>/<binary>/coverage dir and no FUZZTEST_TESTSUITE_OUT_DIR
            np_corpus = tmp_path / "np_corpus"
            res_np = runner._run_one_fuzztest_item(
                runner.FuzzWorkItem(spec=spec, fuzz_test_name=None),
                fuzz_for_sec=10,
                corpus_dir=np_corpus,
                plateau=runner.PlateauStopConfig(enabled=False),
                stage_deadline=None,
            )
            self.assertTrue(res_np.ok)
            self.assertFalse((np_corpus / "fuzz_smoke" / "coverage").exists())
            self.assertEqual(env_log.read_text(encoding="utf-8"), "<UNSET>")

    def test_fuzz_for_sec_with_zero_max_target_sec_and_no_broken_fuzz_flag(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = pathlib.Path(tmp)
            exe = self._make_dummy_script(
                tmp_path,
                "fuzz_fail",
                """\
import sys
print("args=" + " ".join(sys.argv[1:]))
sys.exit(2)
""",
            )
            spec = runner.FuzzBinarySpec(
                ctest_name="fuzz_fail_all",
                binary_name="fuzz_fail",
                executable=exe,
                working_dir=tmp_path,
                extra_env={},
            )

            # plateau.enabled=True with max_target_sec=0 falls back to fuzz_for_sec=25
            res_per = runner._run_one_fuzztest_item(
                runner.FuzzWorkItem(spec=spec, fuzz_test_name="Suite.T"),
                fuzz_for_sec=25,
                corpus_dir=tmp_path / "c1",
                plateau=runner.PlateauStopConfig(enabled=True, max_target_sec=0),
                stage_deadline=None,
            )
            self.assertFalse(res_per.ok)
            self.assertEqual(res_per.details["effective_cap_sec"], 25)
            self.assertIn("--fuzz_for=25s", res_per.command)

            # Binary-level failure with no failed_tests must NOT emit broken "--fuzz="
            res_bin = runner._run_one_fuzztest_item(
                runner.FuzzWorkItem(spec=spec, fuzz_test_name=None),
                fuzz_for_sec=0,
                corpus_dir=tmp_path / "c2",
                plateau=runner.PlateauStopConfig(enabled=False),
                stage_deadline=None,
            )
            self.assertFalse(res_bin.ok)
            self.assertIsNotNone(res_bin.reproducer)
            assert res_bin.reproducer is not None
            self.assertNotIn("--fuzz=", res_bin.reproducer)

    def test_discover_fuzz_tests_cache_avoids_duplicate_launches(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = pathlib.Path(tmp)
            counter_file = tmp_path / "count.txt"
            exe = self._make_dummy_script(
                tmp_path,
                "fuzz_cached",
                f"""\
import pathlib, sys
p = pathlib.Path({str(counter_file)!r})
n = int(p.read_text()) if p.exists() else 0
p.write_text(str(n + 1))
print("[*] Fuzz test: Suite.A")
print("[*] Fuzz test: Suite.B")
""",
            )
            spec = runner.FuzzBinarySpec(
                ctest_name="fuzz_cached_all",
                binary_name="fuzz_cached",
                executable=exe,
                working_dir=tmp_path,
                extra_env={},
            )
            cache: dict[pathlib.Path, list[str]] = {}
            first = runner.discover_fuzz_tests_in_binary(spec, cache=cache)
            second = runner.discover_fuzz_tests_in_binary(spec, cache=cache)
            self.assertEqual(first, ["Suite.A", "Suite.B"])
            self.assertEqual(second, ["Suite.A", "Suite.B"])
            self.assertEqual(int(counter_file.read_text(encoding="utf-8")), 1)

    def test_post_exit_pipe_drain_deadline_does_not_hang(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = pathlib.Path(tmp)
            # Child prints PASSED, spawns a grandchild keeping stdout open for 15s, and exits immediately.
            exe = self._make_dummy_script(
                tmp_path,
                "fuzz_lingering_grandchild",
                """\
import subprocess, sys
subprocess.Popen([sys.executable, "-c", "import time; time.sleep(15)"], close_fds=False)
print("[  PASSED  ] 1 test.", flush=True)
sys.exit(0)
""",
            )
            spec = runner.FuzzBinarySpec(
                ctest_name="fuzz_lingering_grandchild_all",
                binary_name="fuzz_lingering_grandchild",
                executable=exe,
                working_dir=tmp_path,
                extra_env={},
            )
            res = runner._run_one_fuzztest_item(
                runner.FuzzWorkItem(spec=spec, fuzz_test_name=None),
                fuzz_for_sec=0,
                corpus_dir=tmp_path / "c",
                plateau=runner.PlateauStopConfig(enabled=False),
                stage_deadline=None,
            )
            self.assertTrue(res.ok)
            self.assertLess(res.elapsed_sec, 9.0)


if __name__ == "__main__":
    unittest.main()
