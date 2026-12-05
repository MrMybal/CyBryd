---
id: licenses
title: Licences
description: CyBryd et les licences de ses composants optionnels.
section: Manuel
parent: overview
order: 7
sourceRevision: 1
---

## CyBryd {#license}

CyBryd est sous licence MIT, copyright 2026 MrMybal CyberAlien. Conservez la licence complÃ¨te fournie avec la bibliothÃ¨que. Les composants tiers gardent leurs propres conditions.

## Composants {#components}

| Composant | Licence | PÃ©rimÃ¨tre |
| --- | --- | --- |
| CySokl 0.3.1, CySigyr 0.2.1 | MIT | Paquets C++ requis, distribuÃ©s sÃ©parÃ©ment |
| CySkalyr 0.12.0, CyKive 0.5.0 | MIT | DÃ©pendances si activÃ©es par le paquet CySigyr |
| Luau 0.748 | MIT, avec les notices du code dÃ©rivÃ© de Lua | Runtime par dÃ©faut |
| AngelScript 2.39.0 | zlib | Runtime par dÃ©faut et extensions sÃ©lectionnÃ©es |
| LuaJIT 2.1.1795877850 | MIT, avec les notices du code dÃ©rivÃ© de Lua | Runtime optionnel |
| WAMR 2.4.6 | Apache-2.0 avec exception LLVM | Moteur Wasm optionnel ; conserver ses attributions |
| Wasm3 0.9.0 | MIT | Moteur Wasm optionnel |
| Wasmtime 51.0.0 | Apache-2.0 avec exception LLVM | Moteur Wasm prÃ©compilÃ© optionnel |
| .NET / Roslyn | MIT et notices de distribution | HÃ´te/compilateur C# optionnel ; pack Mono si dÃ©ployÃ© |
| CPython 3.10+ | PSF-2.0 et notices de distribution | InterprÃ©teur d'Ã©diteur optionnel |
| CyInsightLib 0.1.1 | MIT | Traces optionnelles, runtime partagé |
| CyDoc 0.2.0 | MIT | Lecteur et gÃ©nÃ©ration de documentation |
| marked, PrismJS, esbuild | MIT | DÃ©pendances de gÃ©nÃ©ration de documentation |

Le fichier racine `THIRD_PARTY_NOTICES.md` et les notices de `third_party/` dÃ©taillent les conditions des moteurs et leurs sources amont. Pour redistribuer .NET ou CPython, conservez aussi les notices de ces distributions. L'export documentaire inclut les licences du gÃ©nÃ©rateur et de ses dÃ©pendances sous `DocData/licenses/`. Ce tableau est un index, pas un remplacement des notices complÃ¨tes.
