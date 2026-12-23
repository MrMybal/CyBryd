---
id: getting-started
title: Compiler et intégrer
description: Installer les dépendances et lier votre application C++.
section: Manuel
parent: overview
order: 1
sourceRevision: 2
---

## Prérequis {#requirements}

Utilisez un compilateur C++20, CMake 3.24+ et Python 3 pour le script de compilation. Installez les paquets CMake de CySokl 0.4.0 et CySigyr 0.2.2, avec les bindings de script activés. Si CySigyr a été compilé avec CySkalyr ou CyKive, fournissez aussi ces paquets ; les versions de référence sont respectivement 0.12.0 et 0.5.0.

Le script utilise les préfixes `build/install` des dépôts voisins sous Windows et `build/install-linux` sous Linux. Les compilations partagées utilisent les préfixes correspondants suffixés `-shared`. `--prefix` ou `CYBRYD_DEPS_PREFIX` sélectionne un préfixe unique contenant toutes les dépendances. Une compilation CMake directe peut utiliser `CMAKE_PREFIX_PATH`.

## Compiler {#build}

```sh
git clone https://github.com/MrMybal/CyBryd.git
cd CyBryd
python scripts/build.py --install-prefix build/install
```

Le script trouve Visual Studio sous Windows, configure Release avec tests et exemples, compile et lance CTest. Sous Linux, choisissez un compilateur installé avec `--compiler g++` ou `--compiler clang++`. Il ne télécharge pas les dépendances Cyngine.

```sh
python scripts/build.py --shared
python scripts/build.py --asan
python scripts/build.py -D CYBRYD_WITH_LUAJIT=ON -D CYBRYD_WITH_INTEROP=ON
```

`--asan` sélectionne clang-cl par défaut sous Windows. Les runtimes optionnels ont des [prérequis supplémentaires](doc:runtimes#languages).

## Lier la bibliothèque {#link}

Ajoutez les préfixes installés des dépendances et de CyBryd à `CMAKE_PREFIX_PATH` :

```cmake
find_package(CyBryd 0.2 CONFIG REQUIRED)
target_link_libraries(MyGame PRIVATE CyBryd::CyBryd)
```

`MyGame` est la cible CMake existante de votre application. La cible agrégée lie les modules activés. Incluez `cybryd/CyBryd.h`, initialisez un `BrydHost` avec votre `cysigyr::TypeRegistry`, puis appelez `registerEnabledRuntimes(host)`. Vérifiez les résultats retournés. Définissez vos [profils](doc:profiles#profiles) avant de charger les scripts.

## Android {#android}

```sh
python scripts/build_android.py --run-tests
```

Installez le NDK et les dépendances correspondantes sous `build/install-android-arm64-v8a` dans chaque dépôt voisin. Le script compile d'abord les générateurs hôtes et utilise `adb` pour exécuter les tests. C# demande aussi le runtime pack Mono du workload Android de .NET. Python est refusé. Consultez les [limites des plateformes](doc:limitations#platforms) avant de choisir une compilation partagée.
