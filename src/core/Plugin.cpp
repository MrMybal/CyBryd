// CyBryd - Plugin.cpp
// Language plugins: descriptor checks, dynamic loading and the runtime wrapper that keeps the library loaded.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/Plugin.h"

#include "cybryd/core/ApiVersion.h"
#include "cybryd/core/BrydHost.h"

#include "cysokl/io/FileSystem.h"

#include <cstring>
#include <utility>

#if defined(CYBRYD_PLUGINS) && CYBRYD_PLUGINS
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

namespace cybryd {
namespace {

/// Size of the version 1 descriptor: a plugin may give a larger one (later fields), never a smaller one.
constexpr usize kDescriptorV1Size = offsetof(cybryd_plugin_desc_t, destroy_runtime) + sizeof(void (*)(void*));

void setDetail(std::string* detail, std::string text) {
    if (detail != nullptr) {
        *detail = std::move(text);
    }
}

std::string orEmpty(const char* text) { return text != nullptr ? std::string(text) : std::string(); }

// --- Shared libraries ---------------------------------------------------------------------------------------------

#if defined(CYBRYD_PLUGINS) && CYBRYD_PLUGINS && defined(_WIN32)
/// While it lives, a file Windows cannot load is an error for the caller. By default Windows opens a dialog box
/// first ("Bad Image") and the thread waits for someone to close it: a server would never come back.
class NoErrorDialogs {
public:
    NoErrorDialogs() noexcept {
        set_ = SetThreadErrorMode(GetThreadErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previous_) != 0;
    }
    ~NoErrorDialogs() {
        if (set_) {
            SetThreadErrorMode(previous_, nullptr);
        }
    }
    NoErrorDialogs(const NoErrorDialogs&) = delete;
    NoErrorDialogs& operator=(const NoErrorDialogs&) = delete;

private:
    DWORD previous_ = 0;
    bool set_ = false;
};
#endif

class SharedLibrary {
public:
    SharedLibrary() = default;
    SharedLibrary(const SharedLibrary&) = delete;
    SharedLibrary& operator=(const SharedLibrary&) = delete;
    ~SharedLibrary() { close(); }

#if defined(CYBRYD_PLUGINS) && CYBRYD_PLUGINS
#if defined(_WIN32)
    Status open(std::string_view path, std::string& error) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), nullptr, 0);
        std::wstring wide(static_cast<usize>(n), L'\0');
        if (n > 0) {
            MultiByteToWideChar(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), wide.data(), n);
        }
        const NoErrorDialogs quiet;
        // The plugin's own folder first, for the libraries it depends on.
        handle_ = LoadLibraryExW(wide.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (handle_ == nullptr) {
            const DWORD code = GetLastError();
            error = "LoadLibrary failed: " + systemMessage(code);
            if (code == ERROR_MOD_NOT_FOUND && cysokl::fs::isFile(cysokl::Path(path))) {
                error += " (a library the plugin depends on is neither beside it nor in the application's folder)";
            }
            return Status(ErrorCode::InvalidData, "Not a loadable plugin library");
        }
        return Status::success();
    }

    [[nodiscard]] void* symbol(const char* name) const noexcept {
        return handle_ != nullptr ? reinterpret_cast<void*>(GetProcAddress(handle_, name)) : nullptr;
    }

    void close() noexcept {
        if (handle_ != nullptr) {
            FreeLibrary(handle_);
            handle_ = nullptr;
        }
    }

private:
    /// The system's message for `code`, in UTF-8.
    static std::string systemMessage(DWORD code) {
        wchar_t* buffer = nullptr;
        const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                           FORMAT_MESSAGE_IGNORE_INSERTS,
                                       nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
        std::string text;
        if (n != 0 && buffer != nullptr) {
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
            if (bytes > 0) {
                text.resize(static_cast<usize>(bytes));
                WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(n), text.data(), bytes, nullptr, nullptr);
            }
        }
        if (buffer != nullptr) {
            LocalFree(buffer);
        }
        if (text.empty()) {
            text = "error " + std::to_string(code);
        }
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '.')) {
            text.pop_back();
        }
        return text;
    }

    HMODULE handle_ = nullptr;
#else
    Status open(std::string_view path, std::string& error) {
        const std::string p(path);
        handle_ = dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle_ == nullptr) {
            const char* e = dlerror();
            error = std::string("dlopen failed: ") + (e != nullptr ? e : "unknown error");
            return Status(ErrorCode::InvalidData, "Not a loadable plugin library");
        }
        return Status::success();
    }

    [[nodiscard]] void* symbol(const char* name) const noexcept {
        return handle_ != nullptr ? dlsym(handle_, name) : nullptr;
    }

    void close() noexcept {
        if (handle_ != nullptr) {
            dlclose(handle_);
            handle_ = nullptr;
        }
    }

