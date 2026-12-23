---
id: overview
title: CyBryd
description: Une API C++ pour plusieurs langages de script.
section: Manuel
order: 0
sourceRevision: 2
---

## Une API, plusieurs langages {#overview}

CyBryd 0.2.0 est la couche de scripting de Cyngine. Les applications C++ décrivent leurs types avec CySigyr, regroupent leur API de script en bibliothèques versionnées et accordent aux profils l'accès à ces bibliothèques. Chaque application choisit les runtimes qu'elle lie ou charge.

Luau, AngelScript et les graphes nodaux sont activés par défaut. Les modules optionnels ajoutent LuaJIT, WebAssembly, C#, Python pour les outils d'éditeur, le débogage, les traces et les appels entre scripts. Choisissez un runtime dont le modèle de confiance et les limites conviennent à votre contenu.

## Commencer {#start}

1. [Compiler et lier CyBryd](doc:getting-started#build).
2. [Définir les bibliothèques et profils](doc:profiles#profiles).
3. [Choisir un langage](doc:runtimes#languages).
4. [Compiler les scripts ou générer les bindings](doc:tools#commands).

Pour intégrer la bibliothèque, consultez [la durée de vie des objets et le SDK de runtime](doc:integration#objects). Pour les paquets de contenu, consultez [les mods et plugins](doc:mods#mods). Les [limites connues](doc:limitations#limits) précisent le périmètre de cette première version.

## Distribution {#distribution}

CyBryd utilise la licence MIT. Les moteurs de langage optionnels conservent leurs licences propres ; consultez l'[index des composants](doc:licenses#components).

Ouvrez ce manuel directement depuis `Documentation.html` ; conservez le dossier `DocData` qui l'accompagne lorsque vous le copiez. L'anglais et le français couvrent les mêmes sujets. Le sélecteur de langue permet de passer de l'un à l'autre.
