#!/usr/bin/env python3
"""Build and run the structural resolver regression test on captured images.

Every resolver result is printed by resolver_image_regression_test as stable
key=value lines. This runner:
  * builds the test for the host (using tests/host/elf.h where <elf.h> is absent),
  * cross-checks the Dart results against the offline Python mirror, and
  * records or compares a baseline so scan-strategy refactors must reproduce
    every published offset and copied byte range exactly.

Launcher images are local research inputs. Keep baselines outside Git
(for example under reports/).

  run_resolver_image_regression.py --image NAME DART_SO LAUNCHER_SO [...]
      [--record BASELINE.json | --baseline BASELINE.json]
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
NATIVE = HERE.parent

# C++ output key -> offline mirror key.
MIRROR_KEYS = {
    "dart.drawer_progress_end": "progress_end_offset",
    "dart.drawer_transition_complete": "transition_complete_offset",
    "dart.drawer_transition_epilogue": "drawer_transition_epilogue_offset",
    "dart.all_apps_state_slot": "all_apps_state_slot_offset",
    "dart.home_state_slot": "home_state_slot_offset",
    "dart.overview_enter": "overview_enter_offset",
    "dart.overview_enter_epilogue": "overview_enter_epilogue_offset",
    "dart.overview_exit": "overview_exit_offset",
    "dart.overview_exit_epilogue": "overview_exit_epilogue_offset",
    "dart.editing_query": "editing_query_offset",
    "dart.editing_query_return_a": "editing_query_return_offset_a",
    "dart.editing_query_return_b": "editing_query_return_offset_b",
    "dart.home_surface_notify": "home_surface_notify_offset",
    "dart.home_surface_inactive_epilogue": "home_surface_inactive_epilogue_offset",
    "dart.home_surface_published_epilogue": "home_surface_published_epilogue_offset",
}


def build(output: Path) -> None:
    compiler = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
    if compiler is None:
        raise SystemExit("no host C++ compiler found")
    command = [compiler, "-std=c++17", "-O2", "-Wall", "-Wno-unused-function",
               f"-I{NATIVE}"]
    if sys.platform == "darwin":
        command.append(f"-I{HERE / 'host'}")
    command += [str(HERE / "resolver_image_regression_test.cpp"),
                str(NATIVE / "dart_runtime_resolver.cpp"),
                str(NATIVE / "runtime_profile_resolver.cpp"),
                "-o", str(output)]
    subprocess.run(command, check=True)


def run(binary: Path, dart: str, launcher: str) -> tuple[dict[str, str], str]:
    arguments = [str(binary)]
    if dart != "-":
        arguments += ["--dart", dart]
    if launcher != "-":
        arguments += ["--launcher", launcher]
    result = subprocess.run(arguments, check=True, capture_output=True, text=True)
    values: dict[str, str] = {}
    for line in result.stdout.splitlines():
        key, _, value = line.partition("=")
        values[key] = value
    return values, result.stderr


def mirror(dart: str) -> dict[str, int]:
    spec = importlib.util.spec_from_file_location(
        "verify_dart_runtime_profile", NATIVE / "verify-dart-runtime-profile.py")
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    image = Path(dart).read_bytes()
    return module.resolve_dart_runtime_profile(image, module.load_segments(image))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--image", nargs=3, action="append", required=True,
                        metavar=("NAME", "DART_SO", "LAUNCHER_SO"),
                        help="use '-' to skip one library")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--record", type=Path)
    group.add_argument("--baseline", type=Path)
    args = parser.parse_args()

    failures = 0
    results: dict[str, dict[str, str]] = {}
    with tempfile.TemporaryDirectory() as directory:
        binary = Path(directory) / "resolver_image_regression_test"
        build(binary)
        for name, dart, launcher in args.image:
            values, timing = run(binary, dart, launcher)
            results[name] = values
            print(f"[{name}] " + "; ".join(timing.strip().splitlines()))
            if dart != "-" and values.get("dart.ok") == "1":
                expected = mirror(dart)
                for key, mirror_key in MIRROR_KEYS.items():
                    if int(values[key], 16) != expected[mirror_key]:
                        failures += 1
                        print(f"  mirror mismatch {key}: C++={values[key]} "
                              f"python=0x{expected[mirror_key]:x}")

    if args.record:
        args.record.write_text(json.dumps(results, indent=1, sort_keys=True) + "\n")
        print(f"recorded {args.record}")
    elif args.baseline:
        baseline = json.loads(args.baseline.read_text())
        for name, values in results.items():
            if name not in baseline:
                failures += 1
                print(f"  {name}: missing from baseline")
                continue
            for key in sorted(set(values) | set(baseline[name])):
                if values.get(key) != baseline[name].get(key):
                    failures += 1
                    print(f"  {name} {key}: baseline={baseline[name].get(key)} "
                          f"current={values.get(key)}")
    print("PASS" if failures == 0 else f"FAIL ({failures})")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
