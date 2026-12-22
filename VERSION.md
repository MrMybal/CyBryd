# CyBryd Version History

Current library version: **0.2.0**, released 2026-12-16.

## Unreleased

Library audit of 2026-12-22.

- **B1 — fixed (LuaJIT): a script can no longer end the process with an argument the C runtime refuses.** On Windows,
  `os.date("%Q")` did, in the sandbox too; so did `io.open` and `io.popen` with an invalid mode and `file:setvbuf` with
  an invalid size where `allowFileIo` opens `io`. They are script errors now. `os.date` takes the conversions of C99
  without the `E` and `O` modifiers, `io.open` the modes `r`, `w`, `a` with `+` and `b` or `t`, `io.popen` `r` or `w`
  with `b` or `t`, on every platform.
- **B11 — fixed (Luau, LuaJIT, AngelScript, Python, C#): a new version that fails while it starts no longer takes the
  old one with it.** A hot reload starts the new version beside the old one, which goes only once the new one is
  there; what a failed version gave to C++ (functions, connections, objects) goes with it. A new version that starts
  well keeps the functions and connections it made while starting (AngelScript and C# lost them). Changed (result):
  reloading a script from the code its own new version runs while starting is refused with `InvalidState`.
- Fixed with it: an AngelScript script whose global variables fail to initialize leaves nothing behind; a C# script
  that fails in a module initializer is reported with its own error instead of .NET's `TypeInitializationException`,
  and the time limit of the profile no longer counts the compilation of the source.
- New test suite `cybryd_hostile_tests`: the same hostile scripts in every language of the build.
- **B2 — fixed (every language): a script unloaded or reloaded by a call it is making no longer leaves the runtime on
  freed memory.** Luau, LuaJIT, AngelScript and Python destroyed the script under the running call. The script is now
  gone for the host at once, with the functions and connections it gave C++, and the calls in progress go on to their
  end before the rest is released; its context may be released by the same call. Changed (result): WebAssembly, C# and
  graphs do the same instead of refusing with `InvalidState` ("cannot be unloaded while it runs"). An interpreted
  graph still refuses to be reloaded while it runs. See `BrydRuntime.h`.
- Fixed with it: a load that fails in a context released meanwhile lets the context's VM go; the execution budget of a
  graph's released context is dropped.
- **B3 — fixed (core): unregistering a C++ module destroys the objects of it that scripts had released but that were
  still queued.** `ObjectTable::onModuleUnregistered` forgot the queue of `collect()`: the next tick called the destroy
  function of a module that may be unloaded. Such an object the engine frees itself (`onObjectDestroying`) is no longer
  destroyed a second time either. `onModuleUnregistered` counts the queued objects.
- **B4 — fixed (mods): a mod can no longer be written in C#.** `ModLoader` refused Python only, so a C# mod of the most
  restricted profile had all of .NET: files, processes, network. New member `ModPolicy::allowedRuntimes`, the languages
  of mods: by default `luau`, `angelscript`, `nodal` and `wasm`. Changed (API, result): C# and LuaJIT mods are refused
  with `PermissionDenied` unless the host adds them; Python is refused even if listed. New option
  `cybrydc mod check --allow-runtime R`.
- **Fixed (plugins, Windows, found while testing): a file that is not a library no longer freezes the host.** Windows
  opened its "Bad Image" dialog box in `loadPlugin` and `probePlugin`, and the thread waited for someone to close it.
  The load now fails with `InvalidData` at once, as documented, and the host's error mode is given back. The same for
  the library that starts .NET. API and formats unchanged.
- **B5 — fixed (every language): a script function called while another thread unloads its script.** The call waited for
  the runtime's lock with a raw pointer to the script, read once the script was freed. A function given to C++ now holds
  a link looked up under the lock (new SDK header `cybryd/sdk/ScriptLink.h`, for runtimes of your own too): the call
  returns `InvalidState`, even when the runtime itself is gone meanwhile. Existing API and formats unchanged.
- **B6 — fixed (every language): two scripts of different languages that call each other from two threads.** Each runtime
  had a lock of its own, kept during the calls into C++: each thread held one and waited for the other. All the runtimes
  of a `BrydHost` now run their scripts under one lock. New: `BrydHost::scriptMutex()`, which a runtime of your own must
  use too, and `IBrydRuntime::closeDebugger()` (does nothing by default; the runtimes that stop at breakpoints
  implement it), called before the runtimes shut down. Changed (behaviour): scripts of two languages of one host no
  longer run at the same time on two threads, and a script stopped at a breakpoint makes the calls into every language
  wait. Compiling C# no longer waits for running scripts. Runtime plugins must be rebuilt (new virtual function):
  `CYBRYD_PLUGIN_ABI_VERSION` is 2, and `loadPlugin` refuses those of 0.2.0 with `VersionMismatch`.
- **B7 — fixed (every language but graphs, which cannot disconnect): a script undoes only its own connections.** The id
  given to `disconnect` went straight to the signal, and ids are numbers in a row: a script could cut the listeners of
  the engine and of other scripts. New SDK class `cybryd/sdk/ConnectionList.h`, the connections of a script, used by all
  the runtimes. Changed (result): `disconnect` with an id the script did not get from this signal of this object raises
  `PermissionDenied`, where an unknown id raised `NotFound`. A `connect` whose object died meanwhile now fails.
- **B8 — fixed (WebAssembly, C#): a script reaches only the objects it was given.** A handle is a number a module can
  guess (a slot and a generation), and the runtime accepted any live one: a module could read, write and call objects
  of the engine or of another mod. `get`, `set`, `invoke`, `connect`, `disconnect` and object arguments now take only
  the handles the instance holds. Changed (result): any other handle raises `PermissionDenied`, an object the module
  gave back with `release` included; a host that passed handles as integers must pass the object. ABI unchanged.
- **B9 — fixed (WebAssembly): a trap gives the module its stack back.** C, C++ and Rust modules keep a stack in their
  linear memory; a trap left the frames of the functions it ended there, and after a few hundred errors every call
  failed for good ("out of bounds memory access"). The runtime finds the global that holds the stack pointer (by its
  name, or, in a stripped module, as the only mutable `i32` that does not start at zero), exports it to itself as
  `cybryd:stack` when it loads the module, and puts it back after a failed call. Nothing to change or rebuild in the
  modules. Names starting with `cybryd:` are reserved in the exports of a module.
- **B14 — fixed (WebAssembly): what a module runs when it is loaded has the limits of a call.** The engines ran the start
  function by themselves, without a budget: a module could stop the application by looping there. The runtime takes it
  out of the module and calls it as any export, with the three engines. Changed (result): past its limits, the load
  fails with `Timeout`; a start function may call the host with every engine (WAMR refused, Wasmtime could not read its
  memory); `__post_instantiate` and `__wasm_call_ctors`, when exported, are run at load by every engine (WAMR only, so
  far) and must not be called by the host as well.
- **B10 — fixed (LuaJIT, and the same in Luau and AngelScript): no function of a script library escapes the limits.**
  LuaJIT matched its patterns in C with nothing counted: `string.find(("a"):rep(60), "a*a*a*a*a*a*a*b")` ran for hours.
  Its matcher now counts its work as instructions and runs the limit hook meanwhile. Found with it: plain searches, `%b`
  and long classes in Luau, large strings made in a loop in both, and in AngelScript `find`, `findLast`, `findFirstOf`...
  (now in linear time), `split` with an empty delimiter (never returned, now an exception) and `regexFind`.
  Changed (scripts): AngelScript's `string.regexFind` is gone, nothing can stop `std::regex` (and it runs out of stack
  on a long string). Vendored sources changed: `lib_string.c`, `lj_dispatch.c`, `lj_str.c`, `lj_obj.h`,
  `luajit_rolling.h` (LuaJIT), `lstrlib.cpp` (Luau), `scriptstdstring` (AngelScript); see their `CYBRYD.md`.
- **B12 — fixed (LuaJIT, and Luau with a time limit): a script cannot catch the error of its limits.** With `pcall`,
  `xpcall` or a coroutine in a loop, it caught the error each time and never gave the hand back. Once its instructions or
  its time are spent, the error comes again at the next instruction (LuaJIT), call or loop turn (Luau), until the
  outermost call from C++ has returned. Changed (result): a call that spent its budget fails with `Timeout` even when
  the script caught the error and returned a value. A call too deep can still be caught. LuaJIT's `lj_err.c` runs the
  handler of an `xpcall` with the hooks on (see `third_party/luajit/CYBRYD.md`).
- **B13 — fixed (AngelScript): the initializers of global variables run under the limits.** AngelScript ran them in a
  context of its own making, without the callback that counts: `int x = forever();` held the host when it was loaded.
  The same went for the destructors of script classes that run outside of a call (unload, reload, garbage collection, a
  function C++ releases, the end of the engine): they get a budget of their own, shared by all that is released at
  once. Changed (result): a load whose initializers spend the budget fails with `Timeout` (`Overflow` for the depth);
  so does a call whose last destructor spends it; such a destructor can no longer connect a signal or give C++ a
  function, its script is gone.
- **B15 — fixed (graphs): a graph has a depth limit and a memory limit.** A chain of some thousand pure nodes overflowed
  the stack and ended the process: more than 128 in a row is now an error of the graph (`nodal:depth`), and the pure
  nodes under evaluation are bounded over nested calls too (`Overflow`). The interpreter enforces `maxMemoryBytes`: the
  long strings of a graph, 128 bytes for each object it keeps, the values of its calls in progress (`OutOfMemory`, and
  so does an allocation that fails). Joining, comparing or handing over a string counts a node for each 64 characters:
  copying a large one in a loop escaped the instruction limit. Long strings are shared instead of copied at each node.
  Found with it, in the transpiler: branches and loops too deep inside one another ended the process, and a graph of
  200 nodes whose `and` nodes read each other twice wrote Luau text without end when it was loaded; both are errors of
  the graph now (`nodal:transpile`, over 128 blocks inside one another or 200 000 lines). In Luau, memory is collected
  after a call that ran out of it, as LuaJIT did, instead of failing the calls that follow.
- **O1 — members of objects are reached about twice as fast from Lua.** Each `o.value` searched the member twice by name,
  its declaring type by id, and locked the object table twice. A member now knows its declaring type, the object is
  looked up once, and each VM remembers its members by (type of the object, address of the name) in a table of 256
  entries, without hashing a string (Luau's atoms would only serve Luau, with a table of names to keep for the life of
  the VM). Measured on `Counter` (read, write, method that emits a signal): Luau 78, 78, 98 ns → 41, 41, 74 ns; LuaJIT
  93, 105, 172 ns → 52, 55, 133 ns; an inherited member (up to 130 ns, 205 for the method) now costs the same.
  Added (API): `owner` in `ExposedField`, `ExposedMethod` and `ExposedSignal`, `ApiSurface::declaring` and `serial`,
  `Binder::object` and `objectFor`, the forms of `Binder::call`, `get`, `set`, `callFast`, `getFast` and `setFast` that
  take an object already found, and `MemberCache` (`cybryd/sdk/MemberCache.h`) for other runtimes.
- **Fixed (Luau, LuaJIT, found while testing, completes B10): the work of the `table` library counts against the limits.**
  No instruction and no reading of the clock saw a function that goes through a large table: `table.sort` of 4 million
  equal elements, `table.insert(t, -2147483648, 1)` (15 s in one LuaJIT call), `table.concat`, `next` and `pairs` over
  the holes of a table. A script went on for seconds, or for ever when only its instructions were limited. Such work is
  now counted, and the clock is read more often when the steps of a script are long (new SDK class
  `cybryd/sdk/BudgetClock.h`): these scripts stop within about 20 ms of a limit of 50 ms. Left: in LuaJIT, the holes that
  `next` and `pairs` skip count for one instruction, only `maxExecutionTimeUs` stops a loop of them. Changed (result): a
  script that makes heavy use of large tables reaches `maxInstructions` sooner.
- **Fixed (AngelScript, found while testing): a script can no longer corrupt the memory of the host with an array, nor
  end the process with `formatFloat`.** `removeRange(1, 0xFFFFFFFF)` moved memory outside of the array. The methods of
  the elements that an array calls (`opCmp`, `opEquals`, `opAssign`, constructor, destructor) could change the size of
  that same array: the sort, the search or the copy went on with freed memory; an `opCmp` that contradicts itself drove
  the sort out of the array. `formatFloat(1e300)` did not fit where it was written, and Windows ended the process. The
  work of the functions of arrays and strings (copy, sort, search, `join`...) also counts against the limits now, as in
  the other languages. Changed (result): an array in use refuses to change size, a script exception; equal elements
  keep their order in a sort, not-a-numbers come last; `formatInt`, `formatUInt` and `formatFloat` refuse a width or a
  precision over 65535.
- **A1 — new tests: hostile scripts in every language, and threads.** `cybryd_hostile_tests` now also gives each
  standard library, and the imports of a WebAssembly module, arguments they cannot use (dates, formats, sizes, addresses:
  6,000 calls), and runs four threads at once in each language: calls, errors, functions and signals given to C++,
  versions that are loaded and unloaded. With the tests of B2 to B15 it covers a script that unloads itself, the
  connection of another script, a forged handle, 10,000 errors in a row and patterns that never end. It runs with every
  build, under AddressSanitizer with `CYBRYD_SANITIZE_ADDRESS`. No change of the library.
- **A2 — `maxExecutionTimeUs` is a real limit in WebAssembly, with every engine.** WAMR (the default engine) and Wasmtime
  looked at the clock at host calls only: a module that called nothing went on for as long as its instructions lasted,
  for ever when only its time was limited. WAMR now reads the clock every so many instructions, and Wasmtime's code is
  interrupted by a thread of the engine, which starts with the first call that has a time limit. Filling, copying or
  growing the memory counts for its size, with Wasm3 too. Measured: 50 to 75 ms for a limit of 50 ms, in every case
  tried. Changed (result): a module over its time gets `Timeout` where it went on; `maxInstructions` holds for a whole
  call with WAMR, where each function of the module that the host called back had the whole budget again, and may be
  over 2^31. Speed: unchanged for WAMR and Wasm3; a tight loop is slower with Wasmtime (70 ms instead of 50 for 500
  million instructions), the rest is not.
- **C# scripts are held to their limits** (A3): nothing stopped a C# script that looped, a recursion without end closed
  the process, and its memory was not counted. The compiler now puts a checkpoint in each loop, at the start of each
  function and before each `goto`, and the script stops there: `Timeout` for the time and the instructions (counted in
  checkpoints), `OutOfMemory` for the memory, `Overflow` for a recursion, which is stopped before the stack is full. The
  time does not count what .NET takes to compile the code that runs for the first time, nor the compilation of a script
  the running one asks to reload. `ScriptLimits::maxInstructions` and `maxMemoryBytes` now hold for C#, and its runtime
  reports `InstructionQuotas`: **check the limits of your C# profiles**.
  **Compile your C# assemblies again** with `cybrydc`: one without checkpoints is only checked where it calls C++, as
  before, and a warning (`csharp:checkpoints`) says so when it loads. Limits to know: a single call into .NET that never
  comes back is not stopped; the memory of a script is what can be proved against it, since one heap serves them all.
  About 0.3 ns per turn of a loop and 1 ns per function in an optimized assembly, 2 ns when loaded from source.
  `kBridgeVersion` is 2: `CyBryd.dll`, `CyBryd.Compiler.dll` and the runtime go together.
- **An error a script caught is over** (B16): the host got its code when the call failed later for another reason (a
  missing argument caught by `pcall`, then `error("other")`: `InvalidArgument` instead of `Internal`). In Luau, LuaJIT,
  AngelScript and Python the code of a refusal now goes to the host only when the error that ended the call holds its
  message: not caught, thrown again or wrapped. The same for a recursion caught in Luau or LuaJIT (`Overflow`).
- **The patterns of a mod manifest cost nothing** (B17): each `**` doubled the time of a match, so a hostile manifest
  held the host before any limit applied (ten: 0.3 s, twelve: 11 s). The time is now that of the pattern times the path;
  what a pattern matches does not change.
- **No number changes value on its way into a script** (B18). A number that the parameter of an AngelScript, C# or
  WebAssembly function cannot hold fails the call (`OutOfRange`) instead of losing its high bits (300 gave 44 to an
  `int8`), as a parameter of C++ always did. In Luau, LuaJIT and graphs, whose numbers are doubles, an integer of C++ more
  than 2^53 from zero (an identifier, a hash) is now an **`Int64`** value: exact, equal to itself, usable as a table key,
  compared with `<`, given back as it was, shown with `tostring`, rounded with `:toNumber()`, made with
  `Int64.parse(text)`; arithmetic on it is an error. It was rounded: 9007199254740993 came back as ...992, and an
  identifier above 2^63 could not come back at all.
  - C#: `Value.AsInt`, `AsLong`, `AsULong` and `AsFloat` throw a `CyException` when the type does not hold the number.
  - WebAssembly guests: `cy_uint` / `cy_as_uint` (C) and `Value::uint` / `as_uint` (Rust), used by the generated bindings:
    a `u64` from 2^63 up was refused by C++. Bindings to generate again for it.
  - The Luau runtime does not build any more for a 32-bit target, where it already took one object for another.
  - `Int64` is a reserved global name in Luau and LuaJIT. New header `cybryd/sdk/Numbers.h` for the runtimes.
- **WebAssembly and C#: a reference follows the API** (B19). A type or a member that a script found was taken for up to
  date when the new API was at the address of the old one: after two changes of the API (C++ modules reloaded) the script
  used freed memory, or a method that its profile had lost. The API's serial number is compared now.
- **Numbers do not depend on the language of the process** (B20). Once `setlocale` had chosen a language with a decimal
  comma (French, German; graphical libraries do it), a graph or a mod manifest with `1.5` was refused, a Luau script
  with `1.5` did not compile, and `tostring`, `string.format`, `formatFloat`, transpiled graphs, AngelScript default
  values, static bindings and the debugger wrote `1,5`. Everything reads and writes `1.5` now.
- **Luau and LuaJIT: `disconnect` takes only the number of a connection** (B20). 1.5 undid connection 1, and a negative
  number or not-a-number was undefined behaviour: they are refused like an unknown connection.
- **WebAssembly: the strings that a module does not take count** (B20). The host kept them until the end of the call,
  outside of every limit: 400 MiB for a module limited to 32. Together they hold at most `maxMemoryBytes`, then the call
  fails with `OutOfMemory`. `invoke` accepts 0 for the result, when the module does not want it.
- **Luau and LuaJIT: two runs of a game are the same** (B21). Luau drew the seed of `math.random` from the clock and an
  address, so that no run could be replayed or compared: every context starts from the same seed, as in LuaJIT. There,
  it was the order of `pairs` that changed at each run; it depends only on what the script does now (LuaJIT built with
  `LUAJIT_SECURITY_STRID=0`). A script that wants other numbers at each run calls `math.randomseed` with a seed of its
  own, such as `os.time()`. The order of a table whose keys are tables, functions or objects still follows their
  addresses. Nothing changes in .NET and Python: give a seed to `new Random(seed)` and `random.seed(seed)`.

## 0.2.0 — 2026-12-16

What Cyngine fixed or added in its copy of CyBryd, brought back. Requires CySokl 0.4.0 and CySigyr 0.2.2 (validated
with CySkalyr 0.12.1 and CyKive 0.5.0). Built with clang-cl 23.1.7, `/W4 /WX`.

- Changed (API): a static binding returns a `Status` (`StaticFn` is
  `Status (*)(void* self, const StaticValue* args, StaticValue* result) noexcept`). Code generated by `cybrydc` 0.1.0
  must be generated again. `cybryd::staticReturn` gives a call's value back, or the failure of a method that refuses.
- Added: methods that refuse. A C++ method may return `cysokl::Status` or `cysokl::Result<T>` (CySigyr 0.2.2): a
  script receives nothing or the `T`, and a failure is the failure of the call, with the method's message, in every
  language and through static bindings. New conformance case `method_refusal` (17 cases).
- Added: `trace::releaseCaches()` gives back the trace's caches (scripts' own sites, diagnostics, statistics) and the
  scope stack of the calling thread; `SiteCache::clear()` gives back the memory of one cache. Call it when scripting
  shuts down.
- Fixed: nothing of CyBryd stays in the heap once everything it made is gone (an application that counts what is left
  at its end found blocks): the graph compiler's and palette's type tables are fixed arrays; the Wasm import tables
  are built with the first Wasm runtime and freed with the last (nothing allocated before `main` either); WAMR's
  adapter gives back its tables with its last engine; AngelScript's `std::string` factory goes with the last engine (a
  local change to the add-on); the text of a failed C++ call from C# is a fixed buffer of the thread; why .NET or Mono
  did not start is given back when the runtime is destroyed. New test `cybryd_heap_tests`, one process per case
  (static builds without sanitizers).
