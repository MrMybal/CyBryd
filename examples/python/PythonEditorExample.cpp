// CyBryd - examples/python/PythonEditorExample.cpp
// Editor automation in Python (the P10 acceptance test). A C++ editor exposes its asset database and its build
// to the Editor profile (EditorCallable methods, library editor.assets), then runs automation.py: the script
// imports a folder of exported files (`run`), tags and renames each imported asset (`postprocess`, called by the
// editor per asset), then starts a build and writes a JSON report with the standard library (`finish`).
//
//   cybryd_example_python [script]     script: an automation script (default: examples/python/automation.py)
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/CyBryd.h"
#include "cybryd/python/PythonRuntime.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace example {

/// An imported asset.
struct Asset {
    std::string path;
    std::string kind;
    std::string tag;
    cysokl::i32 sizeKb = 0;
    cysigyr::Vec3f pivot{};

    void rename(std::string newName) {
        const auto slash = path.find_last_of('/');
        path = (slash == std::string::npos ? std::string() : path.substr(0, slash + 1)) + newName;
    }
};

/// The editor's asset database.
struct AssetDatabase {
    std::vector<std::unique_ptr<Asset>> assets;
    cysigyr::Signal<cysokl::i32> imported; ///< the number of assets after each import

    /// Imports a file; returns the number of assets. The editor then hands each new Asset to the script's
    /// `postprocess` hook (reflected methods return values, not object pointers).
    cysokl::i32 importAsset(std::string path, std::string kind) {
        auto asset = std::make_unique<Asset>();
        asset->path = std::move(path);
        asset->kind = std::move(kind);
        assets.push_back(std::move(asset));
        imported.emit(count());
        return count();
    }
    [[nodiscard]] cysokl::i32 count() const { return static_cast<cysokl::i32>(assets.size()); }
};

AssetDatabase* gDatabase = nullptr;

/// The editor's build pipeline.
struct Build {
    /// Packs every asset for `target`; returns the number of assets packed.
    static cysokl::i32 run(std::string target) {
        std::printf("  [build] %s: %d assets\n", target.c_str(), gDatabase != nullptr ? gDatabase->count() : 0);
        return gDatabase != nullptr ? gDatabase->count() : 0;
    }
};

} // namespace example

CYSIGYR_DECLARE_TYPE_NAME(example::Asset, "example.editor.Asset");
CYSIGYR_DECLARE_TYPE_NAME(example::AssetDatabase, "example.editor.AssetDatabase");
CYSIGYR_DECLARE_TYPE_NAME(example::Build, "example.editor.Build");

namespace {

using cysigyr::FieldFlags;
using cysigyr::MethodFlags;
using cysigyr::SignalFlags;
using cysigyr::TypeFlags;
namespace attr = cysigyr::script_attr;

cybryd::Status registerEditorApi(cybryd::BrydHost& host) {
    using namespace example;
    cysigyr::ModuleRegistrationScope scope(host.registry(), cybryd::ModuleId::fromName("example.editor"),
                                           /*autoUnregisterOnDestroy=*/false);
    CY_TRY(scope.reflect<Asset>("example.editor.Asset", [](auto& type) {
        type.flags(TypeFlags::Scriptable).scriptAttribute(attr::kName, "Asset").scriptAttribute(attr::kLibrary, "editor.assets");
        type.template field<&Asset::path>("path", 1).flags(FieldFlags::ScriptReadOnly);
        type.template field<&Asset::kind>("kind", 2).flags(FieldFlags::ScriptReadOnly);
        type.template field<&Asset::tag>("tag", 3).flags(FieldFlags::ScriptReadWrite);
        type.template field<&Asset::sizeKb>("sizeKb", 4).flags(FieldFlags::ScriptReadWrite);
        type.template field<&Asset::pivot>("pivot", 5).flags(FieldFlags::ScriptReadWrite);
        type.template method<&Asset::rename>("rename", {"newName"}).flags(MethodFlags::EditorCallable);
    }));
    CY_TRY(scope.reflect<AssetDatabase>("example.editor.AssetDatabase", [](auto& type) {
        type.flags(TypeFlags::Scriptable)
            .scriptAttribute(attr::kName, "AssetDatabase")
            .scriptAttribute(attr::kLibrary, "editor.assets");
        type.template method<&AssetDatabase::importAsset>("importAsset", {"path", "kind"}).flags(MethodFlags::EditorCallable);
        type.template method<&AssetDatabase::count>("count").flags(MethodFlags::EditorCallable);
        type.template signal<&AssetDatabase::imported>("imported", {"count"}).flags(SignalFlags::ScriptBindable);
    }));
    CY_TRY(scope.reflect<Build>("example.editor.Build", [](auto& type) {
        type.flags(TypeFlags::Namespace).scriptAttribute(attr::kName, "Build").scriptAttribute(attr::kLibrary, "editor.build");
        type.template method<&Build::run>("run", {"target"}).flags(MethodFlags::EditorCallable);
    }));
    CY_TRY(host.declareLibrary({"editor.assets", {1, 0, 0}, "Asset database (editor)"}));
    CY_TRY(host.declareLibrary({"editor.build", {1, 0, 0}, "Build pipeline (editor)"}));
    return cybryd::Status::success();
}

class PrintingHook final : public cysigyr::IScriptDebugHook {
public:
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view, const cysigyr::ScriptStackFrame&,
                                            cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept override {
        return cysigyr::ScriptDebugAction::Continue;
    }
    void onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept override {
        std::printf("[%s] %s:%u: %s\n", d.code.c_str(), d.virtualPath.c_str(), d.line, d.message.c_str());
    }
    void onLimitExceeded(std::string_view, std::string_view) noexcept override {}
};

} // namespace

