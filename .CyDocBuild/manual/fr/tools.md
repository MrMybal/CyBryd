---
id: tools
title: Compiler les scripts et générer les bindings
description: Utiliser cybrydc avec l'API réfléchie de votre application.
section: Manuel
parent: getting-started
order: 1
sourceRevision: 2
---

## Commandes {#commands}

Le `cybrydc` fourni contient les runtimes activés et un profil par défaut vide. Compilez votre propre outil pour exposer les types réfléchis, bibliothèques et profils du projet : fournissez une fonction de configuration à `cybryd::cybrydc::main` (en-tête `cybryd/cybrydc/Cybrydc.h`). Elle fournit aussi les noms de types C++ pour les bindings statiques.

```sh
cybrydc info
cybrydc check --runtime luau --profile default scripts/main.luau
cybrydc compile --runtime luau --profile default --out main.luauc scripts/main.luau
cybrydc codegen luau.definitions --profile default --out generated
```

Pour une API de jeu, remplacez `default` par un profil défini par votre fonction de configuration. `compile` accepte aussi `--no-debug` et `--no-optimize`. Les codes de sortie sont 0 en cas de succès, 1 pour un échec et 2 pour une erreur d'utilisation. `check` produit les diagnostics du compilateur sans charger le script.

## Génération de code {#codegen}

Lancez `info` pour connaître les cibles de votre compilation. Elles comprennent `luau.definitions`, `angelscript.declarations`, `wasm.guest`, `cs.guest`, `python.stubs`, `graph.palette` et `cpp.static` lorsque leurs modules sont présents. `--library` filtre les bibliothèques ; `--name` définit le nom de sortie lorsque la cible le permet.

## Bindings statiques {#static}

Le générateur d'un projet peut produire des appels C++ directs sans le chemin générique Variant :

```cmake
cybryd_add_static_bindings(MyGame
    GENERATOR mygame_cybrydc
    PROFILE Gameplay
    LIBRARIES cy.math)
```

Le générateur doit enregistrer la même API réfléchie que l'application et remplir `NativeBindingMap` avec les en-têtes et noms de types C++. Les fichiers générés deviennent des sources de la cible et sont reconstruits lorsque leurs dépendances changent. Les appels dynamiques restent disponibles lorsque le binding statique ne convient pas.