- Fixed: C# did not start on Windows when the .NET installation was named with forward slashes (`dotnetRoot`).
- Changed: the C# bridge targets the .NET of the SDK that builds it (`net<major>.0`, 8 or later), and Mono's pack
  of the same version.
- Changed: CPython starts with its isolated configuration: no `PYTHON*` variable (CyBryd itself still reads
  `PYTHONHOME`) and no site-packages of the user. Why it did not start is an error diagnostic `python:start` instead
  of text on stderr.
- Fixed: LuaJIT on Android: an error raised from JIT-compiled code (a memory quota met in a trace) ended the process.
  The NDK's unwinder (LLVM's libunwind) is now given the FDE of the JIT-compiled code, as on macOS (`lj_err.c`, a
  local change described in LuaJIT's `CYBRYD.md`).
- Fixed: builds with clang-cl `/W4 /WX`: unused private fields of `CallScope` without the trace, an unused
  `thread_local`, an unused function without editor metadata, and `/fp:precise` against CySkalyr's
  `-ffp-contract=off` (clang-cl now uses `-ffp-contract=off -fno-fast-math`, `cl` keeps `/fp:precise`).

## 0.1.0 — 2026-12-05

First release: the whole plan of `docs/ExecutionPlan.md` (phases P0 to P11). Requires CySokl 0.3.1 and CySigyr 0.2.1
(validated with CySkalyr 0.12.0 and CyKive 0.5.0). C++20, CMake 3.24+, MIT.

- Core: `BrydHost` over CySigyr's `ScriptHost`, versioned API libraries, API profiles (libraries, limits, rights),
  the generational object table, the API surface of each profile, the `Binder` every runtime shares, static
  bindings, the conformance suite (16 cases) and the SDK to add a language.
- Languages: Luau and AngelScript (on by default), WebAssembly (WAMR, Wasm3, Wasmtime; C/C++ and Rust guest SDKs),
  C# (CoreCLR on the desktop, Mono on Android, Roslyn in the editor), LuaJIT, Python (CPython, editor only), and
  node graphs (`nodal`, interpreted or transpiled to Luau, live editing).
- Tools: `cybrydc` (compile, run, code generation per profile, static bindings, `mod check`, `debug`), dynamic
  runtime plugins behind a C descriptor, isolated mods (`mod.cybryd.json`), debugging through DAP (VS Code
  extension), tracing into CyInsightLib, and calls between scripts across runtimes (`CyBryd::Interop`).
- Validated on Windows x64 (clang++, MSVC `cl` static and shared, clang-cl with ASan and UBSan), Linux x86_64 (WSL
  Ubuntu 24.04: GCC 13, Clang 18, ASan and UBSan) and Android arm64-v8a (NDK 27.2, API 28, run on a Meta Quest 3).
  The installed package was checked with a consumer project (`find_package(CyBryd 0.1)`, every enabled runtime and
  an Interop call): Windows static (clang++) and shared (`cl`), Linux static (GCC).
- Fixed: the installed `CyBrydConfig.cmake` asked for CySigyr 0.2.0; it now asks for 0.2.1, what CyBryd is built
  against.

Known limitations of 0.1.0:

- Builds: Linux shared builds against the official CyKive 0.5.0 Linux shared prefix (its static archives are not
  position-independent; they pass against the same commit rebuilt with `CMAKE_POSITION_INDEPENDENT_CODE=ON`);
  Android shared builds (no shared Android prefix of CySigyr); Linux arm64 and 32-bit targets not validated; the
  VS Code extension tested through a DAP client, not the VS Code UI.
- Languages: no Luau native code generation or type checking (Analysis); a C++ function cannot become an
  AngelScript function; C# NativeAOT not implemented (Mono on Android); no WAMR AOT, Zig or AssemblyScript SDKs.
- Debugging: breakpoints through `IScriptDebugHook` for Luau, AngelScript and graphs only (C#: attach a .NET
  debugger; Python: debugpy; LuaJIT and Wasm: none); no conditional breakpoints, setting variables or expression
  evaluation. Tracing scopes from LuaJIT and Python scripts and C# tracing not done.
- Mods: no native mods (`CYBRYD_ALLOW_NATIVE_MODS` reserved), no signing, the manifest content is provisional, no
  hot reload of mods.
- Graphs: no graph families (behaviour trees, dialogues, state machines), no latent nodes.
- Interop: C#, AngelScript, Wasm and graphs are targets only; calls are synchronous.

The history of the phases follows, newest validation notes first.

Linux and Android validation of P0 to P7, 2026-12-04. Nothing changes for code that builds today; the fixes below
are bugs the other platforms showed.

- Fixed: `json::Value` (mod manifests, graphs) did not compile with Clang and libstdc++ (C++20 instantiates the
  `constexpr` members of `std::vector<std::pair<std::string, Value>>` while `Value` is incomplete): its special
  members are now defaulted below the class.
- Fixed: AngelScript's per-thread data leaked for every thread other than the one releasing the last engine that
  ran a script (the debugger's threads, a game's worker threads): the runtime now calls `asThreadCleanup` when
  such a thread ends.
- Fixed: the conformance case `dead_object` leaked its object when a runtime skipped it.
- Fixed: `NativeConformanceLanguage` is exported as a class: its vtable was hidden from users of a shared
  `CyBryd::Conformance` on Linux.
- Fixed: the DAP server's TCP transport on POSIX: `recv` / `send` lengths as `size_t`, and `MSG_NOSIGNAL` (a client
  that disconnects is an error, not a SIGPIPE that ends the process).
