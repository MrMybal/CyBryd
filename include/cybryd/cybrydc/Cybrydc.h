// CyBryd - cybrydc/Cybrydc.h
// cybrydc: CyBryd's command-line tool for build machines and CI (CyngineBuild): compiles scripts against a profile,
// runs code generation targets (declarations for editors, static bindings for the C++ build).
//
// The API it works on is the program's own reflection, so a project builds its own cybrydc: a main() that registers
// its reflected types, libraries, profiles and runtimes, then hands over to run():
//
//     cybryd::Status configure(cybryd::BrydHost& host, cybryd::NativeBindingMap& native) {
//         CY_TRY(game::registerReflection(host.registry()));
//         CY_TRY(game::declareScriptApi(host));                   // libraries and profiles
//         CY_TRY(cybryd::registerEnabledRuntimes(host));
//         native.includes = {"game/Player.h"};
//         native.addType("game.Player", "game::Player");
//         return cybryd::Status::success();
//     }
//     int main(int argc, char** argv) { return cybryd::cybrydc::main(argc, argv, &configure); }
//
// The stock `cybrydc` executable has no project types: it compiles scripts against the empty default profile and
// lists targets. CMake: cybryd_add_static_bindings() runs a project's cybrydc at build time.
//
// Commands (exit code 0 success, 1 failure, 2 usage error):
//   info                                                 runtimes, codegen targets, profiles
//   codegen <target> --profile P --out DIR [--name N] [--library L]...
//   compile --runtime R --profile P --out FILE [--no-debug] [--no-optimize] SOURCE
//   check   --runtime R --profile P SOURCE                diagnostics only
//   mod check [--default-profile P] [--grant P]... [--fallback] [--plugin LIB]... DIR...
//                                                        the checks of ModLoader, entry points compiled, without
//                                                        loading; DIR is a mod or a folder of mods
//   plugin check LIB                                     reads and checks a plugin library without running it
//   debug --profile P [--port N | --stdio] [--source-root DIR]
//                                                        a Debug Adapter Protocol server (CYBRYD_WITH_DEBUG): the
//                                                        client's launch loads `program`, then calls `entry`
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydHost.h"
#include "cybryd/core/Codegen.h"
#include "cybryd/core/Config.h"

#include <functional>
#include <iosfwd>
#include <span>
#include <string_view>

namespace cybryd::cybrydc {

/// Prepares the host of a run (types into host.registry(), libraries, profiles, runtimes) and the C++ names
/// cpp.static needs.
using Configure = std::function<Status(BrydHost& host, NativeBindingMap& native)>;

/// Runs one command (`args` without the program name). The host has the cpp.static target besides the runtimes'.
[[nodiscard]] CYBRYD_CYBRYDC_API int run(std::span<const std::string_view> args, const Configure& configure,
                                         std::ostream& out, std::ostream& err);

/// run() with the process arguments, std::cout and std::cerr.
[[nodiscard]] CYBRYD_CYBRYDC_API int main(int argc, char** argv, const Configure& configure);

} // namespace cybryd::cybrydc
