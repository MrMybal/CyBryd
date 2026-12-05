---
id: debugging
title: DÃ©bogage et traces
description: Inspecter l'exÃ©cution des scripts avec DAP et CyInsightLib.
section: Manuel
parent: overview
order: 5
sourceRevision: 1
---

## Debug Adapter Protocol {#dap}

Activez `CYBRYD_WITH_DEBUG` pour Luau, AngelScript et les graphes nodaux interprÃ©tÃ©s. Le serveur DAP propose points d'arrÃªt, pas Ã  pas, pause, piles d'appels, variables et surveillance de noms et de champs.

```sh
cybrydc debug --profile Gameplay --stdio --source-root .
```

Utilisez l'outil du projet pour que `Gameplay` et l'API rÃ©flÃ©chie soient enregistrÃ©s. La requÃªte de lancement du client DAP fournit `program` et `entry` ; l'adaptateur charge le script aprÃ¨s la pose des points d'arrÃªt. Une application peut aussi lancer `debug::DapServer` sur un port de boucle locale et accepter une session attachÃ©e.

L'extension de dÃ©veloppement se trouve dans `tools/vscode-cybryd`. Copiez ou liez ce dossier dans le rÃ©pertoire des extensions VS Code, puis rechargez VS Code. Configurez son exÃ©cutable `cybrydc`, le profil et la racine des sources. Son README dÃ©crit lancement et attachement. Les points d'arrÃªt nodaux utilisent la commande d'identifiants de nÅ“uds de l'extension.

Les points d'arrÃªt conditionnels, la modification de variables et l'Ã©valuation gÃ©nÃ©rale d'expressions ne sont pas pris en charge. Utilisez un dÃ©bogueur .NET externe pour C# ou un dÃ©bogueur Python pour Python. LuaJIT et Wasm ne proposent pas de points d'arrÃªt DAP en 0.1.0.

## Traces {#tracing}

`CYBRYD_TRACE` connecte CyBryd au runtime CyInsightLib partagÃ© de l'application. Chargements, appels, diagnostics et statistiques rejoignent sa capture. Les scripts pris en charge par l'intÃ©gration ajoutent des portÃ©es et compteurs via `cy.insight` ; l'interface C++ publique est `cybryd/sdk/Trace.h`.

RÃ©utilisez le paquet ou la cible CyInsightLib de l'application. `CYBRYD_TRACE_FETCH` autorise explicitement son tÃ©lÃ©chargement lorsqu'aucun paquet ne le fournit. Ne crÃ©ez pas de second runtime de capture indÃ©pendant. Les traces C# et les portÃ©es provenant des scripts LuaJIT/Python ne sont pas implÃ©mentÃ©es.
