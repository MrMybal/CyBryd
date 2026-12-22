// CyBryd - BrydHost.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/BrydHost.h"

#include "cysokl/diag/Assert.h"

#include <algorithm>

namespace cybryd {

BrydHost::BrydHost() = default;

BrydHost::~BrydHost() { shutdown(); }

Status BrydHost::initialize(cysigyr::TypeRegistry& registry) {
    if (registry_ != nullptr) {
        return Status(ErrorCode::InvalidState, "BrydHost is already initialized");
    }
    registry_ = &registry;
    objects_.attach(&registry);
    registry.addModuleListener(&listener_);
    const Status s = scriptHost_.initialize(registry);
    if (!s.ok()) {
        registry.removeModuleListener(&listener_);
        objects_.attach(nullptr);
        registry_ = nullptr;
    }
    return s;
}

void BrydHost::shutdown() noexcept {
    if (registry_ == nullptr) {
        return;
    }
    // Calls stopped at a breakpoint hold the script lock, which the first runtime to shut down waits for: end them all.
    std::vector<IBrydRuntime*> runtimes;
    for (const std::string& name : runtimeNames()) {
        if (IBrydRuntime* runtime = findRuntime(name)) {
            runtimes.push_back(runtime);
        }
    }
    for (IBrydRuntime* runtime : runtimes) {
        runtime->closeDebugger();
    }
    // Runtimes first: closing their VMs releases the handles they hold.
    scriptHost_.shutdown();
    {
        std::lock_guard lock(runtimesMutex_);
        brydRuntimes_.clear();
    }
    objects_.clear();
    {
        std::lock_guard lock(surfacesMutex_);
        surfaces_.clear();
    }
    registry_->removeModuleListener(&listener_);
    objects_.attach(nullptr);
    registry_ = nullptr;
}

cysigyr::TypeRegistry& BrydHost::registry() const noexcept {
    CY_ASSERT_MSG(registry_ != nullptr, "BrydHost is not initialized");
    return *registry_;
}

Status BrydHost::declareLibrary(ApiLibraryDesc desc) { return libraries_.declare(std::move(desc)); }

Result<ScriptContextId> BrydHost::defineProfile(ApiProfileDesc desc) {
    const cysigyr::ScriptLimits limits = desc.limits;
    CY_TRY_ASSIGN(const ScriptContextId context, profiles_.define(std::move(desc), libraries_));
    scriptHost_.setContextLimits(context, limits);
    return context;
}

Result<ScriptContextId> BrydHost::contextOf(std::string_view profileName) const {
    const auto profile = profiles_.find(profileName);
    if (!profile) {
        return Status(ErrorCode::NotFound, "Unknown API profile");
    }
    return profile->context;
}

Result<ScriptContextId> BrydHost::createContext(std::string_view profileName) {
    const auto profile = profiles_.find(profileName);
    if (!profile) {
        return Status(ErrorCode::NotFound, "Unknown API profile");
    }
    CY_TRY_ASSIGN(const ScriptContextId context, profiles_.addContext(profileName));
    scriptHost_.setContextLimits(context, profile->desc.limits);
    return context;
}

Status BrydHost::releaseContext(ScriptContextId context) {
    if (!profiles_.removeContext(context)) {
        return Status(ErrorCode::NotFound, "Not a context made by createContext");
    }
    scriptHost_.clearContextLimits(context);
    std::lock_guard lock(surfacesMutex_);
    surfaces_.erase(context);
    return Status::success();
}

Result<std::shared_ptr<const ApiSurface>> BrydHost::surface(ScriptContextId context) {
    if (registry_ == nullptr) {
        return Status(ErrorCode::InvalidState, "BrydHost is not initialized");
    }
    const u64 profilesRevision = profiles_.revision();
    {
        std::lock_guard lock(surfacesMutex_);
        const auto it = surfaces_.find(context);
        if (it != surfaces_.end() && it->second.profilesRevision == profilesRevision &&
            it->second.surface->isCurrent(*registry_, libraries_) &&
            it->second.surface->staticBindingsRevision() == staticBindings_.revision()) {
            return it->second.surface;
        }
    }
    const auto profile = profiles_.find(context);
    if (!profile) {
        return Status(ErrorCode::NotFound, "Unknown script context");
    }
    // Built outside the lock: it reads the registry, which may notify listeners concurrently.
    auto built = std::make_shared<ApiSurface>(ApiSurface::build(*registry_, libraries_, *profile, &staticBindings_));
    built->setProfilesRevision(profilesRevision);
    std::shared_ptr<const ApiSurface> result = std::move(built);
    {
        std::lock_guard lock(surfacesMutex_);
        surfaces_[context] = CachedSurface{result, profilesRevision};
    }
    return result;
}

Status BrydHost::registerRuntime(std::unique_ptr<IBrydRuntime> runtime) {
    if (!runtime) {
        return Status(ErrorCode::InvalidArgument, "Null runtime");
    }
    const std::string name(runtime->runtimeName());
    IBrydRuntime* raw = runtime.get();
    raw->attach(*this);
    CY_TRY(scriptHost_.registerRuntime(std::move(runtime)));
    std::lock_guard lock(runtimesMutex_);
    brydRuntimes_[name] = raw;
    return Status::success();
}

Status BrydHost::registerPlainRuntime(std::unique_ptr<cysigyr::IScriptRuntime> runtime) {
    return scriptHost_.registerRuntime(std::move(runtime));
}

Status BrydHost::unregisterRuntime(std::string_view runtimeName) {
    {
        std::lock_guard lock(runtimesMutex_);
        brydRuntimes_.erase(std::string(runtimeName));
    }
    return scriptHost_.unregisterRuntime(runtimeName);
}

IBrydRuntime* BrydHost::findRuntime(std::string_view runtimeName) {
    IBrydRuntime* candidate = nullptr;
    {
        std::lock_guard lock(runtimesMutex_);
        const auto it = brydRuntimes_.find(std::string(runtimeName));
        if (it == brydRuntimes_.end()) {
            return nullptr;
        }
        candidate = it->second;
    }
    // Guard against a runtime removed through scriptHost() directly: compare addresses, never dereference first.
    const cysigyr::IScriptRuntime* live = scriptHost_.findRuntime(runtimeName);
    return live == static_cast<const cysigyr::IScriptRuntime*>(candidate) ? candidate : nullptr;
}

Result<cysigyr::HostScriptHandle> BrydHost::loadScript(std::string_view profileName, cysigyr::ScriptLoadRequest request,
                                                       std::string_view runtimeName) {
    CY_TRY_ASSIGN(request.context, contextOf(profileName));
    if (runtimeName.empty()) {
        return scriptHost_.loadScriptAuto(request);
    }
    return scriptHost_.loadScript(runtimeName, request);
}

Result<CompileOutput> BrydHost::compile(std::string_view runtimeName, const CompileInput& input) {
    IBrydRuntime* runtime = findRuntime(runtimeName);
    if (runtime == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown CyBryd runtime");
    }
    IScriptCompiler* compiler = runtime->compiler();
    if (compiler == nullptr) {
        return Status(ErrorCode::NotSupported, "This runtime has no compiler in this build");
    }
    return compiler->compile(input);
}

std::vector<std::string> BrydHost::runtimeNames() {
    std::lock_guard lock(runtimesMutex_);
    std::vector<std::string> names;
    for (const auto& [name, runtime] : brydRuntimes_) {
        names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

Status BrydHost::registerCodegenTarget(std::unique_ptr<ICodegenTarget> target) {
    if (!target) {
        return Status(ErrorCode::InvalidArgument, "Null codegen target");
    }
    if (findCodegenTarget(target->name()) != nullptr) {
        return Status(ErrorCode::AlreadyExists, "A codegen target of that name is already registered");
    }
    std::lock_guard lock(runtimesMutex_);
    codegenTargets_.push_back(std::move(target));
    return Status::success();
}

std::vector<const ICodegenTarget*> BrydHost::codegenTargets() {
    std::lock_guard lock(runtimesMutex_);
    std::vector<const ICodegenTarget*> out;
    for (const auto& t : codegenTargets_) {
        out.push_back(t.get());
    }
    std::vector<const ICodegenTarget*> fromRuntimes;
    for (const auto& [name, runtime] : brydRuntimes_) {
        if (const ICodegenTarget* t = runtime->codegen()) {
            fromRuntimes.push_back(t);
        }
    }
    std::sort(fromRuntimes.begin(), fromRuntimes.end(),
              [](const ICodegenTarget* a, const ICodegenTarget* b) { return a->name() < b->name(); });
    out.insert(out.end(), fromRuntimes.begin(), fromRuntimes.end());
    return out;
}

const ICodegenTarget* BrydHost::findCodegenTarget(std::string_view name) {
    for (const ICodegenTarget* t : codegenTargets()) {
        if (t->name() == name) {
            return t;
        }
    }
    return nullptr;
}

Result<CodegenOutput> BrydHost::generate(std::string_view targetName, std::string_view profileName,
                                         const CodegenOptions& options) {
    const ICodegenTarget* target = findCodegenTarget(targetName);
    if (target == nullptr) {
        return Status(ErrorCode::NotFound, "Unknown codegen target");
    }
    CY_TRY_ASSIGN(const ScriptContextId context, contextOf(profileName));
    CY_TRY_ASSIGN(const std::shared_ptr<const ApiSurface> exposed, surface(context));
    CodegenOptions withRegistry = options;
    withRegistry.registry = registry_;
    return target->generate(*exposed, withRegistry);
}

void BrydHost::tick(f32 deltaSeconds) {
    scriptHost_.tick(deltaSeconds);
    (void)objects_.collect();
}

void BrydHost::ModuleListener::onModuleUnregistered(cysigyr::ModuleId moduleId) noexcept {
    (void)host_.objects_.onModuleUnregistered(moduleId);
}

} // namespace cybryd