- Fixed: WAMR on Android links `liblog` (its `os_printf` writes to logcat).
- Fixed: sanitizer builds with GCC: AngelScript and the Wasm engines skip the same UBSan checks as with Clang
  (unaligned bytecode immediates by design; AngelScript also `nonnull-attribute`, for `memcpy(nullptr, nullptr, 0)`);
  WAMR is built without ASan's use-after-return detection on Linux (its fake frames looked like a native stack
  overflow to WAMR).
- Fixed: a `-Wsign-conversion` error under GCC (static binding count).
- Added: `scripts/build_android.py` (NDK cross-compilation; `--run-tests` copies the tests, libraries, plugins, Wasm
  modules and test data to `/data/local/tmp/cybryd` on the device, runs them through adb, then removes the
  directory); `scripts/build.py --no-build` (configure only).
- Added: CMake `CYBRYD_TEST_DATA_ROOT` (where cross-compiled tests find their data on the target) and
  `CYBRYD_HOST_TOOLS_DIR` (a native build tree whose `cybrydc_conformance` and `cybrydc_wasm` generate the bindings
  of a cross-compiled build; without it, `cybryd_static_tests` is left out and the Wasm tests refuse to configure).
- Validated on Linux (WSL Ubuntu 24.04, x86_64): GCC 13 and Clang 18 with libstdc++, static (13 tests), with
  tracing, with ASan and UBSan (GCC and Clang), WAMR alone, Wasm3 alone, without the debugger, without plugins and
  AngelScript, without Luau, without the graph module; shared with GCC, and shared with Clang and tracing (14
  tests).
- Validated on Android: NDK 27.2, arm64-v8a, API 28, run on a Meta Quest 3 (Android 14): 13/13 with Wasm (WAMR and
  Wasm3, C and Rust guest modules), the graph module and the debugger (DAP over TCP on the device), 12/12 with the
  default options.
- Not validated: Linux shared builds against the official CyKive 0.5.0 Linux shared prefix, whose static archives
  are not position-independent (`libcykive_json.a`: "recompile with -fPIC"); they pass against the same CyKive
  commit rebuilt with `CMAKE_POSITION_INDEPENDENT_CODE=ON`. To fix in CyKive's Linux shared prefix.