private:
    void* handle_ = nullptr;
#endif
#else
    Status open(std::string_view, std::string& error) {
        error = "this CyBryd was built with CYBRYD_PLUGINS=OFF";
        return Status(ErrorCode::NotSupported, "Dynamic plugins are disabled in this build");
    }
    [[nodiscard]] void* symbol(const char*) const noexcept { return nullptr; }
    void close() noexcept {}
#endif
};

// --- The runtime of a plugin --------------------------------------------------------------------------------------

/// Forwards to the plugin's runtime; destroys it with the plugin's destroy_runtime, then lets the library go.
class PluginRuntime final : public IBrydRuntime {
public:
    PluginRuntime(std::shared_ptr<SharedLibrary> library, void* raw, void (*destroy)(void*)) noexcept
        : library_(std::move(library)), raw_(raw), inner_(static_cast<IBrydRuntime*>(raw)), destroy_(destroy) {}
    PluginRuntime(const PluginRuntime&) = delete;
    PluginRuntime& operator=(const PluginRuntime&) = delete;
    ~PluginRuntime() override {
        destroy_(raw_);
        library_.reset(); // after the runtime: its code lives in the library
    }

    void attach(BrydHost& host) noexcept override { inner_->attach(host); }
    [[nodiscard]] IScriptCompiler* compiler() noexcept override { return inner_->compiler(); }
    [[nodiscard]] const ICodegenTarget* codegen() const noexcept override { return inner_->codegen(); }
    void closeDebugger() noexcept override { inner_->closeDebugger(); }

    [[nodiscard]] std::string_view runtimeName() const noexcept override { return inner_->runtimeName(); }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return inner_->fileExtension(); }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        return inner_->capabilities();
    }
    [[nodiscard]] Status initialize(cysigyr::TypeRegistry& registry) override { return inner_->initialize(registry); }
    void shutdown() noexcept override { inner_->shutdown(); }
    [[nodiscard]] Result<cysigyr::ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest& request) override {
        return inner_->loadScript(request);
    }
    [[nodiscard]] Status hotReloadScript(cysigyr::ScriptModuleHandle handle,
                                         const cysigyr::ScriptLoadRequest& request) override {
        return inner_->hotReloadScript(handle, request);
    }
    [[nodiscard]] Status unloadScript(cysigyr::ScriptModuleHandle handle) override { return inner_->unloadScript(handle); }
    void tick(f32 deltaSeconds) override { inner_->tick(deltaSeconds); }
    [[nodiscard]] Result<Variant> invokeExport(cysigyr::ScriptModuleHandle handle, std::string_view exportName,
                                               cysokl::Span<const Variant> args) override {
        return inner_->invokeExport(handle, exportName, args);
    }
    void setLimits(const cysigyr::ScriptLimits& limits) noexcept override { inner_->setLimits(limits); }
    void setDebugHook(cysigyr::IScriptDebugHook* hook) noexcept override { inner_->setDebugHook(hook); }
    void addBreakpoint(const cysigyr::ScriptBreakpoint& bp) override { inner_->addBreakpoint(bp); }
    void clearBreakpoints() noexcept override { inner_->clearBreakpoints(); }
    void onModuleUnregistered(ModuleId moduleId) noexcept override { inner_->onModuleUnregistered(moduleId); }
    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override { return inner_->stats(); }
    void setContextLimits(ScriptContextId context, const cysigyr::ScriptLimits& limits) override {
        inner_->setContextLimits(context, limits);
    }
    void clearContextLimits(ScriptContextId context) noexcept override { inner_->clearContextLimits(context); }
    [[nodiscard]] Status debugResume(cysigyr::ScriptThreadId thread, cysigyr::ScriptDebugAction action) override {
        return inner_->debugResume(thread, action);
    }
    [[nodiscard]] Status debugPause(cysigyr::ScriptThreadId thread) override { return inner_->debugPause(thread); }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugThread>> debugThreads() override {
        return inner_->debugThreads();
    }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptStackFrame>> stackTrace(cysigyr::ScriptThreadId thread,
                                                                            u32 startFrame, u32 maxFrames) override {
        return inner_->stackTrace(thread, startFrame, maxFrames);
    }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugScope>> scopes(u64 frameId) override {
        return inner_->scopes(frameId);
    }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptDebugVariable>> variables(u64 variablesReference, u32 start,
                                                                              u32 count) override {
        return inner_->variables(variablesReference, start, count);
    }
    [[nodiscard]] Result<cysigyr::ScriptDebugVariable> evaluate(u64 frameId, std::string_view expression) override {
        return inner_->evaluate(frameId, expression);
    }
    [[nodiscard]] Result<std::vector<cysigyr::ScriptBreakpointStatus>> setSourceBreakpoints(
        std::string_view virtualPath, cysokl::Span<const cysigyr::ScriptBreakpoint> breakpoints) override {
        return inner_->setSourceBreakpoints(virtualPath, breakpoints);
    }
    [[nodiscard]] Status setExceptionBreakMode(cysigyr::ScriptExceptionBreakMode mode) override {
        return inner_->setExceptionBreakMode(mode);
    }

