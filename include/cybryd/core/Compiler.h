// CyBryd - Compiler.h
// Language-neutral compiler interface. The same compiler serves the editor (live diagnostics), the cybrydc
// command-line tool (CyngineBuild, CI) and, when the language allows it, the device at run time.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include "cysokl/types/BitFlags.h"

#include <string>
#include <string_view>
#include <vector>

namespace cybryd {

enum class CompilerCapabilities : u32 {
    None = 0,
    InProcess = 1u << 0, ///< Runs inside the calling process (no external tool).
    OnDevice = 1u << 1,  ///< Available in shipping builds on the target device.
    External = 1u << 2,  ///< Drives an external toolchain (editor / build machine only).
    TypeCheck = 1u << 3, ///< check() reports type errors without producing an artifact.
    DebugInfo = 1u << 4, ///< Artifacts can carry line information for the debugger.
    SourceMaps = 1u << 5,///< Produces a source map (transpiled code, graphs).
};
CY_ENABLE_BITFLAGS(CompilerCapabilities);

struct CompileOptions {
    bool optimize = true;
    bool debugInfo = true;
};

struct CompileInput {
    std::string_view virtualPath;
    cysokl::ByteSpan source;
    ScriptContextId context = kDefaultContext; ///< Profile whose API the source is checked against.
    CompileOptions options{};
};

/// Maps a position of the generated code back to its source (text line or graph node).
struct SourceMapEntry {
    u32 generatedLine = 0;
    u32 generatedColumn = 0;
    std::string sourcePath;
    u32 sourceLine = 0;
    u32 sourceColumn = 0;
    std::string nodeId;
};

struct CompileOutput {
    std::vector<std::byte> artifact;
    cysigyr::ScriptSourceKind kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
    std::vector<cysigyr::ScriptDiagnostic> diagnostics;
    std::vector<SourceMapEntry> sourceMap;

    [[nodiscard]] bool hasErrors() const noexcept {
        for (const cysigyr::ScriptDiagnostic& d : diagnostics) {
            if (d.severity == cysigyr::ScriptDiagnosticSeverity::Error) {
                return true;
            }
        }
        return false;
    }
};

class IScriptCompiler {
public:
    virtual ~IScriptCompiler() = default;

    [[nodiscard]] virtual CompilerCapabilities capabilities() const noexcept = 0;
    /// A source with errors still returns a CompileOutput (ok() == true) whose diagnostics carry the errors; a
    /// failed Result means the compiler itself could not run.
    [[nodiscard]] virtual Result<CompileOutput> compile(const CompileInput& input) = 0;
    /// Diagnostics only (editor squiggles). Default: compile and drop the artifact.
    [[nodiscard]] virtual Result<std::vector<cysigyr::ScriptDiagnostic>> check(const CompileInput& input) {
        CY_TRY_ASSIGN(CompileOutput out, compile(input));
        return std::move(out.diagnostics);
    }
};

} // namespace cybryd