- Added: Wasmtime 51.0.0 for Linux x86_64 (`third_party/wasmtime/lib/x86_64-linux/libwasmtime.so`, from the
  release's C API archive, SHA-256 checked against the release). Validated on Linux with the three engines (GCC),
  Wasmtime alone (Clang), Clang with ASan and UBSan, and shared (GCC, with the PIC CyKive above).
- Not validated: Android shared builds (no shared Android prefix of CySigyr); Linux arm64; the VS Code UI.

Dependency update, 2026-12-04. Requires CySokl 0.3.1 and CySigyr 0.2.1; no change to CyBryd's interface or
behaviour.

- Validated against the official prefixes of CySokl 0.3.1 (`a2a6c2db879d62883dbf362215f814ddb6dfc73e`), CySigyr 0.2.1
  (`bf20c06c1f2be16e856ddb64c3e40fae5cd861b4`), CySkalyr 0.12.0 (`a1414a456c77c6c38cd94f8012d2d67cb36ef8bf`) and
  CyKive 0.5.0 (`66360a64f3577ac2f4da02e3fe56f77870a0cf01`): `find_package(CySigyr 0.2.1)` and `scripts/build.py`
  ask for 0.2.1. CySkalyr 0.12.0 only adds header types (`Vec3A`, `Vec3Wide`, `Mat3Wide`), which CyBryd does not
  map yet; its maths types reach scripts as before.
- Validated: the 14 configurations of the P7 build matrix (clang++, MSVC `cl` static and shared, with and without tracing, clang-cl with ASan and UBSan, each Wasm engine, without each optional module), static and shared prefixes.

Phase P0 (skeleton), 2026-12-04. Requires CySokl 0.3.1 and CySigyr 0.2.0.

- Added: CMake project, options for every planned runtime and module (each refuses to configure until it
  is implemented), `CyBryd::Core`, `CyBryd::SDK`, `CyBryd::Conformance`, `CyBryd::CyBryd`, install rules
  and `find_package(CyBryd)`.
- Added: `BrydHost` (wraps `cysigyr::ScriptHost`), `ObjectTable` (generational object handles),
  `ApiLibraryRegistry` / `ApiProfileRegistry` (versioned API libraries and profiles mapped to CySigyr
  execution contexts), `ApiSurface` (what a profile exposes), `IScriptCompiler`, `IBrydRuntime`.
- Added: SDK `Binder` (calls, fields and construction through a profile) and `CallableTracker`
  (callables invalidated when their script is unloaded or reloaded).
- Added: conformance suite (15 cases: calls, default arguments, engine and script-owned objects,
  visibility per profile, destroyed objects, inheritance, callables, hot reload, signals, load
  diagnostics, context limits, unknown profiles) and the `native` reference runtime, which passes
  every case but `context_limits` (no instruction quotas).
- Validated (P0): clang++ (Visual Studio LLVM) Release static and shared, clang-cl RelWithDebInfo with
  AddressSanitizer; warnings as errors.

Phase P1 (Luau), 2026-12-04. Bundles Luau 0.748 (MIT).

- Added: `CyBryd::Luau` (`CYBRYD_WITH_LUAU`, ON by default) with `createLuauRuntime()` and
  `createLuauCompiler()`, and `CyBryd::LuauEngine` (Luau Common/Ast/Bytecode/Compiler/VM built from
  `third_party/luau`, Luau's API kept private).
- Runtime: one sandboxed VM per execution context, one thread and global table per script; profile types
  resolved by name (`Counter.new()`, `Math.add`, `c.value`, `c:add(5)`, `c.changed:connect(fn)`); C++ objects
  as userdata over `ObjectHandle` (one userdata per object); Lua functions as `ScriptCallable`s invalidated on
  unload or reload; `Vec3f` as Luau `vector`; hot reload; source or bytecode (`allowBytecode` option).
- Limits: memory quota exact (VM allocator); time quota checked at Luau safepoints; instruction quota
  approximate (counted in safepoints); errors keep the host's Status (PermissionDenied, Timeout,
  OutOfMemory...) and reach the debug hook as diagnostics with their line.
- Compiler: source to Luau bytecode in process, on device too, with line diagnostics.
- Math values: `Vec2f`, `Vec4f`, `Quatf` and `DVec3` as immutable userdata (`Vec2.new`, `Vec4.new`,
  `Quat.new` / `Quat.identity` / `Quat.fromAxisAngle`, `DVec3.new` / `DVec3.fromVector`) with components,
  arithmetic (`+ - * /`, unary `-`, `==`, Quat products and rotation of a `vector`) and methods (`length`,
  `dot`, `normalized`, `conjugate`, `rotate`, `toVector`); `DVec3` keeps f64. `cysokl::Name` crosses as a
  string, enums as numbers; exposed enums are read-only global tables (`Mode.Run`). The global names `Vec2`,
  `Vec4`, `Quat` and `DVec3` are reserved.
- `maxCallDepth`: enforced in call frames of the script's thread, on each Luau function entry; fails with
  `ErrorCode::Overflow` (a script may catch it with `pcall`, unlike the time and instruction budgets).
- Definitions: `cybryd::luau::generateDefinitions(surface)` writes the `.d.luau` file of a profile (math
  prelude, enums as `type X = number` and tables, `declare extern type ... with` for classes with `read`
  fields, signals and methods, constructor and static tables); the test parses it with Luau's parser.
- Conformance: new case `math_values` (16 cases; `native` passes 15 and skips `context_limits`). The Luau
  runtime passes all 16 (scripts in `tests/conformance/luau`), plus Luau tests (bytecode, memory and time
  quotas, call depth, isolation between scripts, values, math API, error lines, definitions).
- Validated (P1): MSVC `cl` Release static and shared, clang++ Release, clang-cl RelWithDebInfo with
  AddressSanitizer and UBSan; warnings as errors. Under clang-cl ASan, Luau's `ldo.cpp` (its exception
  boundary) is built without ASan: instrumented, its catch block faults on Windows x64.
- Validated again after the math values, `maxCallDepth` and definitions: clang++ Release, MSVC `cl` Release
  static and shared, clang-cl RelWithDebInfo with ASan and UBSan, and a build with `CYBRYD_WITH_LUAU=OFF`.
- Not done in P1: Luau CodeGen (native code) and Analysis (type checking of scripts against the
  definitions) options; Linux and Android builds (not run on this machine).

Phase P2 (AngelScript), 2026-12-04. Bundles AngelScript 2.39.0 (zlib).

- Added: `CyBryd::AngelScript` (`CYBRYD_WITH_ANGELSCRIPT`, ON by default) with `createAngelScriptRuntime()`, whose
  `compiler()` builds bytecode, and `CyBryd::AngelScriptEngine` (AngelScript and its `std::string` and `array<T>`
  add-ons built from `third_party/angelscript` with `AS_MAX_PORTABILITY`: generic calling convention only, no
  per-CPU assembly, one build for every compiler and CPU).
- Runtime: one engine per execution context, with the profile's API registered at its creation (so a script that
  uses a type or member its profile hides fails to compile, with a line diagnostic); one module per script.
  Classes as reference types over `ObjectHandle` (one proxy per object: `is` compares identity), fields as
  `get_`/`set_` properties, statics and functions in a namespace named after their type (`Math::add`), base
  members repeated on derived types with implicit upcasts and explicit `cast<Derived>`, callables as funcdefs
  (`fn_int_int@`), signals as `Signal_<params>` objects (`c.changed.connect(fn)`), enums as AngelScript enums,
  `cysokl::Name` as `string`. Hot reload builds the new module before it drops the old one; source or bytecode
  (`allowBytecode` option).
- Math values as POD value types: `Vec2`, `Vec3`, `Vec4`, `Quat` (`Quat::identity()`,
  `Quat::fromAxisAngle`) and `DVec3` (f64, `DVec3::fromVec3`, `toVec3`), with constructors, components,
  operators and the same methods as in Luau.
- Limits: time and instruction quotas and `maxCallDepth` checked in the line callback; a quota aborts the script
  (`try`/`catch` cannot swallow it) with `Timeout`, a too deep call stack fails with `Overflow`; script
  exceptions reach the debug hook as diagnostics with their line. `maxMemoryBytes` is not enforced (AngelScript
  has no per-engine allocator; the runtime does not report `MemoryQuotas`).
- Compiler (the runtime's `compiler()`, as it needs the context engines): source to AngelScript bytecode against
  the API of a given execution context, so bytecode built for one profile is refused by an engine of another
  profile.
- Declarations: `cybryd::angelscript::generateDeclarations(surface)` writes the `as.predefined` file of a profile
  (math types, enums, funcdefs, signal types, classes, namespaces) for editors and language servers.
- Conformance: the harness accepts one script per visibility probe (`visibility.<probe>`), for languages that
  check names at compile time. The AngelScript runtime passes all 16 cases (scripts in
  `tests/conformance/angelscript`), plus AngelScript tests (bytecode across profiles, bytecode refused, time
  quota, call depth, isolation, values and identity, math API, declarations). `cybryd_conformance_multi` links
  Luau and AngelScript in one binary and one host: both pass the suite, and scripts of both languages use one
  C++ object.
- Fixed (Luau too): a signal connection keeps its object handle alive until it is disconnected, so a connection
  made by a script is always found and removed when the script is unloaded.
- Validated (P2): clang++ Release, MSVC `cl` Release static and shared, clang-cl RelWithDebInfo with ASan and
  UBSan, builds with `CYBRYD_WITH_LUAU=OFF` and with `CYBRYD_WITH_ANGELSCRIPT=OFF`; warnings as errors on
  CyBryd's sources. AngelScript keeps 64-bit values and pointers 4-byte aligned in its bytecode and stack: the
  engine is built without UBSan's alignment check, and CyBryd reads and writes values there with `memcpy`.
- Not done in P2: a C++ callable cannot become an AngelScript function (`NotSupported`); the API of an engine is
  registered once, so a C++ module reloaded later does not add members to existing contexts; Linux and Android
  builds (not run on this machine).

Phase P3 (Codegen), 2026-12-04.

- Added: code generation targets (`cybryd/core/Codegen.h`): `ICodegenTarget`, `CodegenOptions` (name, libraries,
  `NativeBindingMap`), `CodegenOutput`. Targets come from the runtimes (`IBrydRuntime::codegen()`:
  `luau.definitions` writes `<profile>.d.luau`, `angelscript.declarations` writes `as.predefined`) or are
  registered on the host (`BrydHost::registerCodegenTarget`); `BrydHost::codegenTargets()`, `findCodegenTarget()`
  and `generate(target, profile, options)` run them.
- Added: static bindings (`cybryd/core/StaticBinding.h`). One ABI for every language: a generated function reads
  its arguments from `StaticValue`s and writes its result to one; `StaticBinding` describes it (declaring type,
  member, kinds, default values, signature). `BrydHost::staticBindings()` holds them; `ApiSurface::build` attaches
  each binding whose signature still matches the reflection (`ExposedMethod::fast`, `ExposedField::fastGet` /
  `fastSet`) and lists the others in `staticMismatches()`. `Binder::callFast` / `getFast` / `setFast` call them
  with the same object checks as the dynamic path. Supported types: bool, integers, f32, f64, enums, Vec2f, Vec3f,
  Vec4f, Quatf, DVec3; other members (objects, strings, Name, callables, signals) stay dynamic.
- Runtimes: Luau takes a static binding when every argument has the simple form (a boolean, an integral number in
  range, a number, a vector or math userdata) and falls back to the dynamic path otherwise, so scripts get the same
  results and the same errors; AngelScript arguments are already typed exactly, so a bound member always takes it.
- Added: `CyBryd::Codegen` with the `cpp.static` target (one `.h` and one `.cpp` per run, `<name>_register(host)`,
  notes for what stays dynamic) and `codegen::writeFiles` (an unchanged file is not rewritten).
- Added: `cybrydc` (`CyBryd::Cybrydc`, `cybryd/cybrydc/Cybrydc.h`): `info`, `codegen`, `compile`, `check`; a
  project builds its own with its reflection (`cybrydc::main(argc, argv, configure)`); the stock `cybrydc` has the
  runtimes only (`CYBRYD_BUILD_TOOLS`, ON). `cybryd::registerEnabledRuntimes(host)` in `cybryd/CyBryd.h`.
- Added: CMake `cybryd_add_static_bindings(<target> GENERATOR ... PROFILE ... [LIBRARIES ...])`, installed with the
  package: runs the project's cybrydc at build time and compiles the result into the target (on Windows the
  generator gets the folders of its DLLs on PATH). It replaces the planned `CYBRYD_STATIC_BINDINGS` option: static
  bindings are chosen per target and per library.
