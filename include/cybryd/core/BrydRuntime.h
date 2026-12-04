// CyBryd - BrydRuntime.h
// A script runtime that uses CyBryd's services (profiles, API surfaces, object handles, compilers).
//
// IBrydRuntime is a cysigyr::IScriptRuntime: BrydHost registers it on its ScriptHost, which keeps driving
// load / tick / invokeExport / debugging exactly as for any CySigyr runtime. attach() is called once, before
// IScriptRuntime::initialize, with the host that owns the runtime; the host outlives the runtime.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Codegen.h"
#include "cybryd/core/Compiler.h"
#include "cybryd/core/Config.h"

namespace cybryd {

class BrydHost;

class IBrydRuntime : public cysigyr::IScriptRuntime {
public:
    ~IBrydRuntime() override = default;

    /// Gives the runtime its host (profiles, surfaces, objects). Called once, before initialize().
    virtual void attach(BrydHost& host) noexcept = 0;
    /// The runtime's compiler, or nullptr when the language has none in this build.
    [[nodiscard]] virtual IScriptCompiler* compiler() noexcept { return nullptr; }
    /// The runtime's code generation target (declarations for editors), or nullptr.
    [[nodiscard]] virtual const ICodegenTarget* codegen() const noexcept { return nullptr; }
};

} // namespace cybryd
