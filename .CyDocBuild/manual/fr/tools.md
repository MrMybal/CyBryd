---
id: tools
title: Compiler les scripts et gÃ©nÃ©rer les bindings
description: Utiliser cybrydc avec l'API rÃ©flÃ©chie de votre application.
section: Manuel
parent: getting-started
order: 1
sourceRevision: 1
---

## Commandes {#commands}

Le `cybrydc` fourni contient les runtimes activÃ©s et un profil par dÃ©faut vide. Compilez votre propre outil pour exposer les types rÃ©flÃ©chis, bibliothÃ¨ques et profils du projet : fournissez une fonction de configuration Ã  `cybryd::cybrydc::main` (en-tÃªte `cybryd/cybrydc/Cybrydc.h`). Elle fournit aussi les noms de types C++ pour les bindings statiques.

```sh
cybrydc info
cybrydc check --runtime luau --profile default scripts/main.luau
cybrydc compile --runtime luau --profile default --out main.luauc scripts/main.luau
cybrydc codegen luau.definitions --profile default --out generated
```

Pour une API de jeu, remplacez `default` par un profil dÃ©fini par votre fonction de configuration. `compile` accepte aussi `--no-debug` et `--no-optimize`. Les codes de sortie sont 0 en cas de succÃ¨s, 1 pour un Ã©chec et 2 pour une erreur d'utilisation. `check` produit les diagnostics du compilateur sans charger le script.

## GÃ©nÃ©ration de code {#codegen}

Lancez `info` pour connaÃ®tre les cibles de votre compilation. Elles comprennent `luau.definitions`, `angelscript.declarations`, `wasm.guest`, `cs.guest`, `python.stubs`, `graph.palette` et `cpp.static` lorsque leurs modules sont prÃ©sents. `--library` filtre les bibliothÃ¨ques ; `--name` dÃ©finit le nom de sortie lorsque la cible le permet.

## Bindings statiques {#static}

Le gÃ©nÃ©rateur d'un projet peut produire des appels C++ directs sans le chemin gÃ©nÃ©rique Variant :

```cmake
cybryd_add_static_bindings(MyGame
    GENERATOR mygame_cybrydc
    PROFILE Gameplay
    LIBRARIES cy.math)
```

Le gÃ©nÃ©rateur doit enregistrer la mÃªme API rÃ©flÃ©chie que l'application et remplir `NativeBindingMap` avec les en-tÃªtes et noms de types C++. Les fichiers gÃ©nÃ©rÃ©s deviennent des sources de la cible et sont reconstruits lorsque leurs dÃ©pendances changent. Les appels dynamiques restent disponibles lorsque le binding statique ne convient pas.
