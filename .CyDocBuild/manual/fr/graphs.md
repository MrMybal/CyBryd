---
id: graphs
title: Graphes nodaux
description: Exécuter des graphes et exposer une palette propre au profil.
section: Manuel
parent: runtimes
order: 1
sourceRevision: 2
---

## Exécution {#execution}

`CYBRYD_WITH_GRAPH` active le cœur des graphes et le runtime `nodal`. Les graphes peuvent être interprétés ou transpilés en Luau, avec le même comportement et des diagnostics qui identifient le nœud. Les appels réfléchis respectent le profil sélectionné.

Générez une palette avec l'outil de votre projet :

```sh
cybrydc codegen graph.palette --profile Gameplay --out generated
```

La palette décrit les opérations disponibles pour ce profil. Les points d'intégration publics sont `cybryd/graph/Graph.h`, `NodalRuntime.h` et `Palette.h`.

## Modification à chaud {#editing}

Accordez `ProfileRights::LiveEditing` aux contextes dont les scripts ou graphes peuvent être modifiés pendant l'exécution. L'application intègre son propre éditeur de graphes ; CyBryd fournit l'exécution et le modèle de données. Aucun éditeur visuel autonome n'est livré.

Le [débogage](doc:debugging#dap) peut arrêter les graphes interprétés sur leurs identifiants de nœuds. Les arrêts des graphes transpilés n'appliquent pas encore les correspondances de sources. Les familles d'arbres de comportement, dialogues, machines à états et les nœuds latents ne sont pas implémentés.