- Tests: `cybryd_codegen_tests` (targets, cpp.static output and notes, library filter, signatures, registry checks,
  stale bindings, cybrydc commands and exit codes); `cybryd_static_tests` with bindings generated at build time by
  `cybrydc_conformance`: 25 bindings, all matching; the conformance suite passes with them in Luau and AngelScript;
  the same results and errors with and without them (including fractional, out-of-range, wrong-type, missing and
  extra arguments, read-only fields, null objects); a hand-made binding proves the runtimes take the path.
- Measured gain (Release, clang++, ns per call from a script loop, dynamic -> static): Luau method 86 -> 61
  (1.4x), static function 68 -> 41 (1.65x), field 66 -> 53 (1.2x), Vec3 method 74 -> 59 (1.25x); AngelScript
  method 334 -> 280 (1.2x), static function 301 -> 261 (1.15x), field 290 -> 277 (1.04x), Vec3 method 869 -> 357
  (2.4x). The rest of a call (member lookup by name, object resolution, and for AngelScript its generic calling
  convention) is shared by both paths and now dominates.
- Fixed: under clang-cl UBSan, the AngelScript engine is also built without the signed-integer-overflow and shift
  checks: its VM computes script integer arithmetic with C++ signed operations, and a script `int` may wrap.
- Validated (P3): clang++ Release, MSVC `cl` Release static and shared, clang-cl RelWithDebInfo with ASan and
  UBSan, builds without Luau, without AngelScript and without both; warnings as errors.
- Not done in P3: member lookup is still by name on each call (the next gain); cross-compiled builds need a
  host-built cybrydc passed as GENERATOR (not exercised here); Linux and Android builds (not run on this machine).

Phase P4 (Wasm), 2026-12-04. Bundles WAMR 2.4.6 (Apache-2.0 with LLVM exception), Wasm3 0.9.0 (MIT) and the
Wasmtime 51.0.0 C API (Apache-2.0 with LLVM exception, prebuilt Windows x64 DLL).

- Added: the `wasm` runtime (`CyBryd::Wasm`, `cybryd/wasm/WasmRuntime.h`, `CYBRYD_WITH_WASM`): one runtime, the
  engine picked by name (`WasmRuntimeOptions::engine`: `wamr`, `wasm3`, `wasmtime`; default the first of the build
  in that order), `availableEngines()`. Engines sit behind a private `IWasmEngine` (compile, instantiate, call,
  memory, limits) and are each optional (`CYBRYD_WASM_WAMR` ON, `CYBRYD_WASM_WASM3` ON, `CYBRYD_WASM_WASMTIME`
  OFF). `registerEnabledRuntimes` registers it.
- Added: the CyBryd Wasm ABI v1: import module `cybryd` (18 functions: member lookup by name once, then `u32`
  references; `invoke`, `get`, `set`, `construct`, `release`, `connect`, `disconnect`, `arg_count`, `arg`,
  `return_value`, `string_take`, `log`, `fail`), 32-byte `cy_value` in linear memory, objects as `u64` handles of
  the object table; the module exports `cy_abi_version` (checked at load, `VersionMismatch`) and `cy_dispatch`
  (signal and callable callbacks). An export takes at least its declared parameters; extra arguments are read
  with `cybryd.arg` (strings, for example). Imports outside the ABI are refused at load (`wasm:link`).
- Added: guest SDKs: `guest/c` (`cybryd.h`, `cybryd.c`, freestanding, clang `--target=wasm32`) and the Rust crate
  `guest/rust/cybryd` (`no_std`, `wasm32-unknown-unknown`, optional `panic-handler` feature).
- Added: the codegen target `wasm.guest` (`guestBindingsTarget()`): typed C header and Rust module for a profile
  (math types, enums as constants, exposed types as objects, strings as parameters; other members skipped with a
  note), member references cached in the guest.
- Limits: instruction budget on the three engines (WAMR instruction counter, Wasm3 yield hook at calls and loops,
  Wasmtime fuel), linear memory ceiling on the three, the deadline checked inside guest code on Wasm3 only (at
  host calls on WAMR and Wasmtime). Budget and deadline give `Timeout`; traps give `wasm:trap` diagnostics.
