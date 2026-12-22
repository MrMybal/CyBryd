---
id: profiles
title: BibliothÃ¨ques, profils et limites
description: Accorder aux scripts les API et droits nÃ©cessaires.
section: Manuel
parent: overview
order: 2
sourceRevision: 1
---

## BibliothÃ¨ques {#libraries}

Une bibliothÃ¨que d'API possÃ¨de un nom et une version sÃ©mantique. Affectez les types CySigyr scriptables Ã  une bibliothÃ¨que, puis dÃ©clarez-la avec `BrydHost::declareLibrary(ApiLibraryDesc)`. Les exigences d'un profil sÃ©lectionnent les bibliothÃ¨ques selon une plage de versions, telle que `^1.0`.

## Profils {#profiles}

Appelez `defineProfile(ApiProfileDesc)` avant de charger les scripts. Le descripteur contient un nom, des entrÃ©es `LibraryRequirement`, des `cysigyr::ScriptLimits` et des `ProfileRights`. `loadScript(profileName, request, runtimeName)` sÃ©lectionne le contexte ; un nom de runtime vide utilise l'extension du fichier.

Le profil implicite `default` voit toutes les bibliothÃ¨ques scriptables, y compris les types sans bibliothÃ¨que. Les profils nommÃ©s ne voient que les bibliothÃ¨ques dÃ©clarÃ©es. L'hÃ´te accorde les profils ; les scripts et mods ne peuvent pas s'accorder eux-mÃªmes un accÃ¨s.

Les droits sont explicites : `EditorApi` expose les mÃ©thodes appelables par l'Ã©diteur, `LiveEditing` autorise les modifications de scripts et graphes Ã  chaud, et `Interop` permet les appels aux exports publiÃ©s. Une surface large n'accorde pas automatiquement Interop.

## Limites et isolation {#limits}

`ScriptLimits` comprend les budgets de mÃ©moire, de temps d'exÃ©cution, d'instructions et de profondeur d'appel, ainsi que les permissions de fichiers, rÃ©seau et FFI native. Leur application dÃ©pend du [runtime](doc:runtimes#languages). C# et Python sont des environnements de confiance : C# s'arrÃªte Ã  ses limites mais atteint tout .NET, Python n'a pas de quotas d'instructions ou de mÃ©moire.

`createContext(profileName)` crÃ©e un contexte supplÃ©mentaire dotÃ© de l'API et des droits du profil. Rendez-le avec `releaseContext(context)` lorsqu'il n'est plus nÃ©cessaire. Le chargeur de mods utilise des contextes sÃ©parÃ©s pour donner Ã  chaque mod ses propres VM ou instances.

## Appels entre scripts {#interop}

Activez `CYBRYD_WITH_INTEROP` et crÃ©ez `interop::Interop` pour l'hÃ´te. Un appelant doit dÃ©clarer `cy.interop` et possÃ©der `ProfileRights::Interop`. L'hÃ´te publie un script avec un nom, les exports accessibles et les profils appelants autorisÃ©s.

Luau, LuaJIT et Python obtiennent une fonction avec `Interop.find("inventory", "addItem")` ; `Interop.has` vÃ©rifie sa disponibilitÃ©. Tous les runtimes peuvent Ãªtre cibles. Seuls les valeurs et handles d'objets traversent cette frontiÃ¨re, jamais les fonctions. Les appels sont synchrones, revÃ©rifiÃ©s Ã  chaque fois et bornÃ©s par `InteropOptions::maxDepth` (16 par dÃ©faut). DÃ©publier une cible invalide les fonctions dÃ©jÃ  obtenues.
