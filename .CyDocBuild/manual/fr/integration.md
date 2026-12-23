---
id: integration
title: Durée de vie des objets et SDK de runtime
description: Intégrer les handles, l'arrêt et un langage supplémentaire.
section: Manuel
parent: getting-started
order: 2
sourceRevision: 2
---

## Durée de vie des objets {#objects}

Les scripts conservent des valeurs `ObjectHandle` composées d'un emplacement et d'une génération, plutôt que des pointeurs bruts. `BrydHost::objects()` donne accès à l'`ObjectTable`.

Pour un objet `Ownership::Engine`, les scripts ont des références faibles. Son propriétaire **doit appeler `onObjectDestroying(object)` avant de libérer l'objet**. Les handles générationnels ne détectent pas une suppression que l'hôte ne signale jamais. `resolve(handle)` échoue pour un handle invalidé.

Un objet `Ownership::Script` est détruit par la fabrique de son type après la libération de sa dernière référence de script. Les finaliseurs peuvent libérer depuis d'autres threads ; la collecte s'effectue sur le thread propriétaire. `BrydHost::tick(dt)` fait avancer les runtimes et détruit les objets différés. Le déchargement d'un module invalide ses objets pendant que ses métadonnées et son code restent disponibles.

## Cycle de vie de l'hôte {#lifecycle}

Conservez le `TypeRegistry` plus longtemps que l'hôte. Détruisez ou déchargez les mods avant l'arrêt de l'hôte. Arrêtez l'utilisation des runtimes, libérez Interop et les ponts applicatifs, puis arrêtez l'hôte ; les runtimes rendent leurs handles avant la remise à zéro de la table. Appelez `tick` sur le thread propriétaire.

Les scripts se chargent, s'appellent et se déchargent depuis n'importe quel thread. Tous les langages d'un hôte partagent un seul verrou, `BrydHost::scriptMutex()` : un script tourne à la fois, et un appel venu d'un autre thread attend son tour. Une fonction C++ appelée par un script ne doit donc pas attendre un thread qui a besoin d'un script. Un script arrêté à un point d'arrêt garde le verrou jusqu'à sa reprise.

## Ajouter un runtime {#sdk}

Implémentez `IBrydRuntime` avec les interfaces de `cybryd/core/BrydRuntime.h` et les utilitaires de `cybryd/sdk/`. Enregistrez-le par `BrydHost::registerRuntime` et faites tourner ses scripts sous `BrydHost::scriptMutex()`. Fournissez les implémentations de `IScriptCompiler` et `ICodegenTarget` lorsque ces fonctions sont prises en charge.

Utilisez `CyBryd::Conformance` pour exercer accès à l'API, valeurs, objets, identité, durée de vie, signaux et limites de contexte. Déclarez fidèlement les capacités non prises en charge. Adaptateurs de débogage et descripteurs de plugins sont des intégrations optionnelles, pas des fonctions automatiques d'un nouveau runtime.