- Third-party patches (recorded in each `third_party/<engine>/CYBRYD.md`): WAMR's fast interpreter counts
  instructions in its `switch` dispatch too (clang on Windows), and is built without its Wasm C API (the one call
  left is renamed to a stub so it never binds to Wasmtime's); Wasm3 yields at loop back-edges
  (`d_m3CyBrydLoopYield`).
- Tests: `cybryd_wasm_tests`: the conformance suite (16 C modules built at test time with clang `--target=wasm32`)
  on each engine of the build; the P4 acceptance, a C module and a Rust module calling `cy.math` (vectors,
  quaternions, DVec3, enums, an exposed type with fields and methods) through generated bindings, with the same
  results as native calls; generated bindings compiled with `-Werror` / `-D warnings`; loader errors (bad ABI
  version, foreign import, garbage, truncated module); traps, `cybryd.fail`, logs and string arguments; memory
  ceiling; instruction budget; a failed hot reload keeping the old version; the validator; a benchmark.
- Measured (Windows x64, `Wasm_Benchmark`, clang++ Release, no limits): guest loop (xorshift, ns per iteration)
  WAMR 18, Wasm3 13, Wasmtime 1.1; host call from the guest to a reflected method (`invoke` with two `cy_value`s,
  ns per call) WAMR 120, Wasm3 110, Wasmtime 135. With MSVC `cl`: loop 23 / 7 / 1.1, call 235 / 175 / 215. A host
  call is dominated by CyBryd's shared path (object resolution, Variant conversion, reflected invoke), not by the
  engine. WAMR's interpreter is not faster than Wasm3's here (it counts instructions on every one); its AOT mode,
  not built in P4, is where it should gain.
- Changed: the test harness runs only the tests whose name contains `CYBRYD_TEST_FILTER` when it is set, and
  writes unbuffered with the name of each test, so a crash shows which test was running.
- Fixed: under AddressSanitizer, Wasmtime is configured without signals-based traps (explicit bounds checks):
  ASan's exception handler ended the process on the guard-page faults Wasmtime uses as traps.
- Validated (P4): clang++ Release (three engines, then each engine alone, then without Wasm), MSVC `cl` Release
  static and shared, clang-cl RelWithDebInfo with ASan and UBSan; warnings as errors.
- Not done in P4: Linux and Android builds (not run on this machine; the Wasmtime Linux library is not vendored);
  WAMR AOT (`wamrc`); `maxCallDepth` (the engine stack traps instead); the deadline inside guest code on WAMR and
  Wasmtime; Zig and AssemblyScript SDKs.

Phase P5 (Plugins and mods), 2026-12-04.

- Added: per-mod execution contexts: `BrydHost::createContext(profile)` / `releaseContext` give a new context under
  a named profile's API and limits; the Luau, AngelScript and Wasm runtimes keep one VM, engine or set of
  instances per context, so each such context gets its own, closed once released and empty.
- Added: the plugin C ABI v1 (`cybryd/c_api/cybryd_plugin.h`): `cybryd_plugin_query` returns a
  `cybryd_plugin_desc_t` (size, ABI version, runtime name, version, extensions, capabilities, SPDX license, CyBryd
  version, CySigyr ABI configuration, toolchain fingerprint and its text, `create_runtime` / `destroy_runtime`).
  `cybryd/core/Plugin.h`: `checkPlugin`, `loadPlugin` (LoadLibraryEx / dlopen), `probePlugin`,
  `registerStaticPlugin`, and `CYBRYD_DEFINE_RUNTIME_PLUGIN` for plugin authors. Checks in order: descriptor size,
  ABI version, CyBryd major.minor, CySigyr ABI configuration (epoch, editor, script, serialization), toolchain
  fingerprint (compiler, C++ ABI, standard library, C runtime, architecture, ASan, static or shared CyBryd), then
  name, functions and extensions; a refusal names both sides ("toolchain: plugin X, host Y") and unloads the
  library. The library stays loaded while its runtime lives.
- Added: in shared builds, each runtime also as a plugin module (`cybryd_luau_plugin`,
  `cybryd_angelscript_plugin`, `cybryd_wasm_plugin`), installed in `<libdir>/cybryd/plugins`. Option
  `CYBRYD_PLUGINS` (ON): with OFF, dynamic loading returns `NotSupported` and static plugins still work.
- Added: mods (`cybryd/core/Mod.h`): the `mod.cybryd.json` manifest (strict JSON: duplicate members, unknown
  members, invalid UTF-8 refused; id, version, CyBryd range, dependencies, runtimes, API libraries with semver
  ranges, requested profile, entry points, `files` globs), mods on disk (`modDirectory`) or embedded
  (`modMemory`), `ModPolicy` (default profile, grantable profiles, refusal or reduced profile for the others, file
  count and size limits) and `ModLoader`: checks, dependency order (cycles refused), one context per mod under its
  granted profile, entry points loaded in order with their export called, unload dependents first. A failing mod
  is unloaded entirely and its dependents refused; the others load. Luau and AngelScript entry points must be
  source (bytecode from a mod is refused), Wasm is validated by its engine, native code is refused
  (`PermissionDenied`; `NotSupported` when `CYBRYD_ALLOW_NATIVE_MODS` and the policy allow it, as native mods are
  not implemented).
- Added: `cybrydc mod check [--default-profile P] [--grant P]... [--fallback] [--plugin LIB]... DIR...` (the
  loader's checks and compilation without loading; one line per mod, issues as `origin/file: error: message`,
  the load order; exit 1 when a mod is refused) and `cybrydc plugin check LIB`.
- Tests: `cybryd_plugin_tests`: fingerprints, a compatible plugin loaded, used and unloaded, eleven incompatible
  or broken plugins each refused with its status and message (ABI, CyBryd version, CySigyr configuration,
  toolchain, short descriptor, no name, null descriptor, no query symbol, name mismatch, failing factory, not a
  library, missing file), static plugins; in shared builds the conformance suite through the Luau and AngelScript
  plugins and a Wasm module through the Wasm plugin. `cybryd_mod_tests`: manifest parsing and refusals, paths and
  globs, dependency order, a separate context per mod, a memory quota per mod (a mod that fills its quota does
  not take another's), refusals (runtime, library, versions, profiles, dependencies, cycles, files, bytecode,
  native code), reduced profile, failed load refusing dependents, an AngelScript mod, two Wasm mods with separate
  instances, mods on disk and `cybrydc mod check`.
- Plugins are loaded from their own folder, then the application's (not from `PATH`): in the build tree the
  prebuilt Wasmtime DLL is copied beside `cybryd_wasm_plugin`. Windows load errors are reported in UTF-8, and a
  missing dependency of an existing plugin is named as such.
- Validated (P5): clang++ Release (three Wasm engines, then each alone, then without Wasm, without Luau, and with
  `CYBRYD_PLUGINS=OFF`), MSVC `cl` Release static and shared (the conformance suite through the Luau and
  AngelScript plugins, a Wasm module through the Wasm plugin), clang-cl RelWithDebInfo with ASan and UBSan; warnings
  as errors.
- Not done in P5: native mods (refused with `NotSupported`); mod signing; the final manifest content (§ 15.2 of the
  plan); calls between mods (signals only); hot reload of mods; Linux and Android builds (not run on this
  machine).

Phase P6 (Nodal), 2026-12-04.

- Added: `CyBryd::Graph` (`CYBRYD_WITH_GRAPH`, now ON by default) and the `nodal` runtime, registered by
  `registerEnabledRuntimes()`. `cybryd/graph/Graph.h`: the graph model and its JSON format (`cybryd.graph`,
  version 1, `.cygraph`; strict members, `ui` allowed everywhere for the editor; a newer version is refused with
  `VersionMismatch`, older ones go through a migration hook), `Graph::parse`, `check(graph, surface)` and
  `transpileToLuau`. A graph is a set of functions (exported or not) and variables; each function is a node graph
  with one entry, exec links and data links. Node kinds: entry, return, const, var.get / var.set, branch, while,
  for, op (arithmetic, comparisons, lazy and / or, not, concat), call, get, set, new, function (a function value),
  connect, make / component (Vec2 to DVec3), enum, fail.
- Checks, at every load and in `check()`: format, unique node ids, pins and links (an exec output feeds one node,
  one source per data input, required inputs given, method defaults), exec and data cycles (loops are while / for
  nodes), pin types, and the profile (types, members, signals, enums, read-only fields, constructibility). Every
  issue names its function and node (`GraphIssue`, codes `nodal:*`); one unresolved node does not cascade into link
  errors.
- Semantics shared by both modes (Luau values: nil, boolean, one f64 number type, string, math values, objects,
  functions; only nil and false are false): pure nodes are evaluated on demand, depth first in pin order, at most
  once per running exec node; and / or are lazy; runtime type errors fail at their node.
- Interpreter: runs graphs node by node; instruction quota (nodes run or evaluated), time quota, `maxCallDepth`
  (graph activations, `Overflow`), per execution context; node breakpoints with Continue, StepOver / StepInto,
  StepOut and Abort (`Cancelled`). Objects held through the object table, callables of graph functions tracked and
  invalidated on unload or reload, signal connections released with the script.
- Transpiled execution: the graph is converted to Luau (one `do` block per exec node, a helper per merge point) and
  run by a private Luau runtime; a source map links each generated line to its node, so errors in transpiled code
  name the node, the graph's path and the `nodal` runtime like the interpreter's.
- Live coding: hot reload of a running graph keeps its variables by name, without restart; with
  `liveEditInterprets` (default) a transpiled graph runs interpreted after a live edit, until
  `INodalRuntime::setExecution` sends it back (variables kept across mode switches). `LiveEditPolicy::ProfileRight`
  restricts live edits to contexts whose profile has `ProfileRights::LiveEditing` (`PermissionDenied` otherwise).
  A graph may choose its mode (`"execution"`); the runtime option gives the default.
- Palette: `buildPalette(surface)` lists the nodes a profile offers (built-in nodes, then per type: new, call, get,
  set, connect, enum values; pure methods as pure nodes; `EditorMeta` category, display name and tooltip), as JSON
  through the codegen target `graph.palette` (`cybrydc codegen graph.palette`).
- Compiler: `host.compile("nodal", ...)` checks a graph against a profile and returns the Luau with its source map,
  or diagnostics with node ids (`cybrydc compile --runtime nodal`).
- `LuauRuntimeOptions::runtimeName` names a Luau runtime in its diagnostics (used by the private runtime of
  transpiled graphs).
- Tests: `cybryd_graph_tests`: the conformance suite (16 cases, graphs in `tests/conformance/nodal`, one graph per
  visibility probe) interpreted and transpiled; parse and check issues with their node; the palette per profile;
  the transpiler and its source map; 31 calls (loops, branches, merges, lazy logic, floored modulo, division by
  zero, string comparisons, type errors) giving the same values and errors in both modes; runtime errors naming
  their node in both modes; live edits keeping variables, mode switches, the ProfileRight policy; breakpoints and
  stepping; the compiler. Without Luau, transpiled execution is refused with `NotSupported`.
- Validated (P6): clang++ Release (three Wasm engines, then each alone, without Wasm, without Luau, without
  AngelScript and plugins, without the graph module), MSVC `cl` Release static and shared, clang-cl RelWithDebInfo
  with ASan and UBSan; warnings as errors.
- Not done in P6: graph families and their schemas (behaviour trees, dialogues, state machines, plan section 7.3);
  a node calling another function of the graph directly (sub-graphs run through function values and C++
  callables); latent nodes (delay, async); values shown on links while running; transpiling to AngelScript or Wasm;
  breakpoints in transpiled graphs (they run without stopping); memory quotas in the interpreter; Linux and Android
  builds (not run on this machine).

Phase P7 (Debug and Trace), 2026-12-04.

- Added: `cybryd::DebugAdapter` (SDK, `cybryd/sdk/DebugAdapter.h`): the debugging logic runtimes share. Line and
  node breakpoints (`setSourceBreakpoints`, DAP semantics: replaced per script, a status per breakpoint; one set
  before its script loads stays and binds at load), stepping over, into and out by call depth, pause requests,
  exception breaks, both stop models of CySigyr (blocking `onBreakpoint`, or asynchronous `onStopped`: the thread
  parks in a `ScriptDebugGate` until `debugResume` from any thread, while the rest of the application runs), the
  frames of a stop and the variable references handed to a debugger. Conditions, hit counts and log points are
  refused (unverified, with a message).
- Luau, AngelScript and `nodal` implement the asynchronous model (`AsyncDebugging`, `Pause`, `Variables`,
  `Evaluate`; `ExceptionBreakpoints` for AngelScript and `nodal`): `debugThreads`, `stackTrace`, `scopes`,
  `variables` and `evaluate` (names and fields, `player.stats.hp`: no code runs) run on the stopped thread.
  - Luau: single stepping armed only while breakpoints, a step or a pause are pending, pauses also at
    interrupts (a loop that never returns); scopes Locals, Upvalues, Globals; tables expandable. Source loaded
    while an asynchronous debugger is attached is compiled for it (debug level 2, optimization level 0: no local
    folded into a constant). Exceptions are not stopped on (Luau reports them after unwinding).
  - AngelScript: through its line callback; scopes Locals (with `this`) and Globals; script objects and arrays
    expandable, enums by name; script exceptions stop where they are raised, stack intact (`Uncaught` honours
    try / catch).
  - `nodal`: node breakpoints by node id; scopes Inputs, Node outputs, Graph variables; a failing node stops in
    exception mode.
  - Time spent stopped is not charged to the script's time budget. Abort fails the call with `Cancelled`.
- Added: `CyBryd::Debug` (`CYBRYD_WITH_DEBUG`, off by default): `cybryd::debug::DapServer`, a Debug Adapter
  Protocol server over the runtimes of a `BrydHost` (installed as its debug hook for a session; the previous hook
  gets the diagnostics and comes back after). Requests: initialize, launch, attach, setBreakpoints,
  setExceptionBreakpoints (`uncaught`, `all`), configurationDone, threads, stackTrace, scopes, variables,
  evaluate, continue, next, stepIn, stepOut, pause, disconnect, and `cybryd/setNodeBreakpoints` for graphs.
  Events: initialized, stopped, continued, thread, breakpoint, output (diagnostics), terminated, exited. Ids of
  the runtimes mapped to DAP integers; a source root maps editor files to virtual paths. Thread 1 stands for every
  script thread. Disconnecting clears the session's breakpoints and releases stopped threads. Transports
  (`cybryd/debug/DapTransport.h`): in-process streams, loopback TCP (`DapListener`, 127.0.0.1 only, `connectTcp`)
  and stdio; Content-Length framing with a 16 MiB bound.
- `cybrydc debug --profile P [--port N | --stdio] [--source-root DIR]`: a DAP adapter that loads the launched
  `program` once the client is configured, calls `entry`, reports its result and ends the session.
- Added: a VS Code extension (`tools/vscode-cybryd`, no build step): launch through `cybrydc debug --stdio`, attach
  to an application's `DapServer` port, node breakpoints for graphs.
- Added: tracing (`CYBRYD_TRACE`, off by default; `cmake/CyBrydTrace.cmake`): the shared CyInsightLib runtime from a
  parent target, an installed package or, with `CYBRYD_TRACE_FETCH`, FetchContent (v0.1.1). `cybryd/sdk/Trace.h`:
  a scope per call from C++ into a script (one site per script function: category = the runtime's name, file = the
  script, AngelScript with its declaration line), per load and reload; runtime statistics as metrics at each
  tick; diagnostics as logs. The `cy.insight` library 1.0 (`trace::installInsightLibrary`): `Insight.beginScope`,
  `endScope`, `counter`, `value`, `log` in every language; a scope a script leaves open closes with its call.
  Without `CYBRYD_TRACE` it all compiles to nothing and scripts using `cy.insight` run unchanged.
- Tests: `cybryd_debug_tests` (asynchronous stops in Luau, AngelScript and `nodal`: stacks, scopes, tables, script
  objects, arrays, evaluate, steps, pause, abort, exception stops; DAP framing; a DAP session over in-process
  streams and one over TCP with node breakpoints); `cybryd_trace_tests` (with `CYBRYD_TRACE`: a `.cytrace` captured
  and read back with `cyi::ReadTrace`). `cybrydc debug` checked end to end over TCP and stdio with a DAP client.
- Validated (P7): clang++ Release (with and without the debugger, with tracing; three Wasm engines, then each
  alone, without Wasm, without Luau, without AngelScript and plugins, without the graph module), MSVC `cl` Release
  static, and shared with and without tracing, clang-cl RelWithDebInfo with ASan and UBSan; warnings as errors.
- Not done in P7: conditional breakpoints, hit counts and log points; setting variables; evaluating expressions
  (only names and fields); breakpoints in transpiled graphs (source maps not applied to stops) and in Wasm modules;
  coroutine tracks in traces (`cyi::Track`); scopes per node or per inner script function (only calls from C++);
  attaching VS Code tested through a DAP client, not the VS Code UI; Linux and Android builds (not run here).

Phase P8 (C#), 2026-12-05. Hosts .NET (MIT) installed on the machine or deployed with the application; nothing of
.NET is vendored.

- Added: `CyBryd::CSharp` (`CYBRYD_WITH_CSHARP`, off by default; building needs the .NET 8 SDK or later, found as
  `dotnet` or `CYBRYD_DOTNET`) with `createCSharpRuntime()`, `managedRuntimeAvailable()` and
  `CSharpRuntimeOptions` (managed directory, .NET root, Roslyn and reference directories), and the `csharp` plugin.
  `cmake/CyBrydCSharp.cmake` builds two assemblies into `<build>/csharp` (installed in `<bindir>/csharp`):
  `CyBryd.dll` (net8.0, rolls forward to any later .NET: the scripts' API and the bridge the runtime hosts) and
  `CyBryd.Compiler.dll` (Roslyn, desktop and editor only).
- Desktop: CoreCLR started through `hostfxr` (found in the .NET installation: `DOTNET_ROOT`, then the default
  locations; no `nethost`), on the first C# load or compile, once per process. Android: the Mono runtime of the
  .NET 8 runtime pack (`Microsoft.NETCore.App.Runtime.Mono.android-<abi>`, from the SDK's Android workload, or
  `CYBRYD_CSHARP_MONO_PACK`), staged into `<build>/csharp/runtime` with its notices, loaded with `dlopen`, JIT,
  invariant globalization.
- Runtime: one collectible `AssemblyLoadContext` per script (hot reload and unload drop it); exports are the public
  static methods of the script's public types (`[CyExport("name")]` renames, `[CyHidden]` hides a method or a
  type; duplicate names refuse the script); arguments convert to the parameter types (integers, floating point,
  bool, string, `CyObject`, `Vec2`/`Vec3`/`Vec4`/`Quat`/`DVec3`, enums, delegates, `Value`), missing trailing
  arguments take their defaults. The C++/C# boundary is two tables of function pointers (`HostApi`, and the
  bridge's `[UnmanagedCallersOnly]` `ManagedApi`) over 32-byte blittable values (the Wasm ABI's encoding).
  Exceptions reach the host as diagnostics with their line (`csharp:exception`, `csharp:runtime` with the error
  code of a `CyException`, `csharp:fail` for `Cy.Fail`, `csharp:log` for `Cy.Log`). Contexts and profiles apply
  as for every runtime; `ScriptLimits::maxExecutionTimeUs` is checked at each call into C++; no instruction or
  memory quotas (C# scripts are trusted code).
- Scripts' API (`CyBryd.dll`, namespace `CyBryd`): `Cy.Type`, `Method`, `Field`, `Signal`, `EnumValue`, `Call`,
  `CallStatic`, `Get`, `Set`, `Construct`, `Release`, `Connect`, `Disconnect`, `Log`, `Fail`. Delegates handed to
  C++ (callables, signal listeners) are invalidated when their script is unloaded or reloaded.
- Compiler: C# sources to assemblies with the Roslyn of the newest installed SDK that the running .NET can load,
  against the .NET 8 reference pack (else the runtime's assemblies), in process, with line diagnostics
  (`csharp:CSxxxx`, invariant-culture messages) and an embedded PDB. Text sources load in the editor; devices load
  assemblies (`cybrydc compile --runtime csharp`); a payload starting with `MZ` is an assembly whatever its name.
- Codegen: `cs.guest` (`cybrydc codegen cs.guest`), one `<name>.cs` per profile: typed C# bindings over the dynamic
  API (enums, a struct per class with fields as properties, methods, constructors, signals as `Connect<Signal>` /
  `Disconnect<Signal>`, static classes for free functions), member references resolved once.
- Debugging: attach a .NET debugger (Visual Studio, VS Code C# extension, Rider); no `IScriptDebugHook` breakpoints.
- Tests: `cybryd_csharp_tests` (desktop: conformance from sources, 15 passed and `context_limits` skipped, no
  instruction quotas; precompiled assemblies; exceptions, messages and strings; hot reload and unload; guest
  bindings compiled and run; a benchmark), `cybryd_csharp_assembly_tests` (the conformance suite from assemblies
  compiled at build time by `cybrydc`, the build machine's when cross-compiling) and `cybryd_example_csharp`
  (`examples/csharp`: a C# script driving a C++ object and its signal). `scripts/build_android.py` copies
  `csharp/` and `csharp_scripts/` to the device.
- Measured (desktop, clang++ Release, .NET 9 CoreCLR): a C# loop 1.8 ns per iteration, a call from C# into C++
  about 220 ns, a call from C++ into C# about 310 ns.
- Validated (P8): clang++ Release (C# alone; with Wasm, the graph module and the debugger), MSVC `cl` Release static
  and shared, clang-cl RelWithDebInfo with ASan and UBSan (CoreCLR in an instrumented process), the default
  options without C# (unchanged); warnings as errors; .NET SDKs 6, 8 and 9 installed, CoreCLR 9.0.10 at run time.
  Android: NDK 27.2, arm64-v8a, API 28, Mono 8.0.21, on a Meta Quest 3 (Android 14): 15/15 with C#, Wasm and the
  graph module (C# conformance 15 passed, `context_limits` skipped; the example returns 55).
  Linux (WSL Ubuntu 24.04, x86_64, .NET SDK 8.0.134 and CoreCLR 8.0.34 from Ubuntu's packages): GCC 13 and Clang 18,
  with Wasm, the graph module and the debugger, 16/16 (C# loop 1.9 ns per iteration, C# to C++ about 330 ns, C++
  to C# about 550 ns).
- Not done in P8: NativeAOT on Android (Mono only); C# with tracing; callables created while a script's module
  initializer runs (they cannot be called back); `Cy.Construct` with constructor arguments; benchmarks on the device
  (the benchmark is a desktop test).

Phase P9 (LuaJIT), 2026-12-05. Bundles LuaJIT 2.1.1795877850 (MIT).

- Added: `CyBryd::LuaJIT` (`CYBRYD_WITH_LUAJIT`, off by default; x64 and arm64) with `createLuaJitRuntime()`,
  `createLuaJitCompiler()`, `luaJitVersion()` and `LuaJitRuntimeOptions` (bytecode, JIT, JIT under budgets, hook
  interval), and the `luajit` plugin (`.lua`). `cmake/CyBrydLuaJIT.cmake` builds LuaJIT from `third_party/luajit`
  as its Makefile does: the target is probed with the target compiler, minilua, DynASM and buildvm are built for
  the build machine (`cmake/luajit-host`, also when cross-compiling; `CYBRYD_LUAJIT_HOST_C_COMPILER`), then the VM
  and the amalgamated engine (`CyBryd::LuaJITEngine`, GC64).
- Runtime: one VM per execution context; one environment per script with its own copies of the library tables;
  exports are the returned table or the script's globals; the profile's types, enums, objects, methods, fields and
  signals as in Luau (`Counter.new()`, `c:add(5)`, `c.changed:connect(fn)`), the same object always the same
  userdata, static bindings used when the arguments allow. Math values are userdata (`Vec2`, `Vec3`, `Vec4`,
  `Quat`, `DVec3`) with operators and methods. Errors carry the script's line (`luajit:runtime`, `luajit:syntax`,
  `luajit:memory`).
- Sandbox: base functions without `load`, `loadstring`, `loadfile`, `dofile`, `require`, `module`, `getfenv`,
  `setfenv`, `newproxy`; `string` without `dump`, `table`, `math`, `bit`, `coroutine`, `os.clock`/`time`/`date`/
  `difftime`, `collectgarbage("count")`; no `debug`, `jit` or `package`; locked metatables (strings, CyBryd
  values). `io` and the rest of `os` only with `ScriptLimits::allowFileIo`; `ffi` only with `allowNativeFfi`.
- Limits: a context with an instruction, time or call depth budget runs in the interpreter with a count hook (every
  1000 instructions by default), so the budgets hold to within the hook's interval; a context without one runs
  compiled code. Memory quotas are exact, on top of LuaJIT's own allocator (mmap-based: GC64 needs 47-bit
  addresses, which `malloc` does not give everywhere, Android's tagged heap pointers for one; the JIT's machine code
  excluded); after a memory error the VM runs a full collection. A time budget cannot be swallowed by `pcall`.
- Compiler: Lua source to LuaJIT bytecode (with or without line information), in process. Bytecode loads only
  where `LuaJitRuntimeOptions::allowBytecode` (on by default) and never from mods: LuaJIT does not verify it.
- Unwinding: SEH on Windows, DWARF (`LUAJIT_UNWIND_EXTERNAL`) on Linux, LuaJIT's internal unwinder on Android (the
  NDK's LLVM libunwind does not take LuaJIT's registration of JIT-compiled code). No Lua error crosses a C++ frame
  with live objects: C functions throw a C++ exception that becomes a Lua error once their frame is gone.
- Mods: `ModLoader` refuses a mod whose granted profile allows native FFI, file or network access
  (`ScriptLimits::allowNativeFfi`, `allowFileIo`, `allowNetwork`), whatever the policy.
- Coexistence: LuaJIT's API has C linkage and Luau's C++ linkage, and only the LuaJIT runtime's sources see
  LuaJIT's headers: both link into one static binary. `cybryd_conformance_luajit` registers every runtime of the
  build and runs the Luau and LuaJIT conformance suites side by side, plus one C++ object used from both.
- Tests: `cybryd_conformance_luajit` (conformance 16/16 from `tests/conformance/luajit`; bytecode with and without
  line information; memory, time, instruction and call depth quotas; the sandbox; FFI per profile; isolation
  between scripts; values and identity; math values; the JIT for unbudgeted contexts; a benchmark; Luau beside
  LuaJIT), the plugin's conformance in shared builds (`cybryd_plugin_tests`), and `Mod_NoNativeAccessInModProfiles`.
- Measured (desktop, clang++ Release): a numeric loop 1.1 ns per iteration compiled, 4.7 ns interpreted with the
  count hook; a call from Lua into C++ about 155 ns, from C++ into Lua about 150 ns. On a Meta Quest 3: 2.6 ns and
  16.6 ns per iteration; Lua into C++ about 420 ns, C++ into Lua about 450 ns.
- Validated (P9): Windows clang++ Release (LuaJIT alone; with C#, Wasm, the graph module and the debugger), MSVC
  `cl` Release static and shared (the `luajit` plugin passes the conformance suite), clang-cl RelWithDebInfo with
  ASan and UBSan, the default options without LuaJIT; Linux (WSL Ubuntu 24.04, x86_64) GCC 13 with C#, Wasm, the
  graph module and the debugger, Clang 18, Clang 18 with ASan and UBSan; Android: NDK 27.2, arm64-v8a, API 28, on a
  Meta Quest 3 (Android 14), 14/14 with LuaJIT, Wasm and the graph module (`cybryd_conformance_luajit` 18/18).
  Warnings as errors.
- Fixed: the C# benchmark (`cybryd_csharp_tests`) and example (`cybryd_example_csharp`) of P8 ran under
  `conf.full`'s 50 ms time budget per call, which a first call into C# (JIT compilation) or a loaded machine could
  exceed; each now runs under a profile of its own without a time budget.
- Not done in P9: LuaJIT debugging through `IScriptDebugHook` (no breakpoints; `debugger` capability not announced);
  tracing scopes from LuaJIT scripts; 32-bit targets.

Phase P10 (Python), 2026-12-05. Links the CPython 3.10+ installed on the machine (PSF license); nothing of CPython
is vendored.

- Added: `CyBryd::Python` (`CYBRYD_WITH_PYTHON`, off by default; editor and tools only) with `createPythonRuntime()`,
  `createPythonCompiler()`, `pythonStubsTarget()`, `pythonVersion()`, `PythonRuntimeOptions` (PYTHONHOME, folders
  put in front of `sys.path`, bytecode) and `python::editorProfile()` (the `Editor` profile of the plan: every
  library, `EditorApi` and `LiveEditing` rights, `ScriptLimits::unlimited()`), and the `python` plugin (`.py`).
  `cmake/CyBrydPython.cmake` finds CPython (`Python3` `Development.Embed`) and refuses to configure for Android and
  other device systems, and against a CySigyr built without editor metadata (a shipping build). On Windows the
  build copies `pythonXY.dll` beside the plugin and puts CPython's folder on the tests' `PATH`.
- Runtime: one CPython per process, started by the first load or compile and never finalized; a host process that
  already runs CPython (an editor embedding it) keeps its interpreter. The GIL is held only during calls from
  CyBryd. Each script is a module of its own (not in `sys.modules`): its exports are the callables at its top level.
  `import cyngine` gives the profile's API, resolved by name when used (`cyngine.Counter()`, `c.add(5)`,
  `c.value = 3`, `c.changed.connect(fn)`, `cyngine.Mode.Run`, keyword arguments by parameter name); anything
  outside the profile raises `cyngine.AccessError`. The same C++ object is always the same Python object; enums
  are `IntEnum` classes; math values are immutable tuples (`Vec2`, `Vec3`, `Vec4`, `DVec3`, `Quat`) with
  operators; C++ functions arrive as `cyngine.NativeFunction` and Python callables leave as `ScriptCallable`.
  Errors carry the script's line and traceback (`python:syntax`, `python:runtime`, `python:memory`). Hot reload
  checks the new source before replacing the module (a syntax error keeps the old version).
- Trust: no sandbox and no quotas (`ScriptLimits` are not enforced; a script loaded under a profile with limits
  gets one `python:limits` warning per context). `ModLoader` refuses the `python` runtime whatever the policy.
- Compiler: source to `.pyc` (CPython's format: magic number, marshal data), in process; loads only on the same
  CPython minor version (`python:bytecode` otherwise).
- Codegen: `python.stubs` writes `cyngine.pyi` (the profile's types, enums, methods, fields and signals, typed for
  editors and type checkers).
- Tests: `cybryd_conformance_python` (conformance 15/16 from `tests/conformance/python`, `context_limits` skipped:
  no quotas; `.pyc` round trip and bad magic; runtime errors and lines; keyword arguments; isolation between
  scripts; objects and enums; native functions; the standard library; the Editor profile; the API refused outside
  calls; hot reload; stubs; several hosts sharing one interpreter), `cybryd_example_python` (the P10 acceptance
  test: an editor exposes its asset database and build to the Editor profile; `examples/python/automation.py`
  imports a folder of exported files, tags, sizes and renames each asset in a post-import hook, starts a build and
  writes a JSON report with `json` and `pathlib`), the plugin's conformance in shared builds
  (`cybryd_plugin_tests`), and `Mod_NeverRunsPython`.
- Changed: `Mod_Refusals` uses `ruby` / `.rb` as its unknown runtime and extension (`.py` is now Python's).
- Sanitizers: CPython is never finalized, so LeakSanitizer reports its interpreter state at exit; the Python tests
  run with `tests/lsan_python.supp` (CPython's library and extension modules only) in Linux ASan builds.
- Validated (P10): Windows (CPython 3.12) clang++ Release, MSVC `cl` Release static and shared (the `python` plugin
  passes the conformance suite: 15 passed, 1 skipped), clang-cl RelWithDebInfo with ASan and UBSan, clang++ with
  Python, LuaJIT, C#, Wasm, the graph module and the debugger (19 tests), the default options without Python; Linux
  (WSL Ubuntu 24.04, x86_64, CPython 3.12) GCC 13 with Python, LuaJIT, C#, Wasm, the graph module and the debugger
  (19 tests), Clang 18, Clang 18 with ASan and UBSan. Warnings as errors.
- Not validated: Linux shared builds with Python (the official CyKive 0.5.0 Linux shared prefix is not
  position-independent, see above). Not done in P10: debugging Python scripts through `IScriptDebugHook` (attach a
  Python debugger such as debugpy instead; `debugger` capability not announced); tracing scopes from Python scripts.

Phase P11 (Interop), 2026-12-05.

- Added: `CyBryd::Interop` (`CYBRYD_WITH_INTEROP`, off by default), `include/cybryd/interop/Interop.h`:
  `Interop::create(host, InteropOptions)` (one per host; registers the `Interop` namespace, type
  `cybryd.interop.Interop`, and declares the library `cy.interop` 1.0), `publish(name, script, PublishOptions)`
  (the exports other scripts may call, all by default, and the profiles that may call them, every profile with the
  right by default), `unpublish`, `published`, `call(callerProfile, name, export, args)` for C++ acting for a
  profile, and `stats()`. Scripts call `Interop.find("inventory", "addItem")`, which returns a function (an error
  when refused), and `Interop.has(name, export)`.
- Rules: the caller's profile lists `cy.interop` and has `ProfileRights::Interop` (the default profile sees every
  library but has no such right); the target is published, with that export and that caller; only values and C++
  objects cross (the same object, as a handle of the target's runtime; an object keeps its owner and a dead one
  fails cleanly), never a function, as an argument or a result; calls are synchronous through
  `ScriptHost::invokeExport`, the target under its own context's limits; nested calls are bounded
  (`InteropOptions::maxDepth`, 16). Everything is checked again at each call: unpublishing a script, removing a
  profile or destroying the Interop stops the functions already handed out.
- Added: `cybryd/sdk/CallingScript.h`: `callingScript()` gives the script context calling into C++ on the current
  thread; `Binder::call` and `Binder::callFast` set it (`CallingScriptScope`) for every runtime. This is how
  `Interop.find` knows its caller's profile.
- Callers: Luau, LuaJIT and Python. Targets: every runtime. C#, AngelScript, Wasm and graphs are targets only (they
  take no function from C++, or AngelScript only typed ones: its contexts get an `angelscript:api` note that
  `Interop.find` is not exposed).
- Changed: `python::editorProfile()` has `ProfileRights::Interop`.
- Tests: `cybryd_interop_tests`: publication and C++ calls; Luau calling Luau with C++ and Luau-owned objects;
  refusals (no right, the default profile, no library, a profile that is not a caller, an unpublished or unknown
  export); functions refused both ways; nested calls and the depth limit; functions that follow the publication and
  the Interop's lifetime; the P11 acceptance test, Luau calling C# with object handles (a C++ object changed by C#,
  a Luau-owned object, a handle kept by C# that dies with its object, refusals outside the profile); Luau calling
  AngelScript; LuaJIT and Python calling Luau.
- Fixed: AngelScript exports with a parameter by reference (`const string &in`, `const Vec3 &in`) read a temporary
  already destroyed when called from C++ (AngelScript keeps a pointer to such an argument): the strings and math
  values given to a call now live until it returns. Found by Luau calling AngelScript through Interop; covered by
  `AngelScript_ValuesAndIdentity`.
- Validated (P11): Windows clang++ Release (Interop with every runtime: Luau, AngelScript, LuaJIT, C#, Python, Wasm,
  the graph module and the debugger, 20 tests), MSVC `cl` Release static (with C#) and shared (with C# and Python),
  clang-cl RelWithDebInfo with ASan and UBSan (with LuaJIT), the default options without Interop; Linux (WSL Ubuntu
  24.04, x86_64) GCC 13 with every runtime, Clang 18 with C#, Clang 18 with ASan and UBSan (with LuaJIT and Python);
  Android: NDK 27.2, arm64-v8a, API 28, on a Meta Quest 3 (Android 14), 17/17 with Interop, LuaJIT, C# (Mono), Wasm
  and the graph module (`cybryd_interop_tests` 9/9: Luau calls the C# assembly `cybrydc` compiled at build time from
  `tests/interop/Inventory.cs`, since devices load assemblies, not sources). Warnings as errors.
- Not done in P11: C#, AngelScript, Wasm and graphs as callers; asynchronous calls.
