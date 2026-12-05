---
id: mods
title: Mods et plugins de runtime
description: Conditionner le contenu et charger des modules de runtime compatibles.
section: Manuel
parent: overview
order: 4
sourceRevision: 1
---

## Mods {#mods}

Un dossier de mod contient `mod.cybryd.json` et son contenu. Exemple Luau minimal :

```json
{
  "id": "com.example.hello",
  "version": "1.0.0",
  "cybryd": "^0.1",
  "runtimes": ["luau"],
  "entryPoints": [{"file": "scripts/main.luau", "export": "onLoad"}],
  "files": ["scripts/**"]
}
```

Fournissez le script indiquÃ© avec un export `onLoad`. L'hÃ´te choisit le profil accordÃ© via `ModPolicy` ; le champ `requestedProfile` d'un manifeste n'accorde jamais de droits. `ModLoader` vÃ©rifie versions, ordre des dÃ©pendances, chemins relatifs, runtimes disponibles, bibliothÃ¨ques d'API et points d'entrÃ©e avant le chargement. Un mod en Ã©chec est entiÃ¨rement dÃ©chargÃ© ; ses dÃ©pendants sont refusÃ©s.

```sh
cybrydc mod check --default-profile Mod --grant Mod Mods
```

Utilisez l'outil de votre projet avec son profil `Mod` enregistrÃ©. Les points d'entrÃ©e Luau, LuaJIT et AngelScript doivent Ãªtre des sources. Python et les mods natifs sont refusÃ©s. Les profils autorisant FFI native, fichiers ou rÃ©seau sont refusÃ©s. C# est du code de confiance sans sandbox ; choisissez la politique de l'hÃ´te en consÃ©quence.

## Plugins {#plugins}

`CYBRYD_PLUGINS` active le chargement dynamique ; les compilations partagÃ©es produisent aussi les modules plugins des runtimes. Le descripteur C de `cybryd/core/Plugin.h` refuse les compilations incompatibles avant leur utilisation.

`cybrydc plugin check` accepte un chemin de bibliothÃ¨que et valide son descripteur sans exÃ©cuter de scripts. Un plugin natif exÃ©cute du code dans le processus : utilisez des bibliothÃ¨ques compatibles et de confiance. Distinguez le plugin de runtime du mod de contenu isolÃ©.

Les mods natifs, leur signature et leur rechargement Ã  chaud ne sont pas implÃ©mentÃ©s. `CYBRYD_ALLOW_NATIVE_MODS` est rÃ©servÃ© Ã  une Ã©volution.