private:
    std::shared_ptr<SharedLibrary> library_; ///< null for a static plugin
    void* raw_ = nullptr;
    IBrydRuntime* inner_ = nullptr;
    void (*destroy_)(void*) = nullptr;
};

PluginInfo infoOf(const cybryd_plugin_desc_t& desc, std::string_view path) {
    PluginInfo info{};
    info.name = orEmpty(desc.name);
    info.version = orEmpty(desc.version);
    info.license = orEmpty(desc.license_spdx);
    info.capabilities = desc.capabilities;
    info.path = std::string(path);
    if (desc.extensions != nullptr) {
        for (u32 i = 0; i < desc.extension_count; ++i) {
            if (desc.extensions[i] != nullptr) {
                info.extensions.emplace_back(desc.extensions[i]);
            }
        }
    }
    return info;
}

std::string bothSides(std::string_view what, std::string_view plugin, std::string_view host) {
    std::string s(what);
    s += ": plugin ";
    s += plugin.empty() ? std::string_view("(none)") : plugin;
    s += ", host ";
    s += host;
    return s;
}

/// The plugin's descriptor, read from an open library.
Result<const cybryd_plugin_desc_t*> query(const SharedLibrary& library, std::string* detail) {
    auto* fn = reinterpret_cast<cybryd_plugin_query_fn>(library.symbol(CYBRYD_PLUGIN_QUERY_SYMBOL));
    if (fn == nullptr) {
        setDetail(detail, "the library does not export " CYBRYD_PLUGIN_QUERY_SYMBOL);
        return Status(ErrorCode::InvalidData, "Not a CyBryd plugin (no cybryd_plugin_query)");
    }
    const cybryd_plugin_desc_t* desc = fn();
    CY_TRY(checkPlugin(desc, detail));
    return desc;
}

Result<std::shared_ptr<SharedLibrary>> openLibrary(std::string_view path, std::string* detail) {
#if !(defined(CYBRYD_PLUGINS) && CYBRYD_PLUGINS)
    (void)path;
    setDetail(detail, "this CyBryd was built with CYBRYD_PLUGINS=OFF");
    return Status(ErrorCode::NotSupported, "Dynamic plugins are disabled in this build");
#else
    if (!cysokl::fs::isFile(cysokl::Path(path))) {
        setDetail(detail, "no such file: " + std::string(path));
        return Status(ErrorCode::NotFound, "Plugin library not found");
    }
    auto library = std::make_shared<SharedLibrary>();
    std::string error;
    if (const Status s = library->open(path, error); s.failed()) {
        setDetail(detail, std::move(error));
        return s;
    }
    return library;
#endif
}

Result<PluginInfo> registerPlugin(BrydHost& host, const cybryd_plugin_desc_t& desc,
                                  std::shared_ptr<SharedLibrary> library, std::string_view path, std::string* detail) {
    const std::string name = orEmpty(desc.name);
    if (host.findRuntime(name) != nullptr) {
        setDetail(detail, "a runtime named '" + name + "' is already registered");
        return Status(ErrorCode::AlreadyExists, "A runtime of that name is already registered");
    }
    cybryd_host_api_t api{};
    api.struct_size = sizeof(cybryd_host_api_t);
    api.cybryd_abi_version = CYBRYD_PLUGIN_ABI_VERSION;
    api.host = &host;
    void* raw = desc.create_runtime(&api);
    if (raw == nullptr) {
        setDetail(detail, "create_runtime of plugin '" + name + "' returned nothing");
        return Status(ErrorCode::Internal, "The plugin could not create its runtime");
    }
    auto runtime = std::make_unique<PluginRuntime>(std::move(library), raw, desc.destroy_runtime);
    if (runtime->runtimeName() != name) {
        setDetail(detail, "the runtime is named '" + std::string(runtime->runtimeName()) + "', the descriptor '" +
                              name + "'");
        return Status(ErrorCode::InvalidData, "The plugin's runtime name differs from its descriptor");
    }
    if (const Status s = host.registerRuntime(std::move(runtime)); s.failed()) {
        setDetail(detail, "the host refused runtime '" + name + "'");
        return s;
    }
    return infoOf(desc, path);
}

} // namespace

