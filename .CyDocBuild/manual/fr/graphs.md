---
id: graphs
title: Graphes nodaux
description: ExÃ©cuter des graphes et exposer une palette propre au profil.
section: Manuel
parent: runtimes
order: 1
sourceRevision: 1
---

## ExÃ©cution {#execution}

`CYBRYD_WITH_GRAPH` active le cÅ“ur des graphes et le runtime `nodal`. Les graphes peuvent Ãªtre interprÃ©tÃ©s ou transpilÃ©s en Luau, avec le mÃªme comportement et des diagnostics qui identifient le nÅ“ud. Les appels rÃ©flÃ©chis respectent le profil sÃ©lectionnÃ©.

GÃ©nÃ©rez une palette avec l'outil de votre projet :

```sh
cybrydc codegen graph.palette --profile Gameplay --out generated
```

La palette dÃ©crit les opÃ©rations disponibles pour ce profil. Les points d'intÃ©gration publics sont `cybryd/graph/Graph.h`, `NodalRuntime.h` et `Palette.h`.

## Modification Ã  chaud {#editing}

Accordez `ProfileRights::LiveEditing` aux contextes dont les scripts ou graphes peuvent Ãªtre modifiÃ©s pendant l'exÃ©cution. L'application intÃ¨gre son propre Ã©diteur de graphes ; CyBryd fournit l'exÃ©cution et le modÃ¨le de donnÃ©es. Aucun Ã©diteur visuel autonome n'est livrÃ©.

Le [dÃ©bogage](doc:debugging#dap) peut arrÃªter les graphes interprÃ©tÃ©s sur leurs identifiants de nÅ“uds. Les arrÃªts des graphes transpilÃ©s n'appliquent pas encore les correspondances de sources. Les familles d'arbres de comportement, dialogues, machines Ã  Ã©tats et les nÅ“uds latents ne sont pas implÃ©mentÃ©s.