int main(int argc, char** argv) {
    using namespace cybryd;
    namespace fs = std::filesystem;
    const std::string path = argc > 1 ? argv[1] : CYBRYD_EXAMPLE_PYTHON_SCRIPT;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::printf("cannot read %s\n", path.c_str());
        return 1;
    }
    std::ostringstream bytes;
    bytes << file.rdbuf();
    const std::string script = bytes.str();

    // What an artist exported: the files the automation imports.
    std::error_code ec;
    const fs::path exportDir = fs::temp_directory_path(ec) / "cybryd_python_example";
    fs::remove_all(exportDir, ec);
    fs::create_directories(exportDir, ec);
    for (const auto& [name, size] : std::vector<std::pair<std::string, std::size_t>>{
             {"hero.fbx", 300 * 1024}, {"Icon Play.png", 8 * 1024}, {"grass.png", 64 * 1024},
             {"jump.wav", 20 * 1024},  {"notes.txt", 100}}) {
        std::ofstream out(exportDir / name, std::ios::binary);
        out << std::string(size, 'x');
    }

    cysigyr::TypeRegistry registry;
    BrydHost host;
    PrintingHook hook;
    example::AssetDatabase database;
    example::gDatabase = &database;
    if (host.initialize(registry).failed() || registerEditorApi(host).failed() ||
        host.registerRuntime(python::createPythonRuntime()).failed() ||
        host.defineProfile(python::editorProfile("editor")).failed()) {
        std::printf("host setup failed\n");
        return 1;
    }
    host.scriptHost().setDebugHook(&hook);

    cysigyr::ScriptLoadRequest request{};
    request.virtualPath = path;
    request.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(script.data()), script.size());
    const auto loaded = host.loadScript("editor", request, python::kRuntimeName);
    if (loaded.failed()) {
        std::printf("load failed: %s\n", loaded.status().message());
        return 1;
    }
    std::printf("CPython %s, profile 'editor'\n", python::pythonVersion().c_str());
    const std::string folder = exportDir.generic_string();
    auto& scripts = host.scriptHost();
    const Variant runArgs[] = {Variant::fromPtr(&database), Variant::fromOwnedString(folder)};
    const auto imported = scripts.invokeExport(loaded.value(), "run", cysokl::Span<const Variant>(runArgs, 2));
    std::printf("imported: %d\n", imported.ok() ? static_cast<int>(imported.value().tryGet<cysokl::i64>().value_or(-1)) : -1);
    for (const auto& asset : database.assets) { // the editor's post-import hook
        const Variant hookArgs[] = {Variant::fromPtr(asset.get())};
        if (const auto r = scripts.invokeExport(loaded.value(), "postprocess", cysokl::Span<const Variant>(hookArgs, 1));
            r.failed()) {
            std::printf("postprocess failed: %s\n", r.status().message());
        }
    }
    const Variant finishArgs[] = {Variant::fromPtr(&database)};
    const auto result = scripts.invokeExport(loaded.value(), "finish", cysokl::Span<const Variant>(finishArgs, 1));
    const std::string report = result.ok() ? std::string(result.value().asStringView().value_or("")) : std::string();
    std::printf("report: %s\n", report.c_str());
    (void)scripts.unloadScript(loaded.value());
    for (const auto& asset : database.assets) {
        std::printf("  %-6s %-40s tag=%-5s %4d KB pivot.y=%.1f\n", asset->kind.c_str(), asset->path.c_str(),
                    asset->tag.c_str(), asset->sizeKb, static_cast<double>(asset->pivot.y));
        host.objects().onObjectDestroying(asset.get()); // what the editor's destroy hook does
    }
    host.scriptHost().setDebugHook(nullptr);
    host.shutdown();
    fs::remove_all(exportDir, ec);
    example::gDatabase = nullptr;

    // 4 assets (notes.txt skipped), the icon renamed and tagged "ui", the mesh's pivot set, sizes in KB, the report.
    bool ok = database.assets.size() == 4 && report.find("\"imported\": 4") != std::string::npos &&
              report.find("\"built\": 4") != std::string::npos && report.find("\"signals\": 4") != std::string::npos;
    for (const auto& asset : database.assets) {
        if (asset->kind == "texture" && asset->path.ends_with("/icon_play.png")) {
            ok = ok && asset->tag == "ui" && asset->sizeKb == 8;
        } else if (asset->kind == "mesh") {
            ok = ok && asset->pivot.y == 0.5f && asset->sizeKb == 300 && asset->tag == "world";
        }
    }
    const auto renamed = std::count_if(database.assets.begin(), database.assets.end(),
                                       [](const auto& a) { return a->path.ends_with("/icon_play.png"); });
    ok = ok && renamed == 1;
    std::printf("%s\n", ok ? "Python editor automation: ok" : "Python editor automation: FAILED");
    return ok ? 0 : 1;
}
