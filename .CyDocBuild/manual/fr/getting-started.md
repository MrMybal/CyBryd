---
id: getting-started
title: Compiler et intÃ©grer
description: Installer les dÃ©pendances et lier votre application C++.
section: Manuel
parent: overview
order: 1
sourceRevision: 1
---

## PrÃ©requis {#requirements}

Utilisez un compilateur C++20, CMake 3.24+ et Python 3 pour le script de compilation. Installez les paquets CMake de CySokl 0.3.1 et CySigyr 0.2.1, avec les bindings de script activÃ©s. Si CySigyr a Ã©tÃ© compilÃ© avec CySkalyr ou CyKive, fournissez aussi ces paquets ; les versions de rÃ©fÃ©rence sont respectivement 0.12.0 et 0.5.0.

Le script utilise les prÃ©fixes `build/install` des dÃ©pÃ´ts voisins sous Windows et `build/install-linux` sous Linux. Les compilations partagÃ©es utilisent les prÃ©fixes correspondants suffixÃ©s `-shared`. `--prefix` ou `CYBRYD_DEPS_PREFIX` sÃ©lectionne un prÃ©fixe unique contenant toutes les dÃ©pendances. Une compilation CMake directe peut utiliser `CMAKE_PREFIX_PATH`.

## Compiler {#build}

```sh
git clone https://github.com/MrMybal/CyBryd.git
cd CyBryd
python scripts/build.py --install-prefix build/install
```

Le script trouve Visual Studio sous Windows, configure Release avec tests et exemples, compile et lance CTest. Sous Linux, choisissez un compilateur installÃ© avec `--compiler g++` ou `--compiler clang++`. Il ne tÃ©lÃ©charge pas les dÃ©pendances Cyngine.

```sh
python scripts/build.py --shared
python scripts/build.py --asan
python scripts/build.py -D CYBRYD_WITH_LUAJIT=ON -D CYBRYD_WITH_INTEROP=ON
```

`--asan` sÃ©lectionne clang-cl par dÃ©faut sous Windows. Les runtimes optionnels ont des [prÃ©requis supplÃ©mentaires](doc:runtimes#languages).

## Lier la bibliothÃ¨que {#link}

Ajoutez les prÃ©fixes installÃ©s des dÃ©pendances et de CyBryd Ã  `CMAKE_PREFIX_PATH` :

```cmake
find_package(CyBryd 0.1 CONFIG REQUIRED)
target_link_libraries(MyGame PRIVATE CyBryd::CyBryd)
```

`MyGame` est la cible CMake existante de votre application. La cible agrÃ©gÃ©e lie les modules activÃ©s. Incluez `cybryd/CyBryd.h`, initialisez un `BrydHost` avec votre `cysigyr::TypeRegistry`, puis appelez `registerEnabledRuntimes(host)`. VÃ©rifiez les rÃ©sultats retournÃ©s. DÃ©finissez vos [profils](doc:profiles#profiles) avant de charger les scripts.

## Android {#android}

```sh
python scripts/build_android.py --run-tests
```

Installez le NDK et les dÃ©pendances correspondantes sous `build/install-android-arm64-v8a` dans chaque dÃ©pÃ´t voisin. Le script compile d'abord les gÃ©nÃ©rateurs hÃ´tes et utilise `adb` pour exÃ©cuter les tests. C# demande aussi le runtime pack Mono du workload Android de .NET. Python est refusÃ©. Consultez les [limites des plateformes](doc:limitations#platforms) avant de choisir une compilation partagÃ©e.
