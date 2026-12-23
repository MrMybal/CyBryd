---
id: getting-started
title: Build and integrate
description: Install dependencies and link your C++ application.
section: Manual
parent: overview
order: 1
revision: 2
---

## Requirements {#requirements}

Use a C++20 compiler, CMake 3.24+ and Python 3 for the build helper. Install CySokl 0.4.0 and CySigyr 0.2.2 CMake packages, with script bindings enabled. If CySigyr was built with CySkalyr or CyKive, provide those packages too; the reference versions are 0.12.0 and 0.5.0 respectively.

The helper uses sibling checkouts' `build/install` prefixes on Windows and `build/install-linux` on Linux. Shared builds use the corresponding `-shared` prefixes. `--prefix` or `CYBRYD_DEPS_PREFIX` selects one prefix containing all dependencies. Direct CMake builds can use `CMAKE_PREFIX_PATH`.

## Build {#build}

```sh
git clone https://github.com/MrMybal/CyBryd.git
cd CyBryd
python scripts/build.py --install-prefix build/install
```

The helper finds Visual Studio on Windows, configures Release with tests and examples, builds and runs CTest. On Linux, select an installed compiler with `--compiler g++` or `--compiler clang++`. It does not download the Cyngine dependencies.

```sh
python scripts/build.py --shared
python scripts/build.py --asan
python scripts/build.py -D CYBRYD_WITH_LUAJIT=ON -D CYBRYD_WITH_INTEROP=ON
```

`--asan` selects clang-cl by default on Windows. Optional runtimes have additional [requirements](doc:runtimes#languages).

## Link the library {#link}

Point `CMAKE_PREFIX_PATH` at the installed dependency and CyBryd prefixes:

```cmake
find_package(CyBryd 0.2 CONFIG REQUIRED)
target_link_libraries(MyGame PRIVATE CyBryd::CyBryd)
```

`MyGame` is your application's existing CMake target. The aggregate target links the enabled modules. Include `cybryd/CyBryd.h`, initialize a `BrydHost` with your `cysigyr::TypeRegistry`, and call `registerEnabledRuntimes(host)`. Check returned results. Define your [profiles](doc:profiles#profiles) before loading scripts.

## Android {#android}

```sh
python scripts/build_android.py --run-tests
```

Install the NDK and matching dependencies under each sibling's `build/install-android-arm64-v8a`. The helper first builds host code generators and uses `adb` to execute tests. C# also needs the .NET Android workload's Mono runtime pack. Python is refused. Read [platform limits](doc:limitations#platforms) before choosing shared builds.
