---
id: debugging
title: Debugging and tracing
description: Inspect script execution with DAP and CyInsightLib.
section: Manual
parent: overview
order: 5
revision: 2
---

## Debug Adapter Protocol {#dap}

Enable `CYBRYD_WITH_DEBUG` for Luau, AngelScript and interpreted node graphs. The DAP server supports breakpoints, stepping, pause, stack frames, variables and watches of names and fields.

```sh
cybrydc debug --profile Gameplay --stdio --source-root .
```

Use the project's own tool so `Gameplay` and the reflected API are registered. A DAP client's launch request supplies `program` and `entry`; the adapter loads the script after breakpoints are set. An application can instead run `debug::DapServer` on a loopback port and accept an attach session.

The development extension lives in `tools/vscode-cybryd`. Copy or link that folder to your VS Code extensions directory and reload VS Code. Configure its `cybrydc` executable, profile and source root. Its README documents launch and attach. Graph node breakpoints use the extension's node-ID command.

Conditional breakpoints, setting variables and general expression evaluation are not supported. Use an external .NET debugger for C#, or a Python debugger for Python. LuaJIT and Wasm do not provide DAP breakpoints in 0.1.0.

## Tracing {#tracing}

`CYBRYD_TRACE` connects CyBryd to the application's shared CyInsightLib runtime. Loads, calls, diagnostics and statistics join the application's capture. Scripts supported by the tracing integration can add scopes and counters through `cy.insight`; the public C++ wrapper is `cybryd/sdk/Trace.h`.

Reuse the application's CyInsightLib package or target. `CYBRYD_TRACE_FETCH` allows fetching it explicitly when no package supplies it. Do not create a second independent capture runtime. C# tracing and scopes originating in LuaJIT/Python scripts are not implemented.