Status checkPlugin(const cybryd_plugin_desc_t* desc, std::string* detail) {
    if (desc == nullptr) {
        setDetail(detail, CYBRYD_PLUGIN_QUERY_SYMBOL " returned no descriptor");
        return Status(ErrorCode::InvalidData, "The plugin gave no descriptor");
    }
    if (desc->struct_size < kDescriptorV1Size) {
        setDetail(detail, "descriptor of " + std::to_string(desc->struct_size) + " bytes, at least " +
                              std::to_string(kDescriptorV1Size) + " expected");
        return Status(ErrorCode::VersionMismatch, "The plugin descriptor is too small");
    }
    if (desc->cybryd_abi_version != CYBRYD_PLUGIN_ABI_VERSION) {
        setDetail(detail, bothSides("plugin ABI version", std::to_string(desc->cybryd_abi_version),
                                 std::to_string(CYBRYD_PLUGIN_ABI_VERSION)));
        return Status(ErrorCode::VersionMismatch, "The plugin was built for another plugin ABI version");
    }
    const auto version = ApiVersion::parse(orEmpty(desc->cybryd_version));
    if (!version || version->major != CYBRYD_VERSION_MAJOR || version->minor != CYBRYD_VERSION_MINOR) {
        setDetail(detail, bothSides("CyBryd version", orEmpty(desc->cybryd_version), CYBRYD_VERSION_STRING) +
                              " (same major and minor needed)");
        return Status(ErrorCode::VersionMismatch, "The plugin was built for another CyBryd version");
    }
    if (desc->cysigyr_abi_config == nullptr || plugin::kCySigyrAbiConfig != desc->cysigyr_abi_config) {
        setDetail(detail, bothSides("CySigyr ABI configuration", orEmpty(desc->cysigyr_abi_config),
                                 plugin::kCySigyrAbiConfig));
        return Status(ErrorCode::VersionMismatch, "The plugin was built with another CySigyr ABI configuration");
    }
    if (desc->toolchain_hash != plugin::kToolchainHash) {
        setDetail(detail, bothSides("toolchain", orEmpty(desc->toolchain), plugin::kToolchain));
        return Status(ErrorCode::VersionMismatch, "The plugin was built with an incompatible toolchain");
    }
    if (desc->name == nullptr || desc->name[0] == '\0') {
        setDetail(detail, "the descriptor has no runtime name");
        return Status(ErrorCode::InvalidData, "The plugin descriptor has no name");
    }
    if (desc->create_runtime == nullptr || desc->destroy_runtime == nullptr) {
        setDetail(detail, "the descriptor of '" + std::string(desc->name) + "' lacks create_runtime or destroy_runtime");
        return Status(ErrorCode::InvalidData, "The plugin descriptor lacks its functions");
    }
    if (desc->extension_count != 0 && desc->extensions == nullptr) {
        setDetail(detail, "the descriptor of '" + std::string(desc->name) + "' counts extensions it does not give");
        return Status(ErrorCode::InvalidData, "The plugin descriptor lists no extensions");
    }
    return Status::success();
}

Result<PluginInfo> loadPlugin(BrydHost& host, std::string_view path, std::string* detail) {
    CY_TRY_ASSIGN(std::shared_ptr<SharedLibrary> library, openLibrary(path, detail));
    CY_TRY_ASSIGN(const cybryd_plugin_desc_t* desc, query(*library, detail));
    // On failure the library is the last owner and unloads here.
    return registerPlugin(host, *desc, std::move(library), path, detail);
}

Result<PluginInfo> registerStaticPlugin(BrydHost& host, const cybryd_plugin_desc_t* desc, std::string* detail) {
    CY_TRY(checkPlugin(desc, detail));
    return registerPlugin(host, *desc, nullptr, {}, detail);
}

Result<PluginInfo> probePlugin(std::string_view path, std::string* detail) {
    CY_TRY_ASSIGN(std::shared_ptr<SharedLibrary> library, openLibrary(path, detail));
    CY_TRY_ASSIGN(const cybryd_plugin_desc_t* desc, query(*library, detail));
    return infoOf(*desc, path);
}

} // namespace cybryd
