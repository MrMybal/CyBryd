// CyBryd - interop/Interop.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/interop/Interop.h"

#include "cybryd/core/ApiProfile.h"
#include "cybryd/sdk/CallingScript.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <new>
#include <utility>

namespace cybryd::interop {

/// The `Interop` namespace scripts see. Its methods run through the thunks below (they report errors); the C++
/// functions are what a static binding would call.
struct InteropFns {
    static cysigyr::ScriptCallable find(std::string name, std::string exportName);
    static bool has(std::string name, std::string exportName);
};

} // namespace cybryd::interop

CYSIGYR_DECLARE_TYPE_NAME(cybryd::interop::InteropFns, "cybryd.interop.Interop");

namespace cybryd::interop {

struct Interop::State {
    BrydHost* host = nullptr;
    InteropOptions options;

    struct Entry {
        cysigyr::HostScriptHandle script{};
        PublishOptions options;
    };
    mutable std::mutex mutex;
    std::map<std::string, Entry, std::less<>> entries;
    bool closed = false;

    std::atomic<u64> calls{0};
    std::atomic<u64> refused{0};
};

namespace {

using State = Interop::State;

constexpr const char* kNotAllowed = "This script's profile does not allow interop calls (ProfileRights::Interop)";
constexpr const char* kNotPublished = "No such published script or export for this script's profile";
constexpr const char* kFunctions = "Functions do not cross interop calls (use signals)";

// --- Interops per host ----------------------------------------------------------------------------------------------

std::mutex gHostsMutex;
std::vector<std::pair<BrydHost*, std::weak_ptr<State>>> gHosts;

std::shared_ptr<State> stateOf(const BrydHost* host) {
    std::lock_guard lock(gHostsMutex);
    for (const auto& [h, state] : gHosts) {
        if (h == host) {
            return state.lock();
        }
    }
    return nullptr;
}

thread_local u32 tDepth = 0;

struct DepthGuard {
    DepthGuard() noexcept { ++tDepth; }
    ~DepthGuard() { --tDepth; }
    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
};

bool holdsFunction(std::span<const Variant> values) noexcept {
    return std::any_of(values.begin(), values.end(),
                       [](const Variant& v) { return v.kind() == cysigyr::VariantKind::Callable; });
}

bool listed(const std::vector<std::string>& list, std::string_view item) {
    return list.empty() || std::find(list.begin(), list.end(), item) != list.end();
}

Status refuse(State& state, ErrorCode code, const char* message) {
    state.refused.fetch_add(1, std::memory_order_relaxed);
    return Status(code, message);
}

/// The published script `name`, when a script of `caller` may call its `exportName`.
Result<cysigyr::HostScriptHandle> resolve(State& state, ScriptContextId caller, std::string_view name,
                                          std::string_view exportName) {
    const std::optional<ApiProfile> profile = state.host->profiles().find(caller);
    if (!profile.has_value() || !profile->has(ProfileRights::Interop)) {
        return refuse(state, ErrorCode::PermissionDenied, kNotAllowed);
    }
    std::lock_guard lock(state.mutex);
    if (state.closed) {
        return refuse(state, ErrorCode::InvalidState, "Interop was destroyed");
    }
    const auto it = state.entries.find(name);
    if (it == state.entries.end() || !listed(it->second.options.exports, exportName) ||
        !listed(it->second.options.callers, profile->desc.name)) {
        return refuse(state, ErrorCode::PermissionDenied, kNotPublished);
    }
    return it->second.script;
}

Result<Variant> invoke(State& state, ScriptContextId caller, std::string_view name, std::string_view exportName,
                       std::span<const Variant> args) {
    if (tDepth >= state.options.maxDepth) {
        return refuse(state, ErrorCode::Overflow, "Interop calls nested too deeply (InteropOptions::maxDepth)");
    }
    if (holdsFunction(args)) {
        return refuse(state, ErrorCode::InvalidArgument, kFunctions);
    }
    CY_TRY_ASSIGN(const cysigyr::HostScriptHandle script, resolve(state, caller, name, exportName));
    const DepthGuard depth;
    state.calls.fetch_add(1, std::memory_order_relaxed);
    Result<Variant> result =
        state.host->scriptHost().invokeExport(script, exportName, cysokl::Span<const Variant>(args.data(), args.size()));
    if (result.ok() && result.value().kind() == cysigyr::VariantKind::Callable) {
        return refuse(state, ErrorCode::InvalidArgument, kFunctions);
    }
    return result;
}

// --- The functions handed to scripts -------------------------------------------------------------------------------

struct FunctionTarget {
    std::weak_ptr<State> state;
    ScriptContextId caller = kDefaultContext;
    std::string name;
    std::string exportName;
    std::string description; ///< "interop inventory.addItem"
};

cysokl::Result<Variant> callTarget(void* target, cysokl::Span<const Variant> args) noexcept {
    const auto* t = static_cast<const FunctionTarget*>(target);
    const std::shared_ptr<State> state = t->state.lock();
    if (state == nullptr) {
        return Status(ErrorCode::InvalidState, "Interop was destroyed");
    }
    try {
        return invoke(*state, t->caller, t->name, t->exportName, std::span<const Variant>(args.data(), args.size()));
    } catch (const std::bad_alloc&) {
        return Status(ErrorCode::OutOfMemory, "Out of memory in an interop call");
    }
}

void destroyTarget(void* target) noexcept { delete static_cast<FunctionTarget*>(target); }

std::string_view describeTarget(const void* target) noexcept {
    return static_cast<const FunctionTarget*>(target)->description;
}

constexpr cysigyr::ScriptCallableOps kFunctionOps{&callTarget, &destroyTarget, &describeTarget};

/// What Interop.find does for the calling script.
Result<cysigyr::ScriptCallable> findFor(std::string_view name, std::string_view exportName) {
    const std::optional<CallingScript> calling = callingScript();
    if (!calling.has_value() || calling->host == nullptr) {
        return Status(ErrorCode::InvalidState, "Interop.find is only available to scripts");
    }
    const std::shared_ptr<State> state = stateOf(calling->host);
    if (state == nullptr) {
        return Status(ErrorCode::InvalidState, "This host has no Interop");
    }
    CY_TRY(resolve(*state, calling->context, name, exportName).status());
    auto target = std::make_unique<FunctionTarget>();
    target->state = state;
    target->caller = calling->context;
    target->name = std::string(name);
    target->exportName = std::string(exportName);
    target->description = "interop " + target->name + "." + target->exportName;
    return cysigyr::ScriptCallable::create(kFunctionOps, target.release()); // create destroys it on failure
}

Result<std::pair<std::string_view, std::string_view>> nameArgs(cysokl::Span<const Variant> args) {
    if (args.size() != 2) {
        return Status(ErrorCode::InvalidArgument, "Interop.find(name, export) takes two strings");
    }
    const std::optional<std::string_view> name = args[0].asStringView();
    const std::optional<std::string_view> exportName = args[1].asStringView();
    if (!name.has_value() || !exportName.has_value()) {
        return Status(ErrorCode::InvalidArgument, "Interop.find(name, export) takes two strings");
    }
    return std::pair{*name, *exportName};
}

cysokl::Result<Variant> findThunk(cysigyr::AnyMutView, cysokl::Span<const Variant> args) noexcept {
    try {
        CY_TRY_ASSIGN(const auto names, nameArgs(args));
        CY_TRY_ASSIGN(cysigyr::ScriptCallable fn, findFor(names.first, names.second));
        return Variant(std::move(fn));
    } catch (const std::bad_alloc&) {
        return Status(ErrorCode::OutOfMemory, "Out of memory in Interop.find");
    }
}

cysokl::Result<Variant> hasThunk(cysigyr::AnyMutView, cysokl::Span<const Variant> args) noexcept {
    try {
        CY_TRY_ASSIGN(const auto names, nameArgs(args));
        return Variant::fromValue(InteropFns::has(std::string(names.first), std::string(names.second)));
    } catch (const std::bad_alloc&) {
        return Status(ErrorCode::OutOfMemory, "Out of memory in Interop.has");
    }
}

/// Points the method just reflected at `thunk`. The builder's metadata is not const (peek() only shows it so).
template <typename TypeBuilderT>
void useThunk(TypeBuilderT& type, cysigyr::MethodMeta::ThunkFn thunk) noexcept {
    const_cast<cysigyr::MethodMeta&>(type.peek().methods.back()).thunk = thunk;
}

Status install(BrydHost& host) {
    using cysigyr::MethodFlags;
    namespace attr = cysigyr::script_attr;
    cysigyr::TypeRegistry& registry = host.registry();
    if (registry.findType(cysigyr::TypeId::of<InteropFns>()) == nullptr) {
        cysigyr::ModuleRegistrationScope scope(registry, ModuleId::fromName("cybryd.interop"),
                                               /*autoUnregisterOnDestroy=*/false);
        CY_TRY(scope.reflect<InteropFns>("cybryd.interop.Interop", [](auto& type) {
            type.flags(cysigyr::TypeFlags::Namespace)
                .scriptAttribute(attr::kName, "Interop")
                .scriptAttribute(attr::kLibrary, "cy.interop");
            type.template method<&InteropFns::find>("find", {"name", "export"}).flags(MethodFlags::ScriptCallable);
            useThunk(type, &findThunk);
            type.template method<&InteropFns::has>("has", {"name", "export"}).flags(MethodFlags::ScriptCallable);
            useThunk(type, &hasThunk);
        }));
    }
    if (!host.libraries().contains(kLibraryName)) {
        CY_TRY(host.declareLibrary({std::string(kLibraryName), {1, 0, 0}, "Calls to the exports of other scripts"}));
    }
    return Status::success();
}

} // namespace

cysigyr::ScriptCallable InteropFns::find(std::string name, std::string exportName) {
    Result<cysigyr::ScriptCallable> fn = findFor(name, exportName);
    return fn.ok() ? std::move(fn).value() : cysigyr::ScriptCallable{};
}

bool InteropFns::has(std::string name, std::string exportName) {
    const std::optional<CallingScript> calling = callingScript();
    if (!calling.has_value() || calling->host == nullptr) {
        return false;
    }
    const std::shared_ptr<State> state = stateOf(calling->host);
    if (state == nullptr) {
        return false;
    }
    const bool ok = resolve(*state, calling->context, name, exportName).ok();
    if (!ok) {
        state->refused.fetch_sub(1, std::memory_order_relaxed); // asking is not a refused call
    }
    return ok;
}

// --- Interop -------------------------------------------------------------------------------------------------------

Interop::Interop(std::shared_ptr<State> state) noexcept : state_(std::move(state)) {}

Result<std::unique_ptr<Interop>> Interop::create(BrydHost& host, InteropOptions options) {
    if (!host.isInitialized()) {
        return Status(ErrorCode::InvalidState, "The host is not initialized");
    }
    try {
        std::lock_guard lock(gHostsMutex);
        std::erase_if(gHosts, [](const auto& entry) { return entry.second.expired(); });
        if (std::any_of(gHosts.begin(), gHosts.end(), [&](const auto& entry) { return entry.first == &host; })) {
            return Status(ErrorCode::AlreadyExists, "This host already has an Interop");
        }
        CY_TRY(install(host));
        auto state = std::make_shared<State>();
        state->host = &host;
        state->options = options;
        gHosts.emplace_back(&host, state);
        return std::unique_ptr<Interop>(new Interop(std::move(state)));
    } catch (const std::bad_alloc&) {
        return Status(ErrorCode::OutOfMemory, "Out of memory creating the Interop");
    }
}

Interop::~Interop() {
    {
        std::lock_guard lock(state_->mutex);
        state_->entries.clear();
        state_->closed = true;
    }
    std::lock_guard lock(gHostsMutex);
    std::erase_if(gHosts, [&](const auto& entry) { return entry.first == state_->host; });
}

Status Interop::publish(std::string name, cysigyr::HostScriptHandle script, PublishOptions options) {
    if (name.empty()) {
        return Status(ErrorCode::InvalidArgument, "A published script needs a name");
    }
    if (!script.isValid()) {
        return Status(ErrorCode::InvalidArgument, "Invalid script handle");
    }
    std::lock_guard lock(state_->mutex);
    if (state_->entries.contains(name)) {
        return Status(ErrorCode::AlreadyExists, "A script is already published under this name");
    }
    state_->entries.emplace(std::move(name), State::Entry{script, std::move(options)});
    return Status::success();
}

bool Interop::unpublish(std::string_view name) {
    std::lock_guard lock(state_->mutex);
    const auto it = state_->entries.find(name);
    if (it == state_->entries.end()) {
        return false;
    }
    state_->entries.erase(it);
    return true;
}

std::vector<std::string> Interop::published() const {
    std::lock_guard lock(state_->mutex);
    std::vector<std::string> names;
    names.reserve(state_->entries.size());
    for (const auto& [name, entry] : state_->entries) {
        names.push_back(name);
    }
    return names;
}

Result<Variant> Interop::call(std::string_view callerProfile, std::string_view name, std::string_view exportName,
                              std::span<const Variant> args) {
    const Result<ScriptContextId> caller = state_->host->contextOf(callerProfile);
    if (caller.failed()) {
        return refuse(*state_, ErrorCode::PermissionDenied, kNotAllowed);
    }
    return invoke(*state_, caller.value(), name, exportName, args);
}

InteropStats Interop::stats() const {
    return {state_->calls.load(std::memory_order_relaxed), state_->refused.load(std::memory_order_relaxed)};
}

} // namespace cybryd::interop
