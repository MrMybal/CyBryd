// CyBryd - csharp/CSharpRuntime.h
// The C# runtime ("csharp", ".cs"): C# scripts run by .NET, CoreCLR on desktop and Mono on Android.
//
// Execution model
//   - A script is a .NET assembly, loaded into its own collectible AssemblyLoadContext: unloading or hot-reloading
//     it drops the context. Text sources (.cs) are compiled with Roslyn in process (editor, desktop: needs the .NET
//     SDK); a device loads assemblies compiled beforehand (`cybrydc compile`), never sources.
//   - Exports are the public static methods of the script's public types ([CyExport("name")] renames one,
//     [CyHidden] leaves it out). Arguments convert to the parameter types (integers, floating point, bool, string,
//     CyObject, Vec2/3/4, Quat, DVec3, enums, delegates, Value); missing trailing arguments take the parameters'
//     default values; the result converts back. A number its parameter cannot hold fails the call (OutOfRange).
//   - Scripts reach C++ through CyBryd.dll (namespace CyBryd): Cy.Type / Method / Field / Signal resolve the
//     profile's API by name at run time, Cy.Call / Get / Set / Construct / Connect use it, with Value, the managed
//     counterpart of the Wasm ABI's cy_value. A member outside the profile, a read-only field or a dead object
//     throws CyException; uncaught, it fails the host's call with the same error code. The typed bindings of
//     `cybrydc codegen cs.guest` wrap that API.
//   - C++ objects are CyObject handles: the script holds one reference on each object it has seen, released at
//     unload (or earlier with Cy.Release), and may use those only (PermissionDenied otherwise).
//     Script-made objects (Cy.Construct) die with their script.
//   - Delegates given to C++ (callables, signal listeners) are invalidated when their script is unloaded or reloaded.
//   - Debugging: attach a .NET debugger to the process (Visual Studio, VS Code C# extension, Rider); the runtime
//     has no IScriptDebugHook breakpoints. Scripts compiled with debug information carry an embedded PDB.
//
// Limits: the compiler puts a checkpoint in each loop, at the start of each function and before each jump, and a script
// stops there once it is over a limit; the calls into C++ have one too. An assembly compiled by another compiler has
// only those (a warning at load, "csharp:checkpoints").
//   - ScriptLimits::maxInstructions counts checkpoints; maxExecutionTimeUs is the time of the call, without what .NET
//     takes to compile the code that runs for the first time. Timeout.
//   - maxMemoryBytes: what a script holds in the heap of .NET, which serves every script. Counted as far as it can be
//     proved: garbage never counts, nor does what other scripts allocate; a slow leak among scripts that allocate much
//     may go unseen. OutOfMemory.
//   - A recursion is stopped before the stack of the thread is full (Overflow), not at maxCallDepth.
// A single call into .NET that never comes back is not stopped, nor are the threads a script starts itself. C# scripts
// stay trusted code, with all of .NET: run third-party code in the Wasm runtime. Contexts and profiles apply as for
// every runtime (ExecutionContexts).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydRuntime.h"
#include "cybryd/core/Config.h"

#include <memory>
#include <string>
#include <string_view>

namespace cybryd::csharp {

inline constexpr std::string_view kRuntimeName = "csharp";
inline constexpr std::string_view kExtension = ".cs";

/// Version of the boundary between the runtime and its managed bridge (CyBryd.dll).
inline constexpr u32 kBridgeVersion = 2;

struct CSharpRuntimeOptions {
    /// Directory of CyBryd.dll (with CyBryd.runtimeconfig.json and, for sources, CyBryd.Compiler.dll). Empty: the
    /// CYBRYD_CSHARP_DIR environment variable, then <executable directory>/csharp, then the build tree's.
    std::string managedDir;
    /// The .NET installation (CoreCLR) or the deployed runtime pack (Mono). Empty: DOTNET_ROOT, then the default
    /// install locations; on Android, <managedDir>/runtime.
    std::string dotnetRoot;
    /// Roslyn (Microsoft.CodeAnalysis.CSharp.dll). Empty: the newest SDK of the installation that this .NET can run.
    std::string roslynDir;
    /// Reference assemblies scripts compile against. Empty: the SDK's .NET 8 reference pack, else the running
    /// runtime's assemblies.
    std::string referenceDir;
};

/// A new C# runtime, to register with BrydHost::registerRuntime. .NET starts on the first load or compile (not
/// here): without .NET, loads fail with Unavailable and a diagnostic.
[[nodiscard]] CYBRYD_CSHARP_API std::unique_ptr<IBrydRuntime> createCSharpRuntime(const CSharpRuntimeOptions& options = {});

/// Whether the .NET runtime can start with `options` (starting it if not done yet). The reason in `why` otherwise.
[[nodiscard]] CYBRYD_CSHARP_API bool managedRuntimeAvailable(const CSharpRuntimeOptions& options = {},
                                                             std::string* why = nullptr);

/// The `cs.guest` code generation target (also the runtime's codegen()): typed C# bindings of a profile over the
/// dynamic API of CyBryd.dll, one `<name>.cs` file.
[[nodiscard]] CYBRYD_CSHARP_API const ICodegenTarget& guestBindingsTarget();
inline constexpr std::string_view kGuestTarget = "cs.guest";

} // namespace cybryd::csharp
