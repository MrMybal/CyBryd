---
id: mods
title: Mods et plugins de runtime
description: Conditionner le contenu et charger des modules de runtime compatibles.
section: Manuel
parent: overview
order: 4
sourceRevision: 2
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

Fournissez le script indiqué avec un export `onLoad`. L'hôte choisit le profil accordé via `ModPolicy` ; le champ `requestedProfile` d'un manifeste n'accorde jamais de droits. `ModLoader` vérifie versions, ordre des dépendances, chemins relatifs, runtimes disponibles, bibliothèques d'API et points d'entrée avant le chargement. Un mod en échec est entièrement déchargé ; ses dépendants sont refusés.

```sh
cybrydc mod check --default-profile Mod --grant Mod Mods
```

Utilisez l'outil de votre projet avec son profil `Mod` enregistré. Les langages permis aux mods sont ceux de `ModPolicy::allowedRuntimes` : par défaut Luau, AngelScript, graphes (`nodal`) et WebAssembly. Les points d'entrée textuels doivent être des sources. Python et les mods natifs sont toujours refusés. Les profils autorisant FFI native, fichiers ou réseau sont refusés. C# et LuaJIT sont refusés par défaut : C# atteint tout .NET et n'a pas de sandbox. Les ajouter à la liste revient à confier le processus à chaque mod.

## Plugins {#plugins}

`CYBRYD_PLUGINS` active le chargement dynamique ; les compilations partagées produisent aussi les modules plugins des runtimes. Le descripteur C de `cybryd/core/Plugin.h` refuse les compilations incompatibles avant leur utilisation.

`cybrydc plugin check` accepte un chemin de bibliothèque et valide son descripteur sans exécuter de scripts. Un plugin natif exécute du code dans le processus : utilisez des bibliothèques compatibles et de confiance. Distinguez le plugin de runtime du mod de contenu isolé.

Les mods natifs, leur signature et leur rechargement à chaud ne sont pas implémentés. `CYBRYD_ALLOW_NATIVE_MODS` est réservé à une évolution.
