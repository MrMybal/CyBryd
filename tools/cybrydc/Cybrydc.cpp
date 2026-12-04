// CyBryd - tools/cybrydc/Cybrydc.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/cybrydc/Cybrydc.h"

#include "cybryd/codegen/Codegen.h"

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
    "  check   --runtime R --profile P SOURCE\n";

struct Args {
    std::vector<std::string_view> positional;
    std::optional<std::string_view> profile;
    std::optional<std::string_view> out;
    std::optional<std::string_view> name;
    std::optional<std::string_view> runtime;
    std::vector<std::string> libraries;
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
        std::optional<std::string_view>* slot = arg == "--profile"   ? &a.profile
                                                : arg == "--out"     ? &a.out
                                                : arg == "--name"    ? &a.name
                                                : arg == "--runtime" ? &a.runtime
                                                : arg == "--library" ? &library
                                                                     : nullptr;
        if (slot != nullptr) {
            if (!value(*slot)) {
                return std::nullopt;
            }
            if (slot == &library) {
                a.libraries.emplace_back(*library);
            }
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

} // namespace

int run(std::span<const std::string_view> args, const Configure& configure, std::ostream& out, std::ostream& err) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h" || args[0] == "help") {
        (args.empty() ? err : out) << kUsageText;
        return args.empty() ? kUsage : kOk;
    }
    const std::string_view command = args[0];
    if (command != "info" && command != "codegen" && command != "compile" && command != "check") {
        err << "cybrydc: unknown command " << command << "\n" << kUsageText;
        return kUsage;
    }
    const auto parsed = parse(args.subspan(1), err);
    if (!parsed) {
        return kUsage;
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
