// CyBryd - tools/cybrydc/Cybrydc.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/cybrydc/Cybrydc.h"

#include "cybryd/codegen/Codegen.h"
#include "cybryd/core/Mod.h"
#include "cybryd/core/Plugin.h"

#if defined(CYBRYD_CYBRYDC_HAS_DEBUG) && CYBRYD_CYBRYDC_HAS_DEBUG
#include "cybryd/debug/DapServer.h"

#include <charconv>
#include <thread>
#endif

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace cybryd::cybrydc {
namespace {

constexpr int kOk = 0;
constexpr int kFailed = 1;
constexpr int kUsage = 2;

constexpr std::string_view kUsageText =
    "usage: cybrydc <command> [options]\n"
    "  info                                                 runtimes, codegen targets, profiles\n"
    "  codegen <target> --profile P --out DIR [--name N] [--library L]...\n"
    "  compile --runtime R --profile P --out FILE [--no-debug] [--no-optimize] SOURCE\n"
    "  check   --runtime R --profile P SOURCE\n"
    "  mod check [--default-profile P] [--grant P]... [--fallback] [--allow-runtime R]... [--plugin LIB]... DIR...\n"
    "  plugin check LIB\n"
    "  debug   --profile P [--port N | --stdio] [--source-root DIR]\n"
    "                                                       Debug Adapter Protocol server (CYBRYD_WITH_DEBUG):\n"
    "                                                       launch runs `program`, then calls `entry`\n";

struct Args {
    std::vector<std::string_view> positional;
    std::optional<std::string_view> profile;
    std::optional<std::string_view> out;
    std::optional<std::string_view> name;
    std::optional<std::string_view> runtime;
    std::optional<std::string_view> port;
    std::optional<std::string_view> sourceRoot;
    bool stdio = false;
    std::vector<std::string> libraries;
    std::optional<std::string_view> defaultProfile;
    std::vector<std::string> grants;
    std::vector<std::string> allowedRuntimes; ///< besides those of ModPolicy
    std::vector<std::string> plugins;
    bool fallback = false;
    bool debug = true;
    bool optimize = true;
};

/// Parses the options after the command; nullopt (with a message) on a usage error.
std::optional<Args> parse(std::span<const std::string_view> args, std::ostream& err) {
    Args a;
    for (usize i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const auto value = [&](std::optional<std::string_view>& slot) {
            if (i + 1 >= args.size()) {
                err << "cybrydc: " << arg << " needs a value\n";
                return false;
            }
            slot = args[++i];
            return true;
        };
        std::optional<std::string_view> library;
        std::optional<std::string_view> grant;
        std::optional<std::string_view> allowed;
        std::optional<std::string_view> plugin;
        std::optional<std::string_view>* slot = arg == "--profile"           ? &a.profile
                                                : arg == "--out"             ? &a.out
                                                : arg == "--name"            ? &a.name
                                                : arg == "--runtime"         ? &a.runtime
                                                : arg == "--library"         ? &library
                                                : arg == "--default-profile" ? &a.defaultProfile
                                                : arg == "--grant"           ? &grant
                                                : arg == "--allow-runtime"   ? &allowed
                                                : arg == "--plugin"          ? &plugin
                                                : arg == "--port"            ? &a.port
                                                : arg == "--source-root"     ? &a.sourceRoot
                                                                             : nullptr;
        if (slot != nullptr) {
            if (!value(*slot)) {
                return std::nullopt;
            }
            if (slot == &library) {
                a.libraries.emplace_back(*library);
            } else if (slot == &grant) {
                a.grants.emplace_back(*grant);
            } else if (slot == &allowed) {
                a.allowedRuntimes.emplace_back(*allowed);
            } else if (slot == &plugin) {
                a.plugins.emplace_back(*plugin);
            }
        } else if (arg == "--fallback") {
            a.fallback = true;
        } else if (arg == "--stdio") {
            a.stdio = true;
        } else if (arg == "--no-debug") {
            a.debug = false;
        } else if (arg == "--no-optimize") {
            a.optimize = false;
        } else if (arg.size() > 1 && arg[0] == '-') {
            err << "cybrydc: unknown option " << arg << "\n";
            return std::nullopt;
        } else {
            a.positional.push_back(arg);
        }
    }
    return a;
}

std::string describe(const Status& st) {
    return std::string(st.message()) + " (" + cysokl::toString(st.code()) + ")";
}

void printDiagnostics(const std::vector<cysigyr::ScriptDiagnostic>& diagnostics, std::ostream& err) {
    for (const cysigyr::ScriptDiagnostic& d : diagnostics) {
        const char* severity = d.severity == cysigyr::ScriptDiagnosticSeverity::Error     ? "error"
                               : d.severity == cysigyr::ScriptDiagnosticSeverity::Warning ? "warning"
                                                                                           : "note";
        err << (d.virtualPath.empty() ? std::string("<source>") : d.virtualPath) << ":" << d.line;
        if (d.column != 0) {
            err << ":" << d.column;
        }
        err << ": " << severity << ": " << d.message << "\n";
    }
}

int info(BrydHost& host, std::ostream& out) {
    out << "CyBryd " << CYBRYD_VERSION_MAJOR << "." << CYBRYD_VERSION_MINOR << "." << CYBRYD_VERSION_PATCH << "\n";
    out << "runtimes:\n";
    for (const std::string& name : host.runtimeNames()) {
        IBrydRuntime* r = host.findRuntime(name);
        out << "  " << name << (r != nullptr && r->compiler() != nullptr ? "  (compiler)" : "") << "\n";
    }
    out << "codegen targets:\n";
    for (const ICodegenTarget* t : host.codegenTargets()) {
        out << "  " << t->name() << "  " << t->description() << "\n";
    }
    out << "profiles:\n";
    for (const ApiProfile& p : host.profiles().all()) {
        out << "  " << p.desc.name;
        for (const LibraryRequirement& lib : p.desc.libraries) {
            out << "  " << lib.name;
        }
        const auto surface = host.surface(p.context);
        if (surface.ok()) {
            out << "  [" << surface.value()->types().size() << " types, " << surface.value()->staticBindingCount()
                << " static bindings]";
        }
        out << "\n";
    }
    return kOk;
}

int codegen(BrydHost& host, const NativeBindingMap& native, const Args& a, std::ostream& out, std::ostream& err) {
    if (a.positional.size() != 1 || !a.profile || !a.out) {
        err << "cybrydc: codegen needs a target, --profile and --out\n" << kUsageText;
        return kUsage;
    }
    CodegenOptions options;
    options.name = a.name ? std::string(*a.name) : std::string();
    options.libraries = a.libraries;
    options.native = &native;
    const auto generated = host.generate(a.positional[0], *a.profile, options);
    if (generated.failed()) {
        err << "cybrydc: codegen " << a.positional[0] << " failed: " << describe(generated.status()) << "\n";
        return kFailed;
    }
    for (const std::string& note : generated.value().notes) {
        err << "cybrydc: note: " << note << "\n";
    }
    if (Status st = codegen::writeFiles(generated.value(), std::filesystem::path(std::string(*a.out))); st.failed()) {
        err << "cybrydc: " << describe(st) << "\n";
        return kFailed;
    }
    for (const GeneratedFile& f : generated.value().files) {
        out << (std::filesystem::path(std::string(*a.out)) / f.path).generic_string() << "\n";
    }
    return kOk;
}

std::optional<std::string> readFile(std::string_view path) {
    std::ifstream file{std::string(path), std::ios::binary};
    if (!file) {
        return std::nullopt;
    }
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

int compile(BrydHost& host, const Args& a, bool checkOnly, std::ostream& out, std::ostream& err) {
    if (a.positional.size() != 1 || !a.runtime || !a.profile || (!checkOnly && !a.out)) {
        err << "cybrydc: " << (checkOnly ? "check" : "compile") << " needs --runtime, --profile"
            << (checkOnly ? "" : ", --out") << " and one source\n"
            << kUsageText;
        return kUsage;
    }
    const auto source = readFile(a.positional[0]);
    if (!source) {
        err << "cybrydc: cannot read " << a.positional[0] << "\n";
        return kFailed;
    }
    const auto context = host.contextOf(*a.profile);
    if (context.failed()) {
        err << "cybrydc: unknown profile " << *a.profile << "\n";
        return kFailed;
    }
    CompileInput input;
    input.virtualPath = a.positional[0];
    input.source = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(source->data()), source->size());
    input.context = context.value();
    input.options.debugInfo = a.debug;
    input.options.optimize = a.optimize;
    const auto compiled = host.compile(*a.runtime, input);
    if (compiled.failed()) {
        err << "cybrydc: " << *a.runtime << ": " << describe(compiled.status()) << "\n";
        return kFailed;
    }
    printDiagnostics(compiled.value().diagnostics, err);
    if (compiled.value().hasErrors()) {
        return kFailed;
    }
    if (checkOnly) {
        return kOk;
    }
    const std::filesystem::path path(std::string(*a.out));
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    const auto& artifact = compiled.value().artifact;
    file.write(reinterpret_cast<const char*>(artifact.data()), static_cast<std::streamsize>(artifact.size()));
    if (!file) {
        err << "cybrydc: cannot write " << path.generic_string() << "\n";
        return kFailed;
    }
    out << path.generic_string() << "\n";
    return kOk;
}

int pluginCheck(const Args& a, std::ostream& out, std::ostream& err) {
    if (a.positional.size() != 2 || a.positional[0] != "check") {
        err << "cybrydc: plugin check needs one library\n" << kUsageText;
        return kUsage;
    }
    std::string detail;
    const auto info = probePlugin(a.positional[1], &detail);
    if (info.failed()) {
        err << "cybrydc: " << a.positional[1] << ": refused: " << describe(info.status());
        if (!detail.empty()) {
            err << ": " << detail;
        }
        err << "\n";
        return kFailed;
    }
    const PluginInfo& p = info.value();
    out << p.name << " " << p.version << " (" << p.license << ")";
    for (const std::string& ext : p.extensions) {
        out << " " << ext;
    }
    out << "\n";
    return kOk;
}

/// Checks mods as ModLoader would load them (with the runtimes, libraries and profiles of this cybrydc), and
/// compiles their entry points. Exit code 1 when any mod is refused.
int modCheck(BrydHost& host, const Args& a, std::ostream& out, std::ostream& err) {
    if (a.positional.size() < 2 || a.positional[0] != "check") {
        err << "cybrydc: mod check needs at least one directory\n" << kUsageText;
        return kUsage;
    }
    for (const std::string& lib : a.plugins) {
        std::string detail;
        const auto loaded = loadPlugin(host, lib, &detail);
        if (loaded.failed()) {
            err << "cybrydc: plugin " << lib << ": " << describe(loaded.status()) << (detail.empty() ? "" : ": ")
                << detail << "\n";
            return kFailed;
        }
    }
    ModPolicy policy;
    if (a.defaultProfile) {
        policy.defaultProfile = std::string(*a.defaultProfile);
    }
    policy.grantableProfiles = a.grants;
    policy.allowedRuntimes.insert(policy.allowedRuntimes.end(), a.allowedRuntimes.begin(), a.allowedRuntimes.end());
    policy.onDeniedProfile = a.fallback ? ModProfileFallback::DefaultProfile : ModProfileFallback::Refuse;
    ModLoader loader(host, policy);
    for (usize i = 1; i < a.positional.size(); ++i) {
        const auto added = loader.addDirectory(a.positional[i]);
        if (added.failed()) {
            err << "cybrydc: " << a.positional[i] << ": " << describe(added.status()) << "\n";
            return kFailed;
        }
    }
    const std::vector<std::string> order = loader.check(/*compile=*/true);
    bool allReady = true;
    for (const ModRecord& m : loader.mods()) {
        out << m.id;
        if (m.manifest) {
            out << " " << m.manifest->version.toString();
        }
        if (m.state == ModState::Ready) {
            out << "  ok  profile " << m.grantedProfile << "  " << m.origin << "\n";
            continue;
        }
        allReady = false;
        out << "  " << toString(m.state) << ": " << describe(m.status) << "  " << m.origin << "\n";
        for (const ModIssue& issue : m.issues) {
            err << m.origin << "/" << (issue.file.empty() ? std::string(kModManifestFile) : issue.file) << ": error: "
                << issue.message << "\n";
        }
    }
    out << "load order:";
    for (const std::string& id : order) {
        out << " " << id;
    }
    out << "\n";
    return allReady ? kOk : kFailed;
}

} // namespace

#if defined(CYBRYD_CYBRYDC_HAS_DEBUG) && CYBRYD_CYBRYDC_HAS_DEBUG
std::string show(const Variant& v) {
    if (v.kind() == cysigyr::VariantKind::Bool) {
        return v.asBool().value_or(false) ? "true" : "false";
    }
    if (auto i = v.asI64()) {
        return std::to_string(*i);
    }
    if (auto d = v.asF64()) {
        char text[40];
        const auto r = std::to_chars(text, text + sizeof text, *d);
        return std::string(text, r.ptr);
    }
    if (auto s = v.asStringView()) {
        return "\"" + std::string(*s) + "\"";
    }
    return v.kind() == cysigyr::VariantKind::Void ? "nil" : "<value>";
}

/// A DAP server for one session: the client's launch request names a script (`program`), loaded once the client
/// is configured, and an export to call (`entry`); the session ends when the client disconnects.
int debugServer(BrydHost& host, const Args& a, std::ostream& err) {
    if (!a.profile || !a.positional.empty() || (a.stdio && a.port)) {
        err << "cybrydc: debug needs --profile, and --port or --stdio (not both)\n" << kUsageText;
        return kUsage;
    }
    u16 port = 4711;
    if (a.port) {
        unsigned value = 0;
        const auto r = std::from_chars(a.port->data(), a.port->data() + a.port->size(), value);
        if (r.ec != std::errc() || r.ptr != a.port->data() + a.port->size() || value > 65535) {
            err << "cybrydc: --port needs a port number\n";
            return kUsage;
        }
        port = static_cast<u16>(value);
    }
    std::unique_ptr<debug::IDapStream> stream;
    if (a.stdio) {
        stream = debug::stdioStream();
    } else {
        auto listener = debug::DapListener::listen(port);
        if (listener.failed()) {
            err << "cybrydc: " << describe(listener.status()) << "\n";
            return kFailed;
        }
        err << "cybrydc: debug adapter listening on 127.0.0.1:" << listener.value()->port() << "\n" << std::flush;
        auto accepted = listener.value()->accept();
        if (accepted.failed()) {
            err << "cybrydc: " << describe(accepted.status()) << "\n";
            return kFailed;
        }
        stream = std::move(accepted.value());
    }

    const std::string profile(*a.profile);
    std::thread runner;
    debug::DapServer* server = nullptr;
    debug::DapServerOptions options{};
    options.sourceRoot = a.sourceRoot ? std::string(*a.sourceRoot) : std::string();
    options.onConfigured = [&](const debug::DapSession& session) -> Status {
        if (session.program.empty() || session.noDebug) {
            return Status::success(); // attach: the client debugs what the application runs
        }
        auto source = readFile(session.program);
        if (!source) {
            return Status(ErrorCode::NotFound, "Cannot read the program the client launched");
        }
        if (runner.joinable()) {
            return Status(ErrorCode::InvalidState, "a program is already running");
        }
        runner = std::thread([&host, &profile, server, session, text = std::move(*source)] {
            const std::string path = server->toVirtual(session.program);
            cysigyr::ScriptLoadRequest request{};
            request.virtualPath = path;
            request.payload = cysokl::ByteSpan(reinterpret_cast<const std::byte*>(text.data()), text.size());
            request.kind = cysigyr::ScriptSourceKind::TextSource;
            int code = 0;
            auto handle = host.loadScript(profile, request, {});
            if (handle.failed()) {
                server->output("cybrydc: " + path + ": " + describe(handle.status()) + "\n", "stderr");
                code = 1;
            } else {
                server->refreshBreakpoints(); // those set before the script loaded bind now
                if (!session.entry.empty()) {
                    auto result = host.scriptHost().invokeExport(handle.value(), session.entry, {});
                    if (result.failed()) {
                        server->output("cybrydc: " + session.entry + ": " + describe(result.status()) + "\n", "stderr");
                        code = 1;
                    } else {
                        server->output(session.entry + " returned " + show(result.value()) + "\n", "console");
                    }
                }
                (void)host.scriptHost().unloadScript(handle.value());
            }
            server->terminated(code);
        });
        return Status::success();
    };
    debug::DapServer dap(host, std::move(options));
    server = &dap;
    const Status served = dap.serve(*stream);
    if (runner.joinable()) {
        runner.join(); // the session ended: its stopped threads were released
    }
    if (served.failed()) {
        err << "cybrydc: " << describe(served) << "\n";
        return kFailed;
    }
    return kOk;
}
#endif

int run(std::span<const std::string_view> args, const Configure& configure, std::ostream& out, std::ostream& err) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h" || args[0] == "help") {
        (args.empty() ? err : out) << kUsageText;
        return args.empty() ? kUsage : kOk;
    }
    const std::string_view command = args[0];
    if (command != "info" && command != "codegen" && command != "compile" && command != "check" && command != "mod" &&
        command != "plugin" && command != "debug") {
        err << "cybrydc: unknown command " << command << "\n" << kUsageText;
        return kUsage;
    }
    const auto parsed = parse(args.subspan(1), err);
    if (!parsed) {
        return kUsage;
    }
    if (command == "plugin") {
        return pluginCheck(*parsed, out, err);
    }

    cysigyr::TypeRegistry registry;
    BrydHost host;
    NativeBindingMap native;
    int code = kFailed;
    try {
        if (Status st = host.initialize(registry); st.failed()) {
            err << "cybrydc: cannot initialize the host: " << describe(st) << "\n";
            return kFailed;
        }
        if (Status st = host.registerCodegenTarget(codegen::createCppStaticTarget()); st.failed()) {
            err << "cybrydc: " << describe(st) << "\n";
            host.shutdown();
            return kFailed;
        }
        if (configure) {
            if (Status st = configure(host, native); st.failed()) {
                err << "cybrydc: configuration failed: " << describe(st) << "\n";
                host.shutdown();
                return kFailed;
            }
        }
        if (command == "info") {
            code = info(host, out);
        } else if (command == "codegen") {
            code = codegen(host, native, *parsed, out, err);
        } else if (command == "mod") {
            code = modCheck(host, *parsed, out, err);
        } else if (command == "debug") {
#if defined(CYBRYD_CYBRYDC_HAS_DEBUG) && CYBRYD_CYBRYDC_HAS_DEBUG
            code = debugServer(host, *parsed, err);
#else
            err << "cybrydc: this build has no debugger (CYBRYD_WITH_DEBUG=OFF)\n";
            code = kFailed;
#endif
        } else {
            code = compile(host, *parsed, command == "check", out, err);
        }
    } catch (const std::exception& e) {
        err << "cybrydc: " << e.what() << "\n";
        code = kFailed;
    }
    host.shutdown();
    return code;
}

int main(int argc, char** argv, const Configure& configure) {
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }
    return run(args, configure, std::cout, std::cerr);
}

} // namespace cybryd::cybrydc
