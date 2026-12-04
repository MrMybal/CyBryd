// CyBryd - tests/plugins/TestPlugin.cpp
// Test plugins, one shared library per CYBRYD_TEST_PLUGIN_VARIANT:
//   good            the "echo" runtime (.echo): a script's export returns the length of its source
//   bad_abi         another plugin ABI version          bad_cybryd       built for CyBryd 9.9
//   bad_cysigyr     another CySigyr ABI configuration   bad_toolchain    another toolchain fingerprint
//   small_desc      a descriptor smaller than version 1 no_name          no runtime name
//   null_desc       cybryd_plugin_query returns NULL    no_query         no cybryd_plugin_query at all
//   name_mismatch   descriptor "echo2", runtime "echo"  create_fails     create_runtime returns NULL
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/core/Plugin.h"

#include <string>
#include <unordered_map>

#ifndef CYBRYD_TEST_PLUGIN_VARIANT
#error "CYBRYD_TEST_PLUGIN_VARIANT must name the variant"
#endif

#define CYBRYD_TEST_VARIANT_IS(name) (CYBRYD_TEST_PLUGIN_VARIANT_ID == CYBRYD_TEST_ID_##name)
#define CYBRYD_TEST_ID_good 0
#define CYBRYD_TEST_ID_bad_abi 1
#define CYBRYD_TEST_ID_bad_cybryd 2
#define CYBRYD_TEST_ID_bad_cysigyr 3
#define CYBRYD_TEST_ID_bad_toolchain 4
#define CYBRYD_TEST_ID_small_desc 5
#define CYBRYD_TEST_ID_no_name 6
#define CYBRYD_TEST_ID_null_desc 7
#define CYBRYD_TEST_ID_no_query 8
#define CYBRYD_TEST_ID_name_mismatch 9
#define CYBRYD_TEST_ID_create_fails 10
#define CYBRYD_TEST_ID_CAT(v) CYBRYD_TEST_ID_##v
#define CYBRYD_TEST_ID_OF(v) CYBRYD_TEST_ID_CAT(v)
#define CYBRYD_TEST_PLUGIN_VARIANT_ID CYBRYD_TEST_ID_OF(CYBRYD_TEST_PLUGIN_VARIANT)

namespace {

using namespace cybryd;

class EchoRuntime final : public IBrydRuntime {
public:
    void attach(BrydHost&) noexcept override {}
    [[nodiscard]] std::string_view runtimeName() const noexcept override { return "echo"; }
    [[nodiscard]] std::string_view fileExtension() const noexcept override { return ".echo"; }
    [[nodiscard]] cysigyr::ScriptRuntimeCapabilities capabilities() const noexcept override {
        return cysigyr::ScriptRuntimeCapabilities::ExecutionContexts;
    }
    [[nodiscard]] Status initialize(cysigyr::TypeRegistry&) override { return Status::success(); }
    void shutdown() noexcept override { scripts_.clear(); }
    [[nodiscard]] Result<cysigyr::ScriptModuleHandle> loadScript(const cysigyr::ScriptLoadRequest& request) override {
        const u64 id = ++next_;
        scripts_[id] = std::string(reinterpret_cast<const char*>(request.payload.data()), request.payload.size());
        return cysigyr::ScriptModuleHandle(id);
    }
    [[nodiscard]] Status hotReloadScript(cysigyr::ScriptModuleHandle handle,
                                         const cysigyr::ScriptLoadRequest& request) override {
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown echo script");
        }
        it->second.assign(reinterpret_cast<const char*>(request.payload.data()), request.payload.size());
        return Status::success();
    }
    [[nodiscard]] Status unloadScript(cysigyr::ScriptModuleHandle handle) override {
        return scripts_.erase(handle.value()) != 0 ? Status::success() : Status(ErrorCode::NotFound, "Unknown echo script");
    }
    void tick(f32) override {}
    [[nodiscard]] Result<Variant> invokeExport(cysigyr::ScriptModuleHandle handle, std::string_view,
                                               cysokl::Span<const Variant>) override {
        const auto it = scripts_.find(handle.value());
        if (it == scripts_.end()) {
            return Status(ErrorCode::NotFound, "Unknown echo script");
        }
        return Variant(static_cast<i64>(it->second.size()));
    }
    void setLimits(const cysigyr::ScriptLimits&) noexcept override {}
    void setDebugHook(cysigyr::IScriptDebugHook*) noexcept override {}
    void onModuleUnregistered(ModuleId) noexcept override {}
    [[nodiscard]] cysigyr::ScriptRuntimeStats stats() const noexcept override {
        cysigyr::ScriptRuntimeStats s{};
        s.loadedModules = scripts_.size();
        return s;
    }

private:
    u64 next_ = 0;
    std::unordered_map<u64, std::string> scripts_;
};

std::unique_ptr<IBrydRuntime> makeEcho(const cybryd_host_api_t* host) {
#if CYBRYD_TEST_VARIANT_IS(create_fails)
    (void)host;
    return nullptr;
#else
    if (host == nullptr || host->struct_size < sizeof(cybryd_host_api_t) ||
        host->cybryd_abi_version != CYBRYD_PLUGIN_ABI_VERSION || host->host == nullptr) {
        return nullptr;
    }
    return std::make_unique<EchoRuntime>();
#endif
}

} // namespace

CYBRYD_DEFINE_RUNTIME_PLUGIN_DESC(echo_base, "echo", "1.0.0", "MIT", CYBRYD_PLUGIN_CAP_RUNTIME, makeEcho, ".echo");

namespace {

cybryd_plugin_desc_t variant() {
    cybryd_plugin_desc_t d = echo_base;
#if CYBRYD_TEST_VARIANT_IS(bad_abi)
    d.cybryd_abi_version = 99;
#elif CYBRYD_TEST_VARIANT_IS(bad_cybryd)
    d.cybryd_version = "9.9.0";
#elif CYBRYD_TEST_VARIANT_IS(bad_cysigyr)
    d.cysigyr_abi_config = "epoch=0;editor=1;script=1;serialization=1";
#elif CYBRYD_TEST_VARIANT_IS(bad_toolchain)
    d.toolchain_hash ^= 1u;
    d.toolchain = "other-compiler;other-stl";
#elif CYBRYD_TEST_VARIANT_IS(small_desc)
    d.struct_size = 16;
#elif CYBRYD_TEST_VARIANT_IS(no_name)
    d.name = nullptr;
#elif CYBRYD_TEST_VARIANT_IS(name_mismatch)
    d.name = "echo2";
#endif
    return d;
}

const cybryd_plugin_desc_t kDescriptor = variant();

} // namespace

#if CYBRYD_TEST_VARIANT_IS(no_query)
extern "C" CYBRYD_PLUGIN_EXPORT int cybryd_not_a_plugin(void) { return kDescriptor.extension_count != 0 ? 1 : 0; }
#elif CYBRYD_TEST_VARIANT_IS(null_desc)
extern "C" CYBRYD_PLUGIN_EXPORT const cybryd_plugin_desc_t* cybryd_plugin_query(void) {
    return kDescriptor.struct_size != 0 ? nullptr : &kDescriptor;
}
#else
extern "C" CYBRYD_PLUGIN_EXPORT const cybryd_plugin_desc_t* cybryd_plugin_query(void) { return &kDescriptor; }
#endif
