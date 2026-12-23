---
id: debugging
title: Débogage et traces
description: Inspecter l'exécution des scripts avec DAP et CyInsightLib.
section: Manuel
parent: overview
order: 5
sourceRevision: 2
---

## Debug Adapter Protocol {#dap}

Activez `CYBRYD_WITH_DEBUG` pour Luau, AngelScript et les graphes nodaux interprétés. Le serveur DAP propose points d'arrêt, pas à pas, pause, piles d'appels, variables et surveillance de noms et de champs.

```sh
cybrydc debug --profile Gameplay --stdio --source-root .
```

Utilisez l'outil du projet pour que `Gameplay` et l'API réfléchie soient enregistrés. La requête de lancement du client DAP fournit `program` et `entry` ; l'adaptateur charge le script après la pose des points d'arrêt. Une application peut aussi lancer `debug::DapServer` sur un port de boucle locale et accepter une session attachée.

L'extension de développement se trouve dans `tools/vscode-cybryd`. Copiez ou liez ce dossier dans le répertoire des extensions VS Code, puis rechargez VS Code. Configurez son exécutable `cybrydc`, le profil et la racine des sources. Son README décrit lancement et attachement. Les points d'arrêt nodaux utilisent la commande d'identifiants de nœuds de l'extension.

Les points d'arrêt conditionnels, la modification de variables et l'évaluation générale d'expressions ne sont pas pris en charge. Utilisez un débogueur .NET externe pour C# ou un débogueur Python pour Python. LuaJIT et Wasm ne proposent pas de points d'arrêt DAP en 0.1.0.

## Traces {#tracing}

`CYBRYD_TRACE` connecte CyBryd au runtime CyInsightLib partagé de l'application. Chargements, appels, diagnostics et statistiques rejoignent sa capture. Les scripts pris en charge par l'intégration ajoutent des portées et compteurs via `cy.insight` ; l'interface C++ publique est `cybryd/sdk/Trace.h`.

Réutilisez le paquet ou la cible CyInsightLib de l'application. `CYBRYD_TRACE_FETCH` autorise explicitement son téléchargement lorsqu'aucun paquet ne le fournit. Ne créez pas de second runtime de capture indépendant. Les traces C# et les portées provenant des scripts LuaJIT/Python ne sont pas implémentées.
