<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/fr/overview">Manuel local</a><br>
      <a href="https://github.com/MrMybal/CyBryd">Dépôt</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle">
      <strong>CyBryd</strong>
    </td>
    <td width="300" align="right" valign="top">
      <p><sub>Licence</sub><br><a href="LICENSE"><strong>MIT</strong></a></p>
      <p><sub>Version</sub><br><a href="VERSION.md"><strong>0.2.0</strong></a><br><strong>Corrections du moteur</strong></p>
      <sub>Windows x64 · Linux x64 · Android arm64</sub>
    </td>
  </tr>
</table>

<h1 align="center">CyBryd</h1>

**CyBryd** est la couche de scripting de l'écosystème **Cyngine**, destinée aux développeurs de jeux, d'éditeurs et d'outils C++. Une déclaration de type réfléchie avec [CySigyr](https://github.com/MrMybal/CySigyr) expose la même API à plusieurs langages ; chaque application choisit ses runtimes.

> **0.2.0 · Corrections du moteur** — Les phases P0 à P11 sont implémentées ; la 0.2.0 reprend ce que Cyngine a corrigé dans sa copie. Consultez les [changements et limites connues](VERSION.md) et le [suivi des problèmes](https://github.com/MrMybal/CyBryd/issues) avant intégration.

## Utiliser CyBryd

Déclarez les types avec CySigyr, regroupez l'API en bibliothèques versionnées et accordez aux profils les bibliothèques, droits et limites nécessaires. Un `BrydHost` enregistre les runtimes et charge chaque script sous le profil choisi.

- **Langages** : Luau, AngelScript et graphes nodaux par défaut ; LuaJIT, WebAssembly (WAMR, Wasm3, Wasmtime), C# et Python en option. Python est réservé à l'éditeur et aux outils ; C# et Python exécutent du code de confiance.
- **Bindings** : définitions d'éditeur, SDK invités C/C++ et Rust, bindings C# et Python, appels statiques C++ générés au build.
- **Contenu** : plugins de runtime, mods isolés par contexte, graphes interprétés ou transpilés en Luau et modification à chaud selon les droits du profil.
- **Outils** : `cybrydc`, débogage DAP de Luau/AngelScript/graphes, traces CyInsightLib et appels synchrones entre exports de scripts avec Interop.

Le [manuel bilingue](Documentation/Documentation.html#/fr/overview) couvre compilation, profils, runtimes, génération, mods, graphes et intégration. Après récupération des sources, ouvrez **`Documentation/Documentation.html`** directement, en conservant `DocData/` à côté ; aucun serveur n'est nécessaire. GitHub affiche le fichier HTML comme une source, sans exécuter le lecteur.

---

## Installation

La bibliothèque se compile depuis les sources. Prérequis : **C++20**, **CMake 3.24+**, **Python 3**, paquets CMake installés de **CySokl 0.4.0** et **CySigyr 0.2.2**, avec les bindings de script. Les paquets de référence utilisent aussi CySkalyr 0.12.1 et CyKive 0.5.0.

Les notes de version consignent les validations Windows x64, Linux x86_64 et Android arm64-v8a. Les combinaisons partagées Linux/Android et les autres limites sont détaillées dans [VERSION.md](VERSION.md).

## Sources et compilation

```sh
git clone https://github.com/MrMybal/CyBryd.git
cd CyBryd
python scripts/build.py --install-prefix build/install
```

Le script trouve les dépendances dans les préfixes installés des dépôts voisins, configure, compile et lance les tests. `--prefix` ou `CYBRYD_DEPS_PREFIX` sélectionne un préfixe unique. L'intégration utilise `find_package(CyBryd 0.2 CONFIG REQUIRED)` et `CyBryd::CyBryd`.

<details>
<summary>Options de compilation, runtimes et plateformes</summary>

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
(`cybrydc compile --runtime csharp`). Les scripts C# sont du code de confiance, tenu à ses limites de temps,
d'instructions et de mémoire par des points de contrôle que le compilateur ajoute ; ils se déboguent en attachant un
débogueur .NET.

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

</details>

---

## Licence

CyBryd est sous [licence MIT](LICENSE). Conservez les [notices complètes des composants tiers](THIRD_PARTY_NOTICES.md) et les textes fournis par chaque dépendance.

| Bibliothèque · source | Licence · conditions | Utilisation / périmètre |
| --- | --- | --- |
| [CySokl 0.4.0](https://github.com/MrMybal/CySokl), [CySigyr 0.2.2](https://github.com/MrMybal/CySigyr) | [MIT](THIRD_PARTY_NOTICES.md) | Paquets C++ requis, distribués séparément |
| [CySkalyr 0.12.0](https://github.com/MrMybal/CySkalyr), [CyKive 0.5.0](https://github.com/MrMybal/CyKive) | MIT | Dépendances selon la configuration de CySigyr |
| [Luau 0.748](https://github.com/luau-lang/luau) | [MIT](third_party/luau/LICENSE.txt) · [Lua](third_party/luau/lua_LICENSE.txt) | Runtime par défaut |
| [AngelScript 2.39.0](https://www.angelcode.com/angelscript/) | [zlib](third_party/angelscript/LICENSE.txt) | Runtime par défaut et extensions sélectionnées |
| [LuaJIT 2.1.1795877850](https://github.com/LuaJIT/LuaJIT) | [MIT / Lua](third_party/luajit/COPYRIGHT) | Runtime optionnel |
| [WAMR 2.4.6](https://github.com/bytecodealliance/wasm-micro-runtime) | [Apache-2.0 + LLVM](third_party/wamr/LICENSE) · [Attributions](third_party/wamr/ATTRIBUTIONS.md) | Moteur Wasm optionnel |
| [Wasm3 0.9.0](https://github.com/wasm3/wasm3) | [MIT](third_party/wasm3/LICENSE) | Moteur Wasm optionnel |
| [Wasmtime 51.0.0](https://github.com/bytecodealliance/wasmtime) | [Apache-2.0 + LLVM](third_party/wasmtime/LICENSE) | Moteur Wasm précompilé optionnel |
| [.NET / Roslyn](https://github.com/dotnet/runtime) | [MIT et notices](THIRD_PARTY_NOTICES.md) | Hôte C# et compilateur optionnels ; pack Mono sur Android |
| [CPython 3.10+](https://github.com/python/cpython) | [PSF-2.0](THIRD_PARTY_NOTICES.md) | Interpréteur optionnel, éditeur uniquement |
| [CyInsightLib 0.1.1](https://github.com/MrMybal/CyInsightLib) | [MIT](THIRD_PARTY_NOTICES.md) | Traces optionnelles ; runtime partagé par le processus |
| [CyDoc 0.2.0](https://github.com/MrMybal/CyDoc/tree/v0.2.0) | [MIT](Documentation/DocData/licenses/cydoc.txt) | Lecteur et génération de documentation |
| [marked](https://github.com/markedjs/marked), [PrismJS](https://github.com/PrismJS/prism), [esbuild](https://github.com/evanw/esbuild) | [MIT](Documentation/DocData/licenses/) | Génération de documentation uniquement |

Ce tableau est un index des licences, sans remplacer les notices complètes.

## Références

- [Manuel](Documentation/Documentation.html#/fr/overview)
- [Architecture](docs/Architecture.md)
- [Plan de conception](docs/ExecutionPlan.md)
- [Notes de version](VERSION.md)
- [Dépôt et problèmes](https://github.com/MrMybal/CyBryd)
