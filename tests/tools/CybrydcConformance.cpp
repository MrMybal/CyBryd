// CyBryd - tests/tools/CybrydcConformance.cpp
// What a project's own cybrydc looks like: its reflection (here the conformance fixtures), its profiles, the
// runtimes of the build and the C++ names of its types. The build runs it to generate static bindings.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/CyBryd.h"
#include "cybryd/conformance/Fixtures.h"
#include "cybryd/cybrydc/Cybrydc.h"

int main(int argc, char** argv) {
    return cybryd::cybrydc::main(argc, argv, [](cybryd::BrydHost& host, cybryd::NativeBindingMap& native) {
        CY_TRY(cybryd::conformance::installFixtures(host));
        CY_TRY(cybryd::registerEnabledRuntimes(host));
        native = cybryd::conformance::fixtureNativeMap();
        return cybryd::Status::success();
    });
}
