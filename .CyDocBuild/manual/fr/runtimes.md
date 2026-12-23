---
id: runtimes
title: Choisir un langage
description: Options des runtimes, prérequis et frontières de confiance.
section: Manuel
parent: overview
order: 3
sourceRevision: 2
---

## Langages disponibles {#languages}

| Runtime | Option CMake | Défaut | Exécution |
| --- | --- | --- | --- |
| Luau | `CYBRYD_WITH_LUAU` | ON | VM isolée par contexte |
| AngelScript | `CYBRYD_WITH_ANGELSCRIPT` | ON | Moteur par contexte |
| Graphes nodaux | `CYBRYD_WITH_GRAPH` | ON | `nodal`, interprété ou transpilé en Luau |
| LuaJIT | `CYBRYD_WITH_LUAJIT` | OFF | Lua 5.1, x64/arm64 |
| WebAssembly | `CYBRYD_WITH_WASM` | OFF | WAMR, Wasm3 ou Wasmtime |
| C# | `CYBRYD_WITH_CSHARP` | OFF | CoreCLR sur desktop, Mono sur Android |
| Python | `CYBRYD_WITH_PYTHON` | OFF | Éditeur et outils de confiance uniquement |

## Luau et AngelScript {#default-languages}

Les deux moteurs sont compilés depuis les sources incluses. Luau propose l'API réfléchie, des valeurs mathématiques immuables et des définitions `.d.luau` générées. La génération de code natif et la vérification de types Analysis ne sont pas incluses ; le décompte d'instructions utilise des points de contrôle.

Deux exécutions d'un jeu sont identiques en Luau et en LuaJIT : `math.random` part d'une graine fixe dans chaque contexte, et `pairs` parcourt une table dans le même ordre. Appelez `math.randomseed` avec votre propre graine pour changer les tirages. L'ordre d'une table dont les clés sont des tables, des fonctions ou des objets suit leurs adresses.

AngelScript propose les déclarations `.as` générées et la compilation en bytecode. Les deux moteurs exigent du texte source pour les mods non fiables, car ils ne vérifient pas un bytecode précompilé arbitraire.

## LuaJIT {#luajit}

La compilation produit LuaJIT et ses outils hôtes, y compris en compilation croisée. Les scripts ont des environnements séparés. Le JIT s'utilise sans budget d'instructions, de temps ou de profondeur d'appel ; les contextes avec budgets utilisent l'interpréteur et un crochet de comptage. La FFI native `ffi` n'est exposée que si le profil l'autorise. Le chargeur de mods refuse les profils donnant accès à la FFI, aux fichiers ou au réseau.

## WebAssembly {#wasm}

`CYBRYD_WASM_WAMR` et `CYBRYD_WASM_WASM3` valent ON par défaut ; `CYBRYD_WASM_WASMTIME` vaut OFF. Wasmtime utilise une API C précompilée incluse pour Windows x64 et Linux x86_64. Compilez les modules invités avec clang compatible wasm32, Rust ou une chaîne compatible. Les exemples Rust demandent `wasm32-unknown-unknown`.

L'ABI C/C++ est dans `guest/c/cybryd.h` ; le SDK Rust est dans `guest/rust/cybryd`. Générez les bindings invités typés propres au profil. Les limites de mémoire, d'instructions et de temps du contexte tiennent dans les trois moteurs ; une chaîne rendue par C++ compte dans la mémoire du module tant qu'il ne l'a pas prise. WAMR AOT n'est pas implémenté.

## C# {#csharp}

La compilation demande le SDK .NET 8 ou plus récent (`dotnet` ou `CYBRYD_DOTNET`). Sur desktop, l'exécution trouve `hostfxr` et CoreCLR dans le runtime installé. Roslyn compile les sources dans l'éditeur ; les appareils chargent des assemblies précompilées. Chaque script utilise un `AssemblyLoadContext` collectible pour le rechargement à chaud.

Android utilise le runtime pack Mono du workload Android de .NET, déployé avec l'application. Le compilateur ajoute un point de contrôle à chaque boucle, fonction et `goto` : un script qui dépasse sa limite de temps, d'instructions (comptées en points de contrôle) ou de mémoire s'arrête là, et une récursion s'arrête avant que la pile soit pleine. Compilez les assemblys avec `cybrydc` : un assembly produit par un autre compilateur n'est contrôlé que là où il appelle C++, et un avertissement le dit à son chargement. Utilisez un débogueur .NET. `examples/csharp` montre un script pilotant un objet C++ et son signal.

## Python {#python}

CMake trouve CPython 3.10+ et ses en-têtes d'intégration (`Python3_ROOT_DIR` permet de le choisir). Python lie l'interpréteur installé et n'est pas inclus dans les sources. Les fichiers `.pyc` demandent la même version mineure de CPython. L'API du profil apparaît sous `cyngine` ; la bibliothèque standard et les paquets installés restent disponibles.

Python n'a ni sandbox ni quotas appliqués. Il est refusé sous Android, dans les compilations shipping sans métadonnées d'éditeur et pour tous les mods. `python::editorProfile()` accorde les droits d'éditeur et de modification à chaud ; `examples/python` illustre l'automatisation d'assets et un rapport de compilation.
