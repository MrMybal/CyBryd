---
id: limitations
title: Limites connues
description: Périmètre de CyBryd 0.2.0 et combinaisons de compilation.
section: Manuel
parent: overview
order: 6
sourceRevision: 2
---

## Prise en charge des runtimes {#limits}

Les fonctions disponibles dépendent du langage et de la plateforme. Consultez les limites ci-dessous avant de choisir un runtime. Le fichier `VERSION.md` présente les changements de la version 0.2.0.

- Luau : ni génération de code natif ni vérification de types Analysis.
- C# : les limites s'appliquent aux points de contrôle ajoutés par son compilateur, pas à l'intérieur d'un seul appel .NET qui ne revient jamais, ni sur les fils que le script démarre ; la mémoire est comptée dans la mesure où elle peut être prouvée ; une récursion s'arrête à la fin de la pile, pas à `maxCallDepth`. Pas de NativeAOT ; Android utilise Mono.
- Langages Lua et graphes : tout nombre est un double. Un entier 64 bits à plus de 2^53 de zéro arrive comme une valeur `Int64`, exacte, qu'un script garde, compare et rend, mais avec laquelle il ne calcule pas.
- Python : code d'éditeur de confiance, sans sandbox ni quotas ; refusé pour les mods et appareils.
- Wasm : ni WAMR AOT ni SDK invité dédié à Zig/AssemblyScript.
- Graphes : ni familles d'arbres de comportement/dialogues/machines à états ni nœuds latents.
- Mods : format de manifeste provisoire, sans mods natifs, signature ou rechargement à chaud.
- Interop : appels synchrones ; C#, AngelScript, Wasm et graphes sont uniquement cibles.
- Débogage : Luau, AngelScript et graphes interprétés ; sans points d'arrêt conditionnels, écriture de variables ou évaluation générale d'expressions.
- Traces : pas d'intégration C# ni de portées provenant de scripts LuaJIT/Python.

## Plateformes {#platforms}

Les notes de version consignent les validations Windows x64, Linux x86_64 et Android arm64-v8a. Linux arm64 et les cibles 32 bits restent non validés. L'intégration VS Code a été exercée via un client DAP, pas dans l'interface VS Code.

Les compilations partagées Linux exigent des archives de dépendances indépendantes de leur position. Le préfixe partagé Linux officiel de CyKive 0.5.0 contient des archives qui ne le sont pas ; recompilez cette dépendance avec `CMAKE_POSITION_INDEPENDENT_CODE=ON` pour cette combinaison. Les compilations partagées Android manquent d'un préfixe de dépendance CySigyr partagé.

## Signaler un problème {#issues}

Consultez le [suivi des problèmes GitHub](https://github.com/MrMybal/CyBryd/issues). Indiquez version de CyBryd, plateforme, compilateur, options CMake activées, runtime et reproduction minimale. Les diagnostics contiennent les chemins de sources et, lorsque disponibles, les lignes ou identifiants de nœuds. Retirez les données privées des rapports.
