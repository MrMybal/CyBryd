# CyBryd

[English](README.md)

**CyBryd** est la couche de scripting de l'écosystème **Cyngine**. Elle expose les types réfléchis par
[CySigyr](https://github.com/MrMybal/CySigyr) à plusieurs langages de script à la fois, à partir d'une
seule déclaration C++, et chaque projet choisit les langages qu'il prend en charge.

> **État : 0.1.0, la première version (phases P0 à P11 du plan).** Le cœur (hôte, bibliothèques et profils d'API, handles d'objets, binder), la suite de
> conformance et six langages sont en place : **Luau** (`CYBRYD_WITH_LUAU`, activé par défaut, avec les valeurs
> mathématiques et les définitions `.d.luau` générées par profil), **AngelScript** (`CYBRYD_WITH_ANGELSCRIPT`, activé
> par défaut, avec le bytecode et les déclarations `.as` générées par profil) et **WebAssembly** (`CYBRYD_WITH_WASM`,
> désactivé par défaut : modules compilés par clang, Rust et d'autres chaînes, exécutés par WAMR, Wasm3 ou Wasmtime
> derrière une même interface, une instance par script, l'ABI CyBryd dans [guest/c/cybryd.h](guest/c/cybryd.h), des
> SDK invités C/C++ et Rust et des bindings invités typés générés par profil) et **C#** (`CYBRYD_WITH_CSHARP`,
> désactivé par défaut : CoreCLR sur desktop via `hostfxr`, Mono sur Android, un `AssemblyLoadContext` collectible par
> script pour le hot-reload, sources compilées par le Roslyn du SDK dans l'éditeur et assemblies sur les appareils,
> bindings typés avec `cybrydc codegen cs.guest` ; [CSharpRuntime.h](include/cybryd/csharp/CSharpRuntime.h)) et
> **LuaJIT** (`CYBRYD_WITH_LUAJIT`, désactivé par défaut, x64 et arm64 : scripts Lua 5.1, un environnement isolé par
> script, le compilateur JIT pour les contextes sans budget et l'interpréteur aux budgets exacts sinon, `ffi`
> seulement pour les profils qui autorisent la FFI native ; [LuaJitRuntime.h](include/cybryd/luajit/LuaJitRuntime.h))
> et, pour l'éditeur seulement, **Python** (`CYBRYD_WITH_PYTHON`, désactivé par défaut : le CPython de la machine et
> tout son écosystème, l'API du profil en module `cyngine`, un profil `Editor` pour l'automatisation, l'import
> d'assets et les builds, sans sandbox, refusé pour les builds shipping et Android et par le chargeur de mods ;
> [PythonRuntime.h](include/cybryd/python/PythonRuntime.h)).
> Ils se lient côte à côte dans un même binaire, Luau et LuaJIT compris, et avec **Interop** (`CYBRYD_WITH_INTEROP`,
> désactivé par défaut) les scripts appellent les exports des scripts que l'hôte publie, d'un langage à l'autre
> (`Interop.find("inventory", "addItem")` depuis Luau, LuaJIT ou Python, vers un script de n'importe quel runtime),
> avec seulement des valeurs et des handles d'objets, le profil de l'appelant vérifié
> ([Interop.h](include/cybryd/interop/Interop.h)). Les cibles de génération sont enregistrables, l'outil **`cybrydc`** compile les scripts et les exécute, et
> les **bindings statiques** (appels C++ sans `Variant`, générés au build par `cybryd_add_static_bindings()`) donnent
> les mêmes résultats que le chemin dynamique.
> Les runtimes se chargent en **plugins** derrière un descripteur C qui refuse proprement un build incompatible
> ([Plugin.h](include/cybryd/core/Plugin.h)), et les **mods** (`mod.cybryd.json`) s'exécutent isolés, une VM ou une
> instance par mod sous le profil accordé par l'hôte ([Mod.h](include/cybryd/core/Mod.h), `cybrydc mod check`).
> Les **graphes nodaux** (`CYBRYD_WITH_GRAPH`, activé par défaut) s'exécutent dans le runtime `nodal`, interprétés ou
> transpilés en Luau avec le même comportement, des erreurs qui pointent leur nœud, et se modifient pendant que le
> jeu tourne ([Graph.h](include/cybryd/graph/Graph.h), [NodalRuntime.h](include/cybryd/graph/NodalRuntime.h) ; la
> palette de nœuds d'un profil avec `cybrydc codegen graph.palette`).
> Les scripts Luau, AngelScript et les graphes se **déboguent** depuis VS Code ou tout client DAP
> (`CYBRYD_WITH_DEBUG` : [DapServer.h](include/cybryd/debug/DapServer.h), `cybrydc debug`,
> [tools/vscode-cybryd](tools/vscode-cybryd)) : points d'arrêt, pas à pas, pause, piles d'appels, variables et
> espions, pendant que l'application continue de tourner ; avec `CYBRYD_TRACE`, leurs appels, chargements,
> statistiques et diagnostics vont dans la capture CyInsightLib de l'application, et les scripts ajoutent leurs
> propres portées et compteurs via `cy.insight` ([Trace.h](include/cybryd/sdk/Trace.h)).
> Voir [docs/Architecture.md](docs/Architecture.md), [docs/ExecutionPlan.md](docs/ExecutionPlan.md) et
> [VERSION.md](VERSION.md) (contenu de la 0.1.0 et ses limites connues).

- Licence : MIT. Plateformes : Windows x64, Linux x64, Android arm64. C++20, CMake 3.24+.
- Dépend de CySokl 0.3.1 et CySigyr 0.2.1 (validé avec CySkalyr 0.12.0 et CyKive 0.5.0).

## Compiler

```sh
python scripts/build.py                 # Release, tests, ctest (Windows : trouve Visual Studio seul)
python scripts/build.py --asan          # AddressSanitizer (clang-cl sous Windows)
python scripts/build.py -D CYBRYD_WITH_LUAU=OFF   # sans Luau
python scripts/build.py -D CYBRYD_WITH_ANGELSCRIPT=OFF   # sans AngelScript
python scripts/build.py -D CYBRYD_WITH_WASM=ON -D CYBRYD_WASM_WASMTIME=ON   # Wasm : WAMR, Wasm3 et Wasmtime
python scripts/build.py -D CYBRYD_WITH_CSHARP=ON   # C# (SDK .NET 8 ou plus récent)
python scripts/build.py -D CYBRYD_WITH_LUAJIT=ON   # LuaJIT (x64 et arm64)
python scripts/build.py -D CYBRYD_WITH_PYTHON=ON   # Python, éditeur seulement (CPython 3.10+ avec ses en-têtes)
python scripts/build.py -D CYBRYD_WITH_INTEROP=ON   # appels entre scripts de runtimes différents
python3 scripts/build.py --compiler g++   # Linux (aussi clang++), dépendances de build/install-linux[-shared]
python scripts/build_android.py --run-tests   # Android arm64-v8a (NDK), tests exécutés sur l'appareil par adb
```

`scripts/build_android.py` prend les dépendances dans les préfixes `build/install-android-arm64-v8a` et le NDK le plus
récent du SDK Android. Les tests génèrent du code au build : le script construit d'abord ces générateurs pour l'hôte
(`--host-build`, passé en `CYBRYD_HOST_TOOLS_DIR`), et les tests lisent leurs données dans le dossier de l'appareil
`CYBRYD_TEST_DATA_ROOT` (`/data/local/tmp/cybryd`), que `--run-tests` remplit puis supprime (sauf `--keep`).

Les moteurs Wasm se choisissent avec `CYBRYD_WASM_WAMR` (ON), `CYBRYD_WASM_WASM3` (ON) et `CYBRYD_WASM_WASMTIME`
(OFF, API C précompilée, Windows x64 et Linux). Les tests Wasm compilent leurs modules invités au build : clang avec
la cible wasm32 (une version LLVM officielle) et, pour le module Rust, rustc avec `wasm32-unknown-unknown`.

Le C# demande le SDK .NET 8 ou plus récent pour compiler (`dotnet`, ou `CYBRYD_DOTNET`) : il produit `CyBryd.dll`
(l'API des scripts et le pont) et `CyBryd.Compiler.dll` (Roslyn) dans `<build>/csharp`, installés dans
`<bindir>/csharp`. Exécuter des scripts C# demande un runtime .NET 8 ou plus récent sur desktop. Sur Android, le
runtime est Mono, tiré du runtime pack .NET 8 du workload Android du SDK (`dotnet workload install android`), copié
dans `csharp/runtime` et déployé avec l'application ; les appareils chargent des assemblies compilées à l'avance
(`cybrydc compile --runtime csharp`). Les scripts C# sont du code de confiance (pas de quotas d'instructions ni de
mémoire) et se déboguent en attachant un débogueur .NET.

LuaJIT est compilé depuis `third_party/luajit` par CMake : ses outils de build (minilua, buildvm) sont compilés pour
la machine de build, y compris en compilation croisée (`CYBRYD_LUAJIT_HOST_C_COMPILER` désigne leur compilateur ;
par défaut celui de la cible en natif, sinon un compilateur trouvé sur la machine). Un contexte avec un budget
d'instructions, de temps ou de profondeur d'appel tourne dans l'interpréteur de LuaJIT avec un crochet de comptage,
ses budgets tiennent donc ; un contexte sans budget exécute du code compilé.

Python se lie au CPython 3.10 ou plus récent trouvé par CMake (`Python3_ROOT_DIR` en choisit un ; sous Linux, le
paquet `python3-dev`) : un éditeur qui exécute des scripts Python a besoin de ce CPython, et ses `.pyc` ne se
chargent que sur la même version mineure. CMake refuse `CYBRYD_WITH_PYTHON` pour Android et contre un CySigyr
compilé sans métadonnées éditeur. Les scripts Python sont du code de confiance : ni sandbox, ni quotas, jamais de
mods.

`CYBRYD_PLUGINS` (ON) active le chargement dynamique de plugins (en build partagé, chaque runtime est aussi produit
en module plugin) ; `CYBRYD_ALLOW_NATIVE_MODS` (OFF) est réservé aux mods natifs, pas encore implémentés.

Les dépendances viennent des préfixes d'installation officiels des dépôts voisins
(`../CySokl/build/install`, `../CySigyr/build/install`, ...) ou de `CMAKE_PREFIX_PATH`.

Un projet construit son propre `cybrydc` avec sa réflexion (voir `include/cybryd/cybrydc/Cybrydc.h`), puis :

```cmake
cybryd_add_static_bindings(MyGame GENERATOR mygame_cybrydc PROFILE Gameplay LIBRARIES cy.math)
```
