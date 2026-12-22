// CyBryd - interop/Interop.h
// Direct calls between scripts, across runtimes (CyBryd::Interop, CYBRYD_WITH_INTEROP; docs/ExecutionPlan.md,
// section 10). Optional: scripts of different languages talk through CySigyr signals by default, with no coupling
// between their VMs. Interop adds synchronous calls to the exports of scripts the host publishes:
//
//     // C++: the host decides what may be called, and by whom.
//     auto interop = cybryd::interop::Interop::create(host).value();
//     interop->publish("inventory", inventoryScript, {.exports = {"addItem", "count"}, .callers = {"Gameplay"}});
//
//     -- Luau, in a profile that lists the library "cy.interop" and has ProfileRights::Interop:
//     local addItem = Interop.find("inventory", "addItem")   -- a function; an error when refused
//     addItem(player, 3)                                     -- runs the C# export Script.addItem(player, 3)
//     if Interop.has("inventory", "count") then ... end      -- false instead of an error
//
// What crosses
//   Only values (cysigyr::Variant: numbers, strings, math values, enums, boxed values) and C++ objects, which reach
//   the target as the object handles of its own runtime: the same C++ object, never a copy. Never an object of a VM
//   (a Lua table, a .NET object, a Wasm reference) and never a function: a call whose arguments or result hold a
//   function is refused (InvalidArgument), so the garbage collectors of two VMs never hold each other's objects.
//   An object keeps its owner: when the script that created it releases it, the other side's handle is dead
//   (InvalidState on use), never dangling.
//
// Who may call
//   - The caller's profile lists "cy.interop" (else `Interop` does not exist for it) and has ProfileRights::Interop
//     (else find raises PermissionDenied: the default profile sees every library but has no such right).
//   - The target is published, the export is one of its published exports, and the caller's profile is one of its
//     callers (an empty list: every profile with the right). PermissionDenied otherwise, the same error whether the
//     name or export exists or not.
//   Everything is checked again at each call: unpublishing a script, or removing a profile, stops the functions
//   already handed out (InvalidState / PermissionDenied). A function keeps the profile of the script that found it.
//
// Execution
//   The call runs on the caller's thread, synchronously, through ScriptHost::invokeExport: the target runs under its
//   own context's limits, and its errors come back to the caller as errors. Calls may nest (A calls B which calls A)
//   up to InteropOptions::maxDepth on a thread (Overflow beyond). Unloading a published script does not unpublish it:
//   calls then fail; unpublish it first.
//
// Callers: the runtimes whose scripts can hold and call a function returned by C++: Luau, LuaJIT and Python
// (`cyngine.Interop.find(...)`). Targets: every runtime (an export is all it takes). C#, AngelScript, Wasm and
// graphs are targets only for now: AngelScript's declarations need typed functions and `find` returns an untyped
// one (its contexts get an `angelscript:api` note), and the others do not take functions from C++.
//
// Threading: publish, unpublish and calls are thread-safe; a call waits for the script lock of the host
// (BrydHost::scriptMutex), like any call into a script. Destroy the Interop before the BrydHost.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydHost.h"
#include "cybryd/core/Config.h"

#include "cysigyr/script/ScriptHost.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

CYBRYD_DLL_CLASSES_BEGIN
namespace cybryd::interop {

inline constexpr std::string_view kLibraryName = "cy.interop";

struct InteropOptions {
    /// Interop calls nested on one thread (A calls B, which calls A...).
    u32 maxDepth = 16;
};

struct PublishOptions {
    /// The exports other scripts may call. Empty: every export of the script.
    std::vector<std::string> exports;
    /// The profiles whose scripts may call them. Empty: every profile with ProfileRights::Interop.
    std::vector<std::string> callers;
};

struct InteropStats {
    u64 calls = 0;   ///< calls that reached their target
    u64 refused = 0; ///< finds and calls refused (rights, publication, depth, functions)
};

class CYBRYD_INTEROP_API Interop {
public:
    /// Interop for `host`: registers the `Interop` namespace (type "cybryd.interop.Interop") and declares the
    /// library "cy.interop" 1.0, once. AlreadyExists when `host` already has one.
    [[nodiscard]] static Result<std::unique_ptr<Interop>> create(BrydHost& host, InteropOptions options = {});
    /// Unpublishes everything: the functions handed to scripts fail from then on (InvalidState).
    ~Interop();
    Interop(const Interop&) = delete;
    Interop& operator=(const Interop&) = delete;

    /// Makes the exports of `script` callable by other scripts under `name`. InvalidArgument for an empty name or
    /// an invalid handle, AlreadyExists when the name is taken.
    [[nodiscard]] Status publish(std::string name, cysigyr::HostScriptHandle script, PublishOptions options = {});
    /// Whether `name` was published.
    bool unpublish(std::string_view name);
    /// Published names, sorted.
    [[nodiscard]] std::vector<std::string> published() const;

    /// Calls `exportName` of the script published as `name` as a script of `callerProfile` would, with the same
    /// checks (tools, tests, C++ code acting for a profile).
    [[nodiscard]] Result<Variant> call(std::string_view callerProfile, std::string_view name, std::string_view exportName,
                                       std::span<const Variant> args);

    [[nodiscard]] InteropStats stats() const;

    struct State;

private:
    explicit Interop(std::shared_ptr<State> state) noexcept;
    std::shared_ptr<State> state_;
};

} // namespace cybryd::interop
CYBRYD_DLL_CLASSES_END
