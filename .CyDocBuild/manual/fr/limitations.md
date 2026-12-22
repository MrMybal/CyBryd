---
id: limitations
title: Limites connues
description: PÃ©rimÃ¨tre de CyBryd 0.1.0 et combinaisons de compilation.
section: Manuel
parent: overview
order: 6
sourceRevision: 1
---

## PremiÃ¨re version {#limits}

La version 0.1.0 est la premiÃ¨re livraison, couvrant les phases P0 Ã  P11. Elle ne promet pas toutes les capacitÃ©s de chaque runtime sur chaque plateforme. Le fichier source `VERSION.md` contient l'historique complet.

- Luau : ni gÃ©nÃ©ration de code natif ni vÃ©rification de types Analysis.
- C# : les limites s'appliquent aux points de contrÃ´le ajoutÃ©s par son compilateur, pas Ã  l'intÃ©rieur d'un seul appel .NET qui ne revient jamais, ni sur les fils que le script dÃ©marre ; la mÃ©moire est comptÃ©e dans la mesure oÃ¹ elle peut Ãªtre prouvÃ©e ; une rÃ©cursion s'arrÃªte Ã  la fin de la pile, pas Ã  `maxCallDepth`. Pas de NativeAOT ; Android utilise Mono.
- Langages Lua et graphes : tout nombre est un double. Un entier 64 bits Ã  plus de 2^53 de zÃ©ro arrive comme une valeur `Int64`, exacte, qu'un script garde, compare et rend, mais avec laquelle il ne calcule pas.
- Python : code d'Ã©diteur de confiance, sans sandbox ni quotas ; refusÃ© pour les mods et appareils.
- Wasm : ni WAMR AOT ni SDK invitÃ© dÃ©diÃ© Ã  Zig/AssemblyScript.
- Graphes : ni familles d'arbres de comportement/dialogues/machines Ã  Ã©tats ni nÅ“uds latents.
- Mods : format de manifeste provisoire, sans mods natifs, signature ou rechargement Ã  chaud.
- Interop : appels synchrones ; C#, AngelScript, Wasm et graphes sont uniquement cibles.
- DÃ©bogage : Luau, AngelScript et graphes interprÃ©tÃ©s ; sans points d'arrÃªt conditionnels, Ã©criture de variables ou Ã©valuation gÃ©nÃ©rale d'expressions.
- Traces : pas d'intÃ©gration C# ni de portÃ©es provenant de scripts LuaJIT/Python.

## Plateformes {#platforms}

Les notes de version consignent les validations Windows x64, Linux x86_64 et Android arm64-v8a. Linux arm64 et les cibles 32 bits restent non validÃ©s. L'intÃ©gration VS Code a Ã©tÃ© exercÃ©e via un client DAP, pas dans l'interface VS Code.

Les compilations partagÃ©es Linux exigent des archives de dÃ©pendances indÃ©pendantes de leur position. Le prÃ©fixe partagÃ© Linux officiel de CyKive 0.5.0 contient des archives qui ne le sont pas ; recompilez cette dÃ©pendance avec `CMAKE_POSITION_INDEPENDENT_CODE=ON` pour cette combinaison. Les compilations partagÃ©es Android manquent d'un prÃ©fixe de dÃ©pendance CySigyr partagÃ©.

## Signaler un problÃ¨me {#issues}

Consultez le [suivi des problÃ¨mes GitHub](https://github.com/MrMybal/CyBryd/issues). Indiquez version de CyBryd, plateforme, compilateur, options CMake activÃ©es, runtime et reproduction minimale. Les diagnostics contiennent les chemins de sources et, lorsque disponibles, les lignes ou identifiants de nÅ“uds. Retirez les donnÃ©es privÃ©es des rapports.
