---
id: graphs
title: Node graphs
description: Run graphs and expose a profile-specific node palette.
section: Manual
parent: runtimes
order: 1
revision: 2
---

## Execution {#execution}

`CYBRYD_WITH_GRAPH` enables the graph core and the `nodal` runtime. Graphs can run interpreted or be transpiled to Luau, with the same behavior and diagnostics that identify the node. Reflected calls obey the selected profile.

Generate a palette from your project's tool:

```sh
cybrydc codegen graph.palette --profile Gameplay --out generated
```

The palette describes the operations available to that profile. The public integration points are `cybryd/graph/Graph.h`, `NodalRuntime.h` and `Palette.h`.

## Live editing {#editing}

Grant `ProfileRights::LiveEditing` to contexts whose scripts or graphs may be edited during execution. Applications integrate their own graph editor; CyBryd provides the execution and data model. It does not ship a standalone visual editor.

[Debugging](doc:debugging#dap) can stop interpreted graphs on node IDs. Breakpoints in transpiled graphs do not yet apply source maps to stops. Behavior trees, dialogues, state-machine graph families and latent nodes are not implemented.
