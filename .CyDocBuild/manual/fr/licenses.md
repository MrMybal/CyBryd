---
id: licenses
title: Licences
description: CyBryd et les licences de ses composants optionnels.
section: Manuel
parent: overview
order: 7
sourceRevision: 2
---

## CyBryd {#license}

CyBryd est sous licence MIT, copyright 2026 MrMybal CyberAlien. Conservez la licence complète fournie avec la bibliothèque. Les composants tiers gardent leurs propres conditions.

## Composants {#components}

| Composant | Licence | Périmètre |
| --- | --- | --- |
| CySokl 0.4.0, CySigyr 0.2.2 | MIT | Paquets C++ requis, distribués séparément |
| CySkalyr 0.12.0, CyKive 0.5.0 | MIT | Dépendances si activées par le paquet CySigyr |
| Luau 0.748 | MIT, avec les notices du code dérivé de Lua | Runtime par défaut |
| AngelScript 2.39.0 | zlib | Runtime par défaut et extensions sélectionnées |
| LuaJIT 2.1.1795877850 | MIT, avec les notices du code dérivé de Lua | Runtime optionnel |
| WAMR 2.4.6 | Apache-2.0 avec exception LLVM | Moteur Wasm optionnel ; conserver ses attributions |
| Wasm3 0.9.0 | MIT | Moteur Wasm optionnel |
| Wasmtime 51.0.0 | Apache-2.0 avec exception LLVM | Moteur Wasm précompilé optionnel |
| .NET / Roslyn | MIT et notices de distribution | Hôte/compilateur C# optionnel ; pack Mono si déployé |
| CPython 3.10+ | PSF-2.0 et notices de distribution | Interpréteur d'éditeur optionnel |
| CyInsightLib 0.1.1 | MIT | Traces optionnelles, runtime partagé |
| CyDoc 0.2.0 | MIT | Lecteur et génération de documentation |
| marked, PrismJS, esbuild | MIT | Dépendances de génération de documentation |

Le fichier racine `THIRD_PARTY_NOTICES.md` et les notices de `third_party/` détaillent les conditions des moteurs et leurs sources amont. Pour redistribuer .NET ou CPython, conservez aussi les notices de ces distributions. L'export documentaire inclut les licences du générateur et de ses dépendances sous `DocData/licenses/`. Ce tableau est un index, pas un remplacement des notices complètes.
