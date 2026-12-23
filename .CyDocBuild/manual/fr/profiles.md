---
id: profiles
title: Bibliothèques, profils et limites
description: Accorder aux scripts les API et droits nécessaires.
section: Manuel
parent: overview
order: 2
sourceRevision: 2
---

## Bibliothèques {#libraries}

Une bibliothèque d'API possède un nom et une version sémantique. Affectez les types CySigyr scriptables à une bibliothèque, puis déclarez-la avec `BrydHost::declareLibrary(ApiLibraryDesc)`. Les exigences d'un profil sélectionnent les bibliothèques selon une plage de versions, telle que `^1.0`.

## Profils {#profiles}

Appelez `defineProfile(ApiProfileDesc)` avant de charger les scripts. Le descripteur contient un nom, des entrées `LibraryRequirement`, des `cysigyr::ScriptLimits` et des `ProfileRights`. `loadScript(profileName, request, runtimeName)` sélectionne le contexte ; un nom de runtime vide utilise l'extension du fichier.

Le profil implicite `default` voit toutes les bibliothèques scriptables, y compris les types sans bibliothèque. Les profils nommés ne voient que les bibliothèques déclarées. L'hôte accorde les profils ; les scripts et mods ne peuvent pas s'accorder eux-mêmes un accès.

Les droits sont explicites : `EditorApi` expose les méthodes appelables par l'éditeur, `LiveEditing` autorise les modifications de scripts et graphes à chaud, et `Interop` permet les appels aux exports publiés. Une surface large n'accorde pas automatiquement Interop.

## Limites et isolation {#limits}

`ScriptLimits` comprend les budgets de mémoire, de temps d'exécution, d'instructions et de profondeur d'appel, ainsi que les permissions de fichiers, réseau et FFI native. Leur application dépend du [runtime](doc:runtimes#languages). C# et Python sont des environnements de confiance : C# s'arrête à ses limites mais atteint tout .NET, Python n'a pas de quotas d'instructions ou de mémoire.

`createContext(profileName)` crée un contexte supplémentaire doté de l'API et des droits du profil. Rendez-le avec `releaseContext(context)` lorsqu'il n'est plus nécessaire. Le chargeur de mods utilise des contextes séparés pour donner à chaque mod ses propres VM ou instances.

## Appels entre scripts {#interop}

Activez `CYBRYD_WITH_INTEROP` et créez `interop::Interop` pour l'hôte. Un appelant doit déclarer `cy.interop` et posséder `ProfileRights::Interop`. L'hôte publie un script avec un nom, les exports accessibles et les profils appelants autorisés.

Luau, LuaJIT et Python obtiennent une fonction avec `Interop.find("inventory", "addItem")` ; `Interop.has` vérifie sa disponibilité. Tous les runtimes peuvent être cibles. Seuls les valeurs et handles d'objets traversent cette frontière, jamais les fonctions. Les appels sont synchrones, revérifiés à chaque fois et bornés par `InteropOptions::maxDepth` (16 par défaut). Dépublier une cible invalide les fonctions déjà obtenues.
