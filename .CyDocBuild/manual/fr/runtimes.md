---
id: runtimes
title: Choisir un langage
description: Options des runtimes, prÃ©requis et frontiÃ¨res de confiance.
section: Manuel
parent: overview
order: 3
sourceRevision: 1
---

## Langages disponibles {#languages}

| Runtime | Option CMake | DÃ©faut | ExÃ©cution |
| --- | --- | --- | --- |
| Luau | `CYBRYD_WITH_LUAU` | ON | VM isolÃ©e par contexte |
| AngelScript | `CYBRYD_WITH_ANGELSCRIPT` | ON | Moteur par contexte |
| Graphes nodaux | `CYBRYD_WITH_GRAPH` | ON | `nodal`, interprÃ©tÃ© ou transpilÃ© en Luau |
| LuaJIT | `CYBRYD_WITH_LUAJIT` | OFF | Lua 5.1, x64/arm64 |
| WebAssembly | `CYBRYD_WITH_WASM` | OFF | WAMR, Wasm3 ou Wasmtime |
| C# | `CYBRYD_WITH_CSHARP` | OFF | CoreCLR sur desktop, Mono sur Android |
| Python | `CYBRYD_WITH_PYTHON` | OFF | Ã‰diteur et outils de confiance uniquement |

## Luau et AngelScript {#default-languages}

Les deux moteurs sont compilÃ©s depuis les sources incluses. Luau propose l'API rÃ©flÃ©chie, des valeurs mathÃ©matiques immuables et des dÃ©finitions `.d.luau` gÃ©nÃ©rÃ©es. La gÃ©nÃ©ration de code natif et la vÃ©rification de types Analysis ne sont pas incluses ; le dÃ©compte d'instructions utilise des points de contrÃ´le.

Deux exÃ©cutions d'un jeu sont identiques en Luau et en LuaJIT : `math.random` part d'une graine fixe dans chaque contexte, et `pairs` parcourt une table dans le mÃªme ordre. Appelez `math.randomseed` avec votre propre graine pour changer les tirages. L'ordre d'une table dont les clÃ©s sont des tables, des fonctions ou des objets suit leurs adresses.

AngelScript propose les dÃ©clarations `.as` gÃ©nÃ©rÃ©es et la compilation en bytecode. Les deux moteurs exigent du texte source pour les mods non fiables, car ils ne vÃ©rifient pas un bytecode prÃ©compilÃ© arbitraire.

## LuaJIT {#luajit}

La compilation produit LuaJIT et ses outils hÃ´tes, y compris en compilation croisÃ©e. Les scripts ont des environnements sÃ©parÃ©s. Le JIT s'utilise sans budget d'instructions, de temps ou de profondeur d'appel ; les contextes avec budgets utilisent l'interprÃ©teur et un crochet de comptage. La FFI native `ffi` n'est exposÃ©e que si le profil l'autorise. Le chargeur de mods refuse les profils donnant accÃ¨s Ã  la FFI, aux fichiers ou au rÃ©seau.

## WebAssembly {#wasm}

`CYBRYD_WASM_WAMR` et `CYBRYD_WASM_WASM3` valent ON par dÃ©faut ; `CYBRYD_WASM_WASMTIME` vaut OFF. Wasmtime utilise une API C prÃ©compilÃ©e incluse pour Windows x64 et Linux x86_64. Compilez les modules invitÃ©s avec clang compatible wasm32, Rust ou une chaÃ®ne compatible. Les exemples Rust demandent `wasm32-unknown-unknown`.

L'ABI C/C++ est dans `guest/c/cybryd.h` ; le SDK Rust est dans `guest/rust/cybryd`. GÃ©nÃ©rez les bindings invitÃ©s typÃ©s propres au profil. Les limites de mÃ©moire, d'instructions et de temps du contexte tiennent dans les trois moteurs ; une chaÃ®ne rendue par C++ compte dans la mÃ©moire du module tant qu'il ne l'a pas prise. WAMR AOT n'est pas implÃ©mentÃ©.

## C# {#csharp}

La compilation demande le SDK .NET 8 ou plus rÃ©cent (`dotnet` ou `CYBRYD_DOTNET`). Sur desktop, l'exÃ©cution trouve `hostfxr` et CoreCLR dans le runtime installÃ©. Roslyn compile les sources dans l'Ã©diteur ; les appareils chargent des assemblies prÃ©compilÃ©es. Chaque script utilise un `AssemblyLoadContext` collectible pour le rechargement Ã  chaud.

Android utilise le runtime pack Mono du workload Android de .NET, dÃ©ployÃ© avec l'application. Le compilateur ajoute un point de contrÃ´le Ã  chaque boucle, fonction et `goto` : un script qui dÃ©passe sa limite de temps, d'instructions (comptÃ©es en points de contrÃ´le) ou de mÃ©moire s'arrÃªte lÃ , et une rÃ©cursion s'arrÃªte avant que la pile soit pleine. Compilez les assemblys avec `cybrydc` : un assembly produit par un autre compilateur n'est contrÃ´lÃ© que lÃ  oÃ¹ il appelle C++, et un avertissement le dit Ã  son chargement. Utilisez un dÃ©bogueur .NET. `examples/csharp` montre un script pilotant un objet C++ et son signal.

## Python {#python}

CMake trouve CPython 3.10+ et ses en-tÃªtes d'intÃ©gration (`Python3_ROOT_DIR` permet de le choisir). Python lie l'interprÃ©teur installÃ© et n'est pas inclus dans les sources. Les fichiers `.pyc` demandent la mÃªme version mineure de CPython. L'API du profil apparaÃ®t sous `cyngine` ; la bibliothÃ¨que standard et les paquets installÃ©s restent disponibles.

Python n'a ni sandbox ni quotas appliquÃ©s. Il est refusÃ© sous Android, dans les compilations shipping sans mÃ©tadonnÃ©es d'Ã©diteur et pour tous les mods. `python::editorProfile()` accorde les droits d'Ã©diteur et de modification Ã  chaud ; `examples/python` illustre l'automatisation d'assets et un rapport de compilation.
