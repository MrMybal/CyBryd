// CyBryd - tests/tools/CybrydcWasm.cpp
// The cybrydc of the Wasm tests: the cy.math library (tests/wasm/CyMath.h) and the runtimes of the build. The build
// runs it to generate the typed guest bindings (`codegen wasm.guest`) the C and Rust test modules compile against.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/CyBryd.h"
#include "cybryd/cybrydc/Cybrydc.h"

#include "../wasm/CyMath.h"

int main(int argc, char** argv) {
    return cybryd::cybrydc::main(argc, argv, [](cybryd::BrydHost& host, cybryd::NativeBindingMap&) {
        CY_TRY(cymath::install(host));
        CY_TRY(cybryd::registerEnabledRuntimes(host));
        return cybryd::Status::success();
    });
}
