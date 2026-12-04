// CyBryd - luau/LuauCompiler.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "LuauCompile.h"

#include "cybryd/luau/LuauRuntime.h"

#include "Luau/Compiler.h"

#include <charconv>
#include <cstring>

namespace cybryd::luau {
namespace detail {

cysigyr::ScriptDiagnostic diagnosticFromMessage(std::string_view message, std::string_view virtualPath,
                                                std::string_view code) {
    cysigyr::ScriptDiagnostic d{};
    d.severity = cysigyr::ScriptDiagnosticSeverity::Error;
    d.runtimeName = std::string(kRuntimeName);
    d.virtualPath = std::string(virtualPath);
    d.code = std::string(code);
    d.message = std::string(message);
    // "<path>:<line>: <text>" (runtime errors) or ":<line>: <text>" (compile errors).
    std::string_view rest = message;
    if (!virtualPath.empty() && rest.starts_with(virtualPath)) {
        rest.remove_prefix(virtualPath.size());
    }
    if (rest.starts_with(':')) {
        rest.remove_prefix(1);
        u32 line = 0;
        const auto [end, ec] = std::from_chars(rest.data(), rest.data() + rest.size(), line);
        if (ec == std::errc{} && end != rest.data() && end < rest.data() + rest.size() && *end == ':') {
            d.line = line;
            d.column = 1;
            std::string_view text(end + 1, static_cast<usize>(rest.data() + rest.size() - (end + 1)));
            while (text.starts_with(' ')) {
                text.remove_prefix(1);
            }
            d.message = std::string(text);
        }
    }
    return d;
}

CompiledChunk compileSource(std::string_view source, std::string_view virtualPath, int optimizationLevel,
                            int debugLevel) {
    Luau::CompileOptions options{};
    options.optimizationLevel = optimizationLevel;
    options.debugLevel = debugLevel;
    CompiledChunk out{};
    out.bytecode = Luau::compile(std::string(source), options);
    if (!out.bytecode.empty() && out.bytecode[0] == '\0') {
        // Encoded error: a zero byte, then ":<line>: <message>".
        out.error = diagnosticFromMessage(std::string_view(out.bytecode).substr(1), {}, "luau:syntax");
        out.error->virtualPath = std::string(virtualPath);
        out.bytecode.clear();
    }
    return out;
}

} // namespace detail

namespace {

class LuauCompiler final : public IScriptCompiler {
public:
    [[nodiscard]] CompilerCapabilities capabilities() const noexcept override {
        return CompilerCapabilities::InProcess | CompilerCapabilities::OnDevice | CompilerCapabilities::DebugInfo;
    }

    [[nodiscard]] Result<CompileOutput> compile(const CompileInput& input) override {
        const std::string_view source(reinterpret_cast<const char*>(input.source.data()), input.source.size());
        detail::CompiledChunk chunk = detail::compileSource(source, input.virtualPath, input.options.optimize ? 2 : 0,
                                                            input.options.debugInfo ? 2 : 0);
        CompileOutput out{};
        out.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
        if (chunk.error) {
            out.diagnostics.push_back(std::move(*chunk.error));
            return out;
        }
        out.artifact.resize(chunk.bytecode.size());
        std::memcpy(out.artifact.data(), chunk.bytecode.data(), chunk.bytecode.size());
        return out;
    }
};

} // namespace

std::unique_ptr<IScriptCompiler> createLuauCompiler() { return std::make_unique<LuauCompiler>(); }

} // namespace cybryd::luau
