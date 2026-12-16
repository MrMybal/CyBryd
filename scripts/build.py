#!/usr/bin/env python3
"""Portable build helper for CyBryd (configure + build + test, optional install).

Examples:
    python scripts/build.py                                  # Release, tests on, run ctest
    python scripts/build.py --config RelWithDebInfo --compiler clang-cl --asan
    python scripts/build.py --install-prefix build/install   # install the CyBryd package
    python scripts/build.py --prefix C:/deps/install         # dependencies from one prefix

Dependencies (CySokl, CySigyr; CySkalyr and CyKive when present) come from, in this order:
  1. --prefix / CYBRYD_DEPS_PREFIX: one prefix holding them, used as is;
  2. otherwise the official prefixes of the sibling checkouts (../CySokl, ../CySigyr, ../CySkalyr, ../CyKive):
     build/install[-shared] on Windows, build/install-linux[-shared] on Linux, matching --shared.
No network access.
"""

from __future__ import annotations

import argparse
import os
import platform
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REQUIRED = {"CySokl": "0.4.0", "CySigyr": "0.2.2"}
OPTIONAL = ["CySkalyr", "CyKive"]  # needed when the CySigyr package was built with them


def log(message: str) -> None:
    print(f"[cybryd] {message}", flush=True)


def visual_studio_root() -> Path | None:
    vswhere = (
        Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
        / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    )
    if not vswhere.exists():
        return None
    out = subprocess.run(
        [str(vswhere), "-latest", "-products", "*", "-requires",
         "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
        capture_output=True, text=True, check=False,
    )
    lines = out.stdout.strip().splitlines()
    return Path(lines[0]) if lines else None


def build_environment() -> dict[str, str]:
    env = dict(os.environ)
    if os.name != "nt" or shutil.which("cl", path=env.get("PATH")):
        return env
    vs = visual_studio_root()
    if vs is None:
        log("warning: Visual Studio not found; relying on current PATH")
        return env
    vcvars = vs / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
    out = subprocess.run(f'cmd /s /c ""{vcvars}" >nul && set"', capture_output=True, text=True,
                         shell=True, check=True)
    for line in out.stdout.splitlines():
        key, sep, value = line.partition("=")
        if sep:
            env[key] = value
    extra = [
        vs / "Common7" / "IDE" / "CommonExtensions" / "Microsoft" / "CMake" / "CMake" / "bin",
        vs / "Common7" / "IDE" / "CommonExtensions" / "Microsoft" / "CMake" / "Ninja",
        vs / "VC" / "Tools" / "Llvm" / "x64" / "bin",
    ]
    path_key = next((k for k in env if k.upper() == "PATH"), "PATH")
    env[path_key] = os.pathsep.join([str(p) for p in extra if p.exists()] + [env.get(path_key, "")])
    return env


def path_key(env: dict[str, str]) -> str:
    return next((k for k in env if k.upper() == "PATH"), "PATH")


def tool(name: str, env: dict[str, str]) -> str:
    found = shutil.which(name, path=env.get(path_key(env)))
    if not found:
        raise SystemExit(f"error: '{name}' not found")
    return found


def run(cmd: list[str], env: dict[str, str]) -> None:
    log("$ " + " ".join(cmd))
    subprocess.run(cmd, cwd=str(ROOT), env=env, check=True)


def package_version(prefix: Path, lib: str) -> str | None:
    config = prefix / "lib" / "cmake" / lib / f"{lib}ConfigVersion.cmake"
    if not config.exists():
        return None
    found = re.search(r'set\(PACKAGE_VERSION "([^"]+)"\)', config.read_text(encoding="utf-8", errors="replace"))
    return found.group(1) if found else None


def version_tuple(text: str) -> tuple[int, ...]:
    return tuple(int(part) for part in text.split("."))


def dependency_prefixes(shared: bool, override: str | None) -> list[Path]:
    override = override or os.environ.get("CYBRYD_DEPS_PREFIX")
    if override:
        return [Path(override).expanduser().resolve()]
    base = "install" if platform.system() == "Windows" else "install-linux"
    variant = f"{base}-shared" if shared else base
    prefixes: list[Path] = []
    for lib in [*REQUIRED, *OPTIONAL]:
        prefix = ROOT.parent / lib / "build" / variant
        version = package_version(prefix, lib)
        if version is None:
            if lib in REQUIRED:
                raise SystemExit(f"error: {lib} package not found in {prefix} (build and install {lib} first)")
            continue
        if lib in REQUIRED and version_tuple(version) < version_tuple(REQUIRED[lib]):
            raise SystemExit(f"error: {lib} {version} in {prefix}, CyBryd needs {REQUIRED[lib]} or later")
        log(f"{lib} {version}: {prefix}")
        prefixes.append(prefix)
    return prefixes


def main() -> int:
    parser = argparse.ArgumentParser(description="Build CyBryd")
    parser.add_argument("--build-dir", default=None)
    parser.add_argument("--config", default="Release", choices=["Debug", "Release", "RelWithDebInfo", "MinSizeRel"])
    parser.add_argument("--compiler", default=None, help="cl, clang-cl, clang++, g++ ...")
    parser.add_argument("--shared", action="store_true")
    parser.add_argument("--asan", action="store_true")
    parser.add_argument("--no-tests", action="store_true")
    parser.add_argument("--no-build", action="store_true", help="configure only")
    parser.add_argument("--no-werror", action="store_true")
    parser.add_argument("--prefix", default=None, help="one prefix holding every dependency")
    parser.add_argument("--install-prefix", default=None)
    parser.add_argument("-D", dest="defines", action="append", default=[], metavar="VAR=VALUE",
                        help="extra CMake cache definition (repeatable)")
    args = parser.parse_args()

    if args.asan and not args.compiler and platform.system() == "Windows":
        args.compiler = "clang-cl"  # the MSVC-ABI ASan runtime CySokl/CySigyr are validated with
    env = build_environment()
    prefixes = dependency_prefixes(args.shared, args.prefix)
    name = f"{'asan' if args.asan else 'dev'}{'-shared' if args.shared else ''}"
    if args.compiler:
        name += f"-{args.compiler}"
    build_dir = Path(args.build_dir) if args.build_dir else ROOT / "build" / name

    cmake = tool("cmake", env)
    cmd = [
        cmake, "-S", str(ROOT), "-B", str(build_dir),
        f"-DCMAKE_BUILD_TYPE={args.config}",
        f"-DCYBRYD_BUILD_TESTS={'OFF' if args.no_tests else 'ON'}",
        f"-DCYBRYD_SANITIZE_ADDRESS={'ON' if args.asan else 'OFF'}",
        f"-DCYBRYD_WARNINGS_AS_ERRORS={'OFF' if args.no_werror else 'ON'}",
        f"-DCYBRYD_BUILD_SHARED={'ON' if args.shared else 'OFF'}",
        f"-DCMAKE_PREFIX_PATH={';'.join(p.as_posix() for p in prefixes)}",
    ]
    cmd += [f"-D{d}" for d in args.defines]
    if shutil.which("ninja", path=env.get(path_key(env))):
        cmd += ["-G", "Ninja"]
    if args.compiler:
        c_comp = {"g++": "gcc", "clang++": "clang"}.get(args.compiler, args.compiler)
        cmd += [f"-DCMAKE_CXX_COMPILER={args.compiler}", f"-DCMAKE_C_COMPILER={c_comp}"]
    run(cmd, env)
    if args.no_build:
        return 0
    run([cmake, "--build", str(build_dir), "--config", args.config, "--parallel"], env)

    if not args.no_tests:
        test_env = dict(env)
        bins = [str(p / "bin") for p in prefixes if (p / "bin").is_dir()]
        test_env[path_key(test_env)] = os.pathsep.join([*bins, test_env.get(path_key(test_env), "")])
        run([tool("ctest", env), "--test-dir", str(build_dir), "-C", args.config, "--output-on-failure"], test_env)
    if args.install_prefix:
        run([cmake, "--install", str(build_dir), "--config", args.config, "--prefix", args.install_prefix], env)
    return 0


if __name__ == "__main__":
    sys.exit(main())
