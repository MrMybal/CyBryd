// CyBryd - tools/cybrydc/Main.cpp
// The stock cybrydc: the runtimes of this build, no project types. A project builds its own cybrydc with its
// reflection (see cybryd/cybrydc/Cybrydc.h).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/CyBryd.h"
#include "cybryd/cybrydc/Cybrydc.h"

int main(int argc, char** argv) {
    return cybryd::cybrydc::main(argc, argv, [](cybryd::BrydHost& host, cybryd::NativeBindingMap&) {
        return cybryd::registerEnabledRuntimes(host);
    });
}
