// CyBryd - python/PythonRuntime.h
// The Python runtime ("python", ".py"): CPython (3.10 or later, the one installed on the machine) for the editor and
// tools: automation, asset import, build pipelines, with the whole CPython ecosystem (numpy...). Never in a shipping
// build nor on a device: CMake refuses CYBRYD_WITH_PYTHON for Android and when CySigyr has no editor metadata.
// This header does not include Python.h.
//
// Trust
//   Python is not sandboxed and has no quotas: a script can do anything the process can (files, network, native
//   code). It is meant for the editor, a trusted environment (docs/ExecutionPlan.md, section 6.7). The limits of a
//   context are not enforced; a script loaded under a profile that has limits gets a warning diagnostic
//   ("python:limits"). The mod loader never runs Python. The API profile still decides what the C++ side exposes.
//
// Interpreter
//   One CPython per process, started by the first runtime or compiler that needs it and never finalized (CPython
//   cannot be restarted reliably once extension modules are loaded). When the host process already runs CPython
//   (an editor embedding it), CyBryd uses it as it is. The GIL is held only during calls from CyBryd; Python
//   threads that a script starts keep running between them.
//
// Execution model
//   - Each script is a module of its own (not in sys.modules): its globals are its own, its exports are the
//     callables at its top level, `__name__` is the file's stem, `__file__` its virtual path.
//   - `import cyngine` gives the profile's API, resolved by name when used: `cyngine.Counter()`, `c.add(5)`,
//     `c.value`, `cyngine.Math.add(1, 2)`, `c.changed.connect(fn)`, `cyngine.Mode.Run`; see the module's docstring
//     (src/python/cyngine.py). Anything outside the profile raises an exception in the script.
//   - The API is the one of the script that is running: it works during calls from CyBryd (load, export,
//     callback) on their thread. Contexts (profiles) share the interpreter: they differ by what they see.
//   - Unloading a script drops its module, its signal connections and its callables (C++ code holding one gets
//     InvalidState), then runs a garbage collection: the C++ objects only the script held are released.
//
// Values
//   None, bool, int (i64; u64 above), float (f64), str (also cysokl::Name), enum -> IntEnum member (int),
//   C++ object <-> cyngine.Object, ScriptCallable <-> callable (a C++ function arrives as cyngine.NativeFunction).
//   Math values are immutable tuples: cyngine.Vec2, Vec3, Vec4 (f32 on the C++ side), DVec3 (f64), Quat.
//
// Bytecode
//   createPythonCompiler() writes a .pyc (CPython's own format: magic number, marshal data), which loads only on the
//   same CPython minor version. Asserts are kept (no -O).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/ApiProfile.h"
#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Codegen.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cybryd::python {

inline constexpr std::string_view kRuntimeName = "python";
inline constexpr std::string_view kExtension = ".py";

struct PythonRuntimeOptions {
    /// PYTHONHOME, when this runtime is the one that starts CPython. Empty: the PYTHONHOME environment variable,
    /// else (Windows) the prefix of the CPython CyBryd was built with, else CPython's own search. CPython is started
    /// with its isolated configuration: no other PYTHON* variable and no site-packages of the user are read. When it
    /// does not start, the runtime reports why as an error diagnostic "python:start".
    std::string home;
    /// Folders put in front of sys.path (the editor's script folders, a virtual environment's site-packages).
    std::vector<std::string> paths;
    /// Accept ScriptSourceKind::PrecompiledBytecode (.pyc from createPythonCompiler()).
    bool allowBytecode = true;
};

/// A new Python runtime, to register with BrydHost::registerRuntime. CPython starts at the first load or compile.
[[nodiscard]] CYBRYD_PYTHON_API std::unique_ptr<IBrydRuntime> createPythonRuntime(const PythonRuntimeOptions& options = {});

/// A stand-alone Python compiler (editor, cybrydc): source to .pyc, with syntax errors as diagnostics. Thread-safe.
[[nodiscard]] CYBRYD_PYTHON_API std::unique_ptr<IScriptCompiler> createPythonCompiler(const PythonRuntimeOptions& options = {});

/// The `python.stubs` codegen target: `cyngine.pyi`, the profile's API typed for editors and type checkers.
[[nodiscard]] CYBRYD_PYTHON_API const ICodegenTarget& pythonStubsTarget() noexcept;

/// The version of the CPython this build links ("3.11.4").
[[nodiscard]] CYBRYD_PYTHON_API std::string pythonVersion();

/// The `Editor` profile of docs/ExecutionPlan.md, section 4.3: every library (and types without one), the
/// EditorCallable methods, interop calls to the scripts the host publishes (CyBryd::Interop), and
/// ScriptLimits::unlimited(). For BrydHost::defineProfile.
[[nodiscard]] inline ApiProfileDesc editorProfile(std::string name = "editor") {
    ApiProfileDesc desc{};
    desc.name = std::move(name);
    desc.limits = cysigyr::ScriptLimits::unlimited();
    desc.rights = ProfileRights::AllLibraries | ProfileRights::EditorApi | ProfileRights::LiveEditing |
                  ProfileRights::Interop;
    return desc;
}

} // namespace cybryd::python
