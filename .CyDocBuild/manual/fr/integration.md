---
id: integration
title: DurÃ©e de vie des objets et SDK de runtime
description: IntÃ©grer les handles, l'arrÃªt et un langage supplÃ©mentaire.
section: Manuel
parent: getting-started
order: 2
sourceRevision: 1
---

## DurÃ©e de vie des objets {#objects}

Les scripts conservent des valeurs `ObjectHandle` composÃ©es d'un emplacement et d'une gÃ©nÃ©ration, plutÃ´t que des pointeurs bruts. `BrydHost::objects()` donne accÃ¨s Ã  l'`ObjectTable`.

Pour un objet `Ownership::Engine`, les scripts ont des rÃ©fÃ©rences faibles. Son propriÃ©taire **doit appeler `onObjectDestroying(object)` avant de libÃ©rer l'objet**. Les handles gÃ©nÃ©rationnels ne dÃ©tectent pas une suppression que l'hÃ´te ne signale jamais. `resolve(handle)` Ã©choue pour un handle invalidÃ©.

Un objet `Ownership::Script` est dÃ©truit par la fabrique de son type aprÃ¨s la libÃ©ration de sa derniÃ¨re rÃ©fÃ©rence de script. Les finaliseurs peuvent libÃ©rer depuis d'autres threads ; la collecte s'effectue sur le thread propriÃ©taire. `BrydHost::tick(dt)` fait avancer les runtimes et dÃ©truit les objets diffÃ©rÃ©s. Le dÃ©chargement d'un module invalide ses objets pendant que ses mÃ©tadonnÃ©es et son code restent disponibles.

## Cycle de vie de l'hÃ´te {#lifecycle}

Conservez le `TypeRegistry` plus longtemps que l'hÃ´te. DÃ©truisez ou dÃ©chargez les mods avant l'arrÃªt de l'hÃ´te. ArrÃªtez l'utilisation des runtimes, libÃ©rez Interop et les ponts applicatifs, puis arrÃªtez l'hÃ´te ; les runtimes rendent leurs handles avant la remise Ã  zÃ©ro de la table. Appelez `tick` sur le thread propriÃ©taire.

Les scripts se chargent, s'appellent et se dÃ©chargent depuis n'importe quel thread. Tous les langages d'un hÃ´te partagent un seul verrou, `BrydHost::scriptMutex()` : un script tourne Ã  la fois, et un appel venu d'un autre thread attend son tour. Une fonction C++ appelÃ©e par un script ne doit donc pas attendre un thread qui a besoin d'un script. Un script arrÃªtÃ© Ã  un point d'arrÃªt garde le verrou jusqu'Ã  sa reprise.

## Ajouter un runtime {#sdk}

ImplÃ©mentez `IBrydRuntime` avec les interfaces de `cybryd/core/BrydRuntime.h` et les utilitaires de `cybryd/sdk/`. Enregistrez-le par `BrydHost::registerRuntime` et faites tourner ses scripts sous `BrydHost::scriptMutex()`. Fournissez les implÃ©mentations de `IScriptCompiler` et `ICodegenTarget` lorsque ces fonctions sont prises en charge.

Utilisez `CyBryd::Conformance` pour exercer accÃ¨s Ã  l'API, valeurs, objets, identitÃ©, durÃ©e de vie, signaux et limites de contexte. DÃ©clarez fidÃ¨lement les capacitÃ©s non prises en charge. Adaptateurs de dÃ©bogage et descripteurs de plugins sont des intÃ©grations optionnelles, pas des fonctions automatiques d'un nouveau runtime.
