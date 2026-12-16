// CyBryd - csharp/ManagedHost.h
// Starts the .NET runtime that runs C# scripts and returns the bridge's entry points. One runtime per process
// (neither CoreCLR nor Mono can be started twice): the first C# runtime to need it starts it with its options,
// every later one shares it. It is never stopped.
//
//   CoreCLR   desktop (Windows, Linux, macOS): an installed .NET 8 or later, through hostfxr.
//   Mono      Android: the Mono runtime of the .NET runtime pack (Microsoft.NETCore.App.Runtime.Mono.android-*),
//             deployed with the application.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "CSharpAbi.h"

#include "cybryd/csharp/CSharpRuntime.h"

#include <string>

namespace cybryd::csharp::detail {

struct ManagedStart {
    const abi::ManagedApi* api = nullptr;
    /// Why the runtime could not start (empty on success).
    std::string error;
};

/// The bridge of the process, started on first use with `options` (later calls get the same bridge, whatever
/// their options). `host` must have static storage duration.
[[nodiscard]] const ManagedStart& startManaged(const abi::HostApi& host, const CSharpRuntimeOptions& options);

/// Frees the texts the start keeps for the life of the process (what hostfxr wrote, why the start failed). .NET itself
/// stays as it is: it starts once and never stops. A failed start stays failed, and is reported from then on without
/// its first reason. Called when a C# runtime is destroyed.
void releaseManagedText() noexcept;

/// The directory of CyBryd.dll for `options`: managedDir, else CYBRYD_CSHARP_DIR, else <executable dir>/csharp,
/// else the build tree's (CYBRYD_CSHARP_BUILD_DIR).
[[nodiscard]] std::string managedDirectory(const CSharpRuntimeOptions& options);

/// Bridge configuration lines ("key=value\n") for Bridge.Initialize.
[[nodiscard]] std::string bridgeConfig(const CSharpRuntimeOptions& options, const std::string& dotnetRoot);

/// The calling process's executable directory (empty when unknown).
[[nodiscard]] std::string executableDirectory();

[[nodiscard]] bool fileExists(const std::string& path);

} // namespace cybryd::csharp::detail
