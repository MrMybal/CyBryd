#!/usr/bin/env python3
"""Android arm64-v8a cross-compilation of CyBryd with the Android NDK, and its tests on a device through adb.

    python scripts/build_android.py                    # host generators, then the Android build with its tests
    python scripts/build_android.py --run-tests        # ... and runs them on the connected device
    python scripts/build_android.py -DCYBRYD_WITH_WASM=ON -DCYBRYD_WITH_GRAPH=ON --run-tests
    python scripts/build_android.py -DCYBRYD_WITH_CSHARP=ON --run-tests   (Mono: `dotnet workload install android`)

Dependencies come from the official Android prefixes of the sibling checkouts
(<CySokl|CySigyr|CySkalyr|CyKive>/build/install-android-arm64-v8a) unless --prefix names one prefix holding them.
The NDK is --ndk, ANDROID_NDK_HOME / ANDROID_NDK_ROOT / ANDROID_NDK, or the newest NDK of the Android SDK
(ANDROID_HOME, ANDROID_SDK_ROOT, or the default SDK location).

The tests generate code at build time (static bindings, Wasm guest bindings): those generators are built first for
this machine, in --host-build (a native build tree, only the two generators are built), and passed to the Android
build as CYBRYD_HOST_TOOLS_DIR. The Android tests read their data from REMOTE_DIR (CYBRYD_TEST_DATA_ROOT): --run-tests
copies the test executables, the shared libraries, the plugins, the Wasm modules and tests/ there, runs every test,
then removes the directory (unless --keep).
"""

from __future__ import annotations

import argparse
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

from build import REQUIRED, OPTIONAL, ROOT, build_environment, log, package_version, path_key, run, tool, \
    version_tuple

ANDROID_VARIANT = "install-android-arm64-v8a"
REMOTE_DIR = "/data/local/tmp/cybryd"
HOST_GENERATORS = ["cybrydc_conformance", "cybrydc_wasm"]
TEST_DATA = ["tests/conformance", "tests/graphs", "tests/mods", "LICENSE"]


def find_ndk() -> Path | None:
    for var in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT", "ANDROID_NDK"):
        if os.environ.get(var):
            return Path(os.environ[var])
    sdk = android_sdk()
    toolchains = sorted((sdk / "ndk").glob("*/build/cmake/android.toolchain.cmake"),
                        key=lambda p: [int(x) for x in p.parent.parent.parent.name.split(".") if x.isdigit()])
    return toolchains[-1].parent.parent.parent if toolchains else None


