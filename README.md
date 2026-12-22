<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/en/overview">Local manual</a><br>
      <a href="https://github.com/MrMybal/CyBryd">Repository</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle">
      <strong>CyBryd</strong>
    </td>
    <td width="300" align="right" valign="top">
      <p><sub>License</sub><br><a href="LICENSE"><strong>MIT</strong></a></p>
      <p><sub>Version</sub><br><a href="VERSION.md"><strong>0.2.0</strong></a><br><strong>Engine fixes</strong></p>
      <sub>Windows x64 · Linux x64 · Android arm64</sub>
    </td>
  </tr>
</table>

<h1 align="center">CyBryd</h1>

**CyBryd** is the scripting layer of the **Cyngine** ecosystem, for C++ game, editor and tool developers. One type declaration reflected with [CySigyr](https://github.com/MrMybal/CySigyr) exposes the same API to several languages; each application chooses its runtimes.

> **0.2.0 · Engine fixes** — Phases P0 through P11 are implemented; 0.2.0 brings back what Cyngine fixed in its copy. Read the [changes and known limitations](VERSION.md) and [issue tracker](https://github.com/MrMybal/CyBryd/issues) before integrating.

## Using CyBryd

Describe types with CySigyr, group the API into versioned libraries, and grant profiles the libraries, rights and limits they need. A `BrydHost` registers runtimes and loads each script under its selected profile.

- **Languages**: Luau, AngelScript and node graphs by default; optional LuaJIT, WebAssembly (WAMR, Wasm3, Wasmtime), C# and Python. Python is reserved for editors and tools; C# and Python execute trusted code.
- **Bindings**: editor definitions, C/C++ and Rust guest SDKs, C# and Python bindings, and static C++ calls generated at build time.
- **Content**: runtime plugins, mods isolated by context, interpreted or Luau-transpiled graphs, and live editing according to profile rights.
- **Tools**: `cybrydc`, DAP debugging for Luau/AngelScript/graphs, CyInsightLib tracing and synchronous calls between script exports through Interop.

The [bilingual manual](Documentation/Documentation.html#/en/overview) covers builds, profiles, runtimes, generation, mods, graphs and integration. After obtaining the sources, open **`Documentation/Documentation.html`** directly, keeping `DocData/` alongside it; no server is needed. GitHub displays the HTML file as source without executing the reader.

---

## Installation

Build the library from source. Requirements: **C++20**, **CMake 3.24+**, **Python 3**, installed CMake packages for **CySokl 0.4.0** and **CySigyr 0.2.2**, with script bindings. Reference packages also use CySkalyr 0.12.1 and CyKive 0.5.0.

The release notes record Windows x64, Linux x86_64 and Android arm64-v8a validation. Linux/Android shared-build combinations and other limitations are detailed in [VERSION.md](VERSION.md).

## Source and build

```sh
git clone https://github.com/MrMybal/CyBryd.git
cd CyBryd
python scripts/build.py --install-prefix build/install
```

The helper finds dependencies in sibling checkouts' installed prefixes, configures, builds and runs tests. `--prefix` or `CYBRYD_DEPS_PREFIX` selects one prefix. Integrate with `find_package(CyBryd 0.2 CONFIG REQUIRED)` and `CyBryd::CyBryd`.

<details>
<summary>Build options, runtimes and platforms</summary>

```sh
python scripts/build.py                 # Release, tests, ctest (Windows: finds Visual Studio itself)
python scripts/build.py --asan          # AddressSanitizer (clang-cl on Windows)
python scripts/build.py -D CYBRYD_WITH_LUAU=OFF   # without Luau
python scripts/build.py -D CYBRYD_WITH_ANGELSCRIPT=OFF   # without AngelScript
python scripts/build.py -D CYBRYD_WITH_WASM=ON -D CYBRYD_WASM_WASMTIME=ON   # Wasm: WAMR, Wasm3 and Wasmtime
python scripts/build.py -D CYBRYD_WITH_CSHARP=ON   # C# (needs the .NET 8 SDK or later)
python scripts/build.py -D CYBRYD_WITH_LUAJIT=ON   # LuaJIT (x64 and arm64)
python scripts/build.py -D CYBRYD_WITH_PYTHON=ON   # Python, editor only (needs CPython 3.10+ with its headers)
python scripts/build.py -D CYBRYD_WITH_INTEROP=ON   # calls between scripts across runtimes
python3 scripts/build.py --compiler g++   # Linux (also clang++), dependencies from build/install-linux[-shared]
python scripts/build_android.py --run-tests   # Android arm64-v8a (NDK), tests run on the device through adb
```

`scripts/build_android.py` takes the dependencies from the `build/install-android-arm64-v8a` prefixes and the newest
NDK of the Android SDK. The tests generate code at build time: the script first builds those generators for the
host (`--host-build`, passed as `CYBRYD_HOST_TOOLS_DIR`), and the tests read their data from the device directory
`CYBRYD_TEST_DATA_ROOT` (`/data/local/tmp/cybryd`), which `--run-tests` fills, then removes (unless `--keep`).

The Wasm engines are chosen with `CYBRYD_WASM_WAMR` (ON), `CYBRYD_WASM_WASM3` (ON) and `CYBRYD_WASM_WASMTIME` (OFF,
prebuilt C API, Windows x64 and Linux). The Wasm tests compile their guest modules at build time: clang with the
wasm32 target (an LLVM release) and, for the Rust module, rustc with `wasm32-unknown-unknown`.

C# needs the .NET 8 SDK or later to build (`dotnet`, or `CYBRYD_DOTNET`): it builds `CyBryd.dll` (the scripts'
API and the bridge) and `CyBryd.Compiler.dll` (Roslyn) into `<build>/csharp`, installed in `<bindir>/csharp`.
Running C# scripts needs a .NET 8 runtime or later on the desktop. On Android the runtime is Mono, from the .NET 8
runtime pack of the SDK's Android workload (`dotnet workload install android`), staged into `csharp/runtime` and
deployed with the application; devices load assemblies compiled beforehand (`cybrydc compile --runtime csharp`).
C# scripts are trusted code, held to their time, instruction and memory limits by checkpoints the compiler adds; attach a
.NET debugger to debug them.

LuaJIT is built from `third_party/luajit` by CMake: its build tools (minilua, buildvm) are compiled for the build
machine, also when cross-compiling (`CYBRYD_LUAJIT_HOST_C_COMPILER` names their compiler; by default the target's
compiler natively, else one found on the machine). A context with an instruction, time or call depth budget runs
in LuaJIT's interpreter with a count hook, so its budgets hold; a context without one runs compiled code.

Python links the CPython 3.10 or later found by CMake (`Python3_ROOT_DIR` picks one; on Linux the `python3-dev`
package): an editor running Python scripts needs that CPython, and its `.pyc` files load only on the same minor
version. CMake refuses `CYBRYD_WITH_PYTHON` for Android and against a CySigyr built without editor metadata.
Python scripts are trusted code: no sandbox, no quotas, never mods.

`CYBRYD_PLUGINS` (ON) enables dynamic plugin loading (in shared builds each runtime is also built as a plugin
module); `CYBRYD_ALLOW_NATIVE_MODS` (OFF) is reserved for native mods, not implemented yet.

Dependencies are taken from the official install prefixes of the sibling checkouts
(`../CySokl/build/install`, `../CySigyr/build/install`, ...), or from `CMAKE_PREFIX_PATH`.

A project builds its own `cybrydc` with its reflection (see `include/cybryd/cybrydc/Cybrydc.h`), then:

```cmake
cybryd_add_static_bindings(MyGame GENERATOR mygame_cybrydc PROFILE Gameplay LIBRARIES cy.math)
```

```cmake
find_package(CyBryd 0.2 CONFIG REQUIRED)
target_link_libraries(MyGame PRIVATE CyBryd::CyBryd)
```

</details>

---

## License

CyBryd uses the [MIT license](LICENSE). Keep the [complete third-party notices](THIRD_PARTY_NOTICES.md) and the license texts supplied with each dependency.

| Library · source | License · terms | Use / scope |
| --- | --- | --- |
| [CySokl 0.4.0](https://github.com/MrMybal/CySokl), [CySigyr 0.2.2](https://github.com/MrMybal/CySigyr) | [MIT](THIRD_PARTY_NOTICES.md) | Required C++ packages, distributed separately |
| [CySkalyr 0.12.0](https://github.com/MrMybal/CySkalyr), [CyKive 0.5.0](https://github.com/MrMybal/CyKive) | MIT | Dependencies according to the CySigyr configuration |
| [Luau 0.748](https://github.com/luau-lang/luau) | [MIT](third_party/luau/LICENSE.txt) · [Lua](third_party/luau/lua_LICENSE.txt) | Default runtime |
| [AngelScript 2.39.0](https://www.angelcode.com/angelscript/) | [zlib](third_party/angelscript/LICENSE.txt) | Default runtime and selected add-ons |
| [LuaJIT 2.1.1795877850](https://github.com/LuaJIT/LuaJIT) | [MIT / Lua](third_party/luajit/COPYRIGHT) | Optional runtime |
| [WAMR 2.4.6](https://github.com/bytecodealliance/wasm-micro-runtime) | [Apache-2.0 + LLVM](third_party/wamr/LICENSE) · [Attributions](third_party/wamr/ATTRIBUTIONS.md) | Optional Wasm engine |
| [Wasm3 0.9.0](https://github.com/wasm3/wasm3) | [MIT](third_party/wasm3/LICENSE) | Optional Wasm engine |
| [Wasmtime 51.0.0](https://github.com/bytecodealliance/wasmtime) | [Apache-2.0 + LLVM](third_party/wasmtime/LICENSE) | Optional prebuilt Wasm engine |
| [.NET / Roslyn](https://github.com/dotnet/runtime) | [MIT and notices](THIRD_PARTY_NOTICES.md) | Optional C# host and compiler; Mono pack on Android |
| [CPython 3.10+](https://github.com/python/cpython) | [PSF-2.0](THIRD_PARTY_NOTICES.md) | Optional interpreter, editor only |
| [CyInsightLib 0.1.1](https://github.com/MrMybal/CyInsightLib) | [MIT](THIRD_PARTY_NOTICES.md) | Optional tracing; runtime shared by the process |
| [CyDoc 0.2.0](https://github.com/MrMybal/CyDoc/tree/v0.2.0) | [MIT](Documentation/DocData/licenses/cydoc.txt) | Documentation reader and generation |
| [marked](https://github.com/markedjs/marked), [PrismJS](https://github.com/PrismJS/prism), [esbuild](https://github.com/evanw/esbuild) | [MIT](Documentation/DocData/licenses/) | Documentation build only |

This table indexes licenses and does not replace the complete notices.

## References

- [Manual](Documentation/Documentation.html#/en/overview)
- [Architecture](docs/Architecture.md)
- [Design plan (French)](docs/ExecutionPlan.md)
- [Version notes](VERSION.md)
- [Repository and issues](https://github.com/MrMybal/CyBryd)
