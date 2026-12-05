// CyBryd - luajit/LuaJitCompiler.cpp
// Lua source to LuaJIT bytecode (string.dump in a private VM), and the parsing of Lua error messages.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "LuaJitCommon.h"

#include "cybryd/luajit/LuaJitRuntime.h"

#include <charconv>
#include <cstring>

namespace cybryd::luajit {
namespace detail {

cysigyr::ScriptDiagnostic diagnosticFromMessage(std::string_view message, std::string_view virtualPath,
                                                std::string_view code) {
    cysigyr::ScriptDiagnostic d{};
    d.severity = cysigyr::ScriptDiagnosticSeverity::Error;
    d.runtimeName = std::string(kRuntimeName);
    d.virtualPath = std::string(virtualPath);
    d.code = std::string(code);
    d.message = std::string(message);
    // "<path>:<line>: <text>" (chunk name "@<path>").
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

} // namespace detail

namespace {

int writeChunk(lua_State*, const void* data, size_t size, void* out) {
    static_cast<std::string*>(out)->append(static_cast<const char*>(data), size);
    return 0;
}

class LuaJitCompiler final : public IScriptCompiler {
public:
    [[nodiscard]] CompilerCapabilities capabilities() const noexcept override {
        return CompilerCapabilities::InProcess | CompilerCapabilities::OnDevice | CompilerCapabilities::DebugInfo;
    }

    [[nodiscard]] Result<CompileOutput> compile(const CompileInput& input) override {
        lua_State* L = luaL_newstate();
        if (L == nullptr) {
            return Status(ErrorCode::OutOfMemory, "Could not create a LuaJIT VM");
        }
        CompileOutput out{};
        out.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
        const std::string chunkname = "@" + std::string(input.virtualPath);
        const int st = luaL_loadbufferx(L, reinterpret_cast<const char*>(input.source.data()), input.source.size(),
                                        chunkname.c_str(), "t");
        if (st != 0) {
            size_t len = 0;
            const char* message = lua_tolstring(L, -1, &len);
            out.diagnostics.push_back(detail::diagnosticFromMessage(
                message != nullptr ? std::string_view(message, len) : std::string_view("syntax error"), input.virtualPath,
                "luajit:syntax"));
            lua_close(L);
            return out;
        }
        std::string bytecode;
        // lua_dump keeps line information; stripped bytecode goes through string.dump(f, true).
        if (input.options.debugInfo) {
            (void)lua_dump(L, &writeChunk, &bytecode);
        } else {
            lua_pushcfunction(L, &luaopen_string);
            lua_call(L, 0, 1);
            lua_getfield(L, -1, "dump");
            lua_pushvalue(L, -3);
            lua_pushboolean(L, 1);
            if (lua_pcall(L, 2, 1, 0) == 0) {
                size_t len = 0;
                const char* s = lua_tolstring(L, -1, &len);
                bytecode.assign(s, len);
            }
        }
        lua_close(L);
        if (bytecode.empty()) {
            return Status(ErrorCode::Internal, "LuaJIT could not write the bytecode");
        }
        out.artifact.resize(bytecode.size());
        std::memcpy(out.artifact.data(), bytecode.data(), bytecode.size());
        return out;
    }
};

} // namespace

std::unique_ptr<IScriptCompiler> createLuaJitCompiler() { return std::make_unique<LuaJitCompiler>(); }

std::string_view luaJitVersion() noexcept { return LUAJIT_VERSION; }

} // namespace cybryd::luajit