def android_sdk() -> Path:
    default = (Path(os.environ.get("LOCALAPPDATA", "")) / "Android" / "Sdk" if platform.system() == "Windows"
               else Path.home() / "Android" / "Sdk")
    return Path(os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT") or default)


def find_adb(env: dict[str, str]) -> str | None:
    adb = shutil.which("adb", path=env.get(path_key(env)))
    if adb is None:
        candidate = android_sdk() / "platform-tools" / ("adb.exe" if os.name == "nt" else "adb")
        adb = str(candidate) if candidate.exists() else None
    return adb


def android_prefixes(override: str | None) -> list[Path]:
    if override:
        return [Path(override).expanduser().resolve()]
    prefixes: list[Path] = []
    for lib in [*REQUIRED, *OPTIONAL]:
        prefix = ROOT.parent / lib / "build" / ANDROID_VARIANT
        version = package_version(prefix, lib)
        if version is None:
            if lib in REQUIRED:
                raise SystemExit(f"error: {lib} Android package not found in {prefix}")
            continue
        if lib in REQUIRED and version_tuple(version) < version_tuple(REQUIRED[lib]):
            raise SystemExit(f"error: {lib} {version} in {prefix}, CyBryd needs {REQUIRED[lib]} or later")
        log(f"{lib} {version}: {prefix}")
        prefixes.append(prefix)
    return prefixes


def package_dirs(prefixes: list[Path]) -> list[str]:
    """Every package by its <Package>_DIR: the NDK toolchain restricts package searches to its sysroot."""
    args = []
    for prefix in prefixes:
        for lib in [*REQUIRED, *OPTIONAL]:
            config_dir = prefix / "lib" / "cmake" / lib
            if (config_dir / f"{lib}Config.cmake").exists():
                args.append(f"-D{lib}_DIR={config_dir.as_posix()}")
    return args


def build_host_generators(host_dir: Path, defines: list[str], env: dict[str, str]) -> None:
    """The native generators (static bindings, Wasm guest bindings) the Android build runs."""
    cmd = [sys.executable, str(ROOT / "scripts" / "build.py"), "--build-dir", str(host_dir), "--no-build"]
    # Same modules as the Android build (the generators register what the tests bind), no Wasmtime (no DLL to find).
    cmd += [f"-D{d}" for d in defines] + ["-DCYBRYD_WASM_WASMTIME=OFF"]
    if platform.system() == "Windows":
        cmd += ["--compiler", "clang++"]
    run(cmd, env)
    cmake = tool("cmake", env)
    wasm = any(d.replace(" ", "").upper() in ("CYBRYD_WITH_WASM=ON", "CYBRYD_WITH_WASM=1") for d in defines)
    targets = HOST_GENERATORS if wasm else HOST_GENERATORS[:1]
    run([cmake, "--build", str(host_dir), "--config", "Release", "--target", *targets], env)


def is_elf(path: Path) -> bool:
    try:
        with path.open("rb") as f:
            return f.read(4) == b"\x7fELF"
    except OSError:
        return False


def run_on_device(build_dir: Path, prefixes: list[Path], env: dict[str, str], serial: str | None, keep: bool,
                  only: list[str]) -> int:
    adb = find_adb(env)
    if adb is None:
        log("adb not found: on-device tests NOT run")
        return 1
    base = [adb] + (["-s", serial] if serial else [])
    devices = subprocess.run([adb, "devices"], capture_output=True, text=True, check=False).stdout
    connected = [line.split("\t")[0] for line in devices.splitlines() if line.endswith("\tdevice")]
    if not connected:
        log("no Android device connected: on-device tests NOT run")
        return 1
    if serial is None and len(connected) > 1:
        log(f"several devices connected ({', '.join(connected)}): pass --serial")
        return 2
    info = subprocess.run(base + ["shell", "getprop ro.product.model; getprop ro.product.cpu.abi; "
                                           "getprop ro.build.version.release"],
                          capture_output=True, text=True, check=False).stdout.split()
    log("device: " + " / ".join(info))

    tests = sorted(p for p in build_dir.iterdir()
                   if p.is_file() and p.name.startswith("cybryd") and p.suffix == "" and is_elf(p)
                   and p.name not in HOST_GENERATORS)
    if only:
        tests = [t for t in tests if t.name in only]
    libraries = sorted({p.name: p for p in [*build_dir.glob("*.so"), *(q for pre in prefixes for q in
                                                                       pre.rglob("lib*.so"))] if p.is_file()}.values())
    plugins = sorted(p for p in build_dir.glob("cybryd_*plugin*.so"))
    modules = sorted((build_dir / "wasm_guest").glob("*.wasm"))

    def push(local: Path, remote: str) -> None:
        subprocess.run(base + ["push", str(local), remote], check=True, capture_output=True)

    subprocess.run(base + ["shell", f"rm -rf {REMOTE_DIR} && mkdir -p {REMOTE_DIR}/plugins {REMOTE_DIR}/wasm "
                                    f"{REMOTE_DIR}/tests {REMOTE_DIR}/tmp"], check=True)
    failures = 0
    try:
        for item in [*tests, *libraries]:
            push(item, f"{REMOTE_DIR}/{item.name}")
        for item in plugins:
            push(item, f"{REMOTE_DIR}/plugins/{item.name}")
        for item in modules:
            push(item, f"{REMOTE_DIR}/wasm/{item.name}")
        for data in TEST_DATA:
            local = ROOT / data
            push(local, f"{REMOTE_DIR}/{data}" if local.is_file() else f"{REMOTE_DIR}/{Path(data).parent.as_posix()}")
        # C#: the managed bridge and the Mono runtime pack (<executable dir>/csharp, csharp/runtime), and the scripts
        # compiled on this machine.
        managed = [d for d in (build_dir / "csharp", build_dir / "csharp_scripts") if d.is_dir()]
        for item in managed:
            push(item, REMOTE_DIR)
        log(f"pushed {len(tests)} executables, {len(libraries)} libraries, {len(plugins)} plugins, "
            f"{len(modules)} Wasm modules{', the C# assemblies' if managed else ''} and the test data to {REMOTE_DIR}")
        for test in tests:
            args = " info" if test.name == "cybrydc" else ""
            log(f"--- {test.name}{args}")
            command = (f"cd {REMOTE_DIR} && chmod 755 ./{test.name} && TMPDIR={REMOTE_DIR}/tmp "
                       f"LD_LIBRARY_PATH={REMOTE_DIR} ./{test.name}{args}")
            result = subprocess.run(base + ["shell", command], check=False)
            ok = result.returncode == 0
            log(f"{test.name}: {'ok' if ok else f'FAILED (exit {result.returncode})'}")
            failures += 0 if ok else 1
    finally:
        if not keep:
            subprocess.run(base + ["shell", f"rm -rf {REMOTE_DIR}"], check=False)
            log(f"removed {REMOTE_DIR} from the device")
    log(f"on-device result: {len(tests) - failures}/{len(tests)} passed")
    return 1 if failures else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Cross-compile CyBryd for Android arm64-v8a and run its tests")
    parser.add_argument("--ndk", default=None, help="Android NDK (default: found automatically)")
    parser.add_argument("--prefix", default=None, help="one Android prefix holding every dependency")
    parser.add_argument("--build-dir", default="build/android-arm64")
    parser.add_argument("--host-build", default="build/android-host", help="native tree of the test generators")
    parser.add_argument("--api", default="android-28")
    parser.add_argument("--config", default="Release", choices=["Debug", "Release", "RelWithDebInfo"])
    parser.add_argument("--no-tests", action="store_true", help="build without the tests")
    parser.add_argument("--run-tests", action="store_true", help="push and run the tests through adb")
    parser.add_argument("--only", action="append", default=[], help="run only this test (repeatable)")
    parser.add_argument("--serial", default=None, help="adb device serial (when several are connected)")
    parser.add_argument("--keep", action="store_true", help="leave the test directory on the device")
    parser.add_argument("-D", dest="defines", action="append", default=[], metavar="VAR=VALUE",
                        help="extra CMake cache definition (repeatable, also given to the host generators)")
    args = parser.parse_args()

    ndk = Path(args.ndk) if args.ndk else find_ndk()
    if ndk is None:
        raise SystemExit("error: Android NDK not found: pass --ndk or set ANDROID_NDK_HOME")
    toolchain = ndk / "build" / "cmake" / "android.toolchain.cmake"
    if not toolchain.exists():
        raise SystemExit(f"error: Android toolchain file not found at {toolchain}")
    prefixes = android_prefixes(args.prefix)
    env = build_environment()
    cmake = tool("cmake", env)
    build_dir = (ROOT / args.build_dir).resolve()
    host_dir = (ROOT / args.host_build).resolve()

    cmd = [cmake, "-S", str(ROOT), "-B", str(build_dir), "-G", "Ninja",
           f"-DCMAKE_TOOLCHAIN_FILE={toolchain.as_posix()}", "-DANDROID_ABI=arm64-v8a",
           f"-DANDROID_PLATFORM={args.api}", f"-DCMAKE_BUILD_TYPE={args.config}",
           f"-DCMAKE_PREFIX_PATH={';'.join(p.as_posix() for p in prefixes)}", *package_dirs(prefixes),
           f"-DCYBRYD_BUILD_TESTS={'OFF' if args.no_tests else 'ON'}", "-DCYBRYD_WARNINGS_AS_ERRORS=ON"]
    if not args.no_tests:
        build_host_generators(host_dir, args.defines, env)
        cmd += [f"-DCYBRYD_HOST_TOOLS_DIR={host_dir.as_posix()}", f"-DCYBRYD_TEST_DATA_ROOT={REMOTE_DIR}"]
    cmd += [f"-D{d}" for d in args.defines]
    run(cmd, env)
    run([cmake, "--build", str(build_dir), "--parallel"], env)
    log(f"Android arm64-v8a build done (NDK {ndk.name})")
    if args.run_tests and not args.no_tests:
        return run_on_device(build_dir, prefixes, env, args.serial, args.keep, args.only)
    return 0


if __name__ == "__main__":
    sys.exit(main())
