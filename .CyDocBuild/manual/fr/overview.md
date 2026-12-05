---
id: overview
title: CyBryd
description: Une API C++ pour plusieurs langages de script.
section: Manuel
order: 0
sourceRevision: 1
---

## Une API, plusieurs langages {#overview}

CyBryd 0.1.0 est la couche de scripting de Cyngine. Les applications C++ dÃ©crivent leurs types avec CySigyr, regroupent leur API de script en bibliothÃ¨ques versionnÃ©es et accordent aux profils l'accÃ¨s Ã  ces bibliothÃ¨ques. Chaque application choisit les runtimes qu'elle lie ou charge.

Luau, AngelScript et les graphes nodaux sont activÃ©s par dÃ©faut. Les modules optionnels ajoutent LuaJIT, WebAssembly, C#, Python pour les outils d'Ã©diteur, le dÃ©bogage, les traces et les appels entre scripts. Choisissez un runtime dont le modÃ¨le de confiance et les limites conviennent Ã  votre contenu.

## Commencer {#start}

1. [Compiler et lier CyBryd](doc:getting-started#build).
2. [DÃ©finir les bibliothÃ¨ques et profils](doc:profiles#profiles).
3. [Choisir un langage](doc:runtimes#languages).
4. [Compiler les scripts ou gÃ©nÃ©rer les bindings](doc:tools#commands).

Pour intÃ©grer la bibliothÃ¨que, consultez [la durÃ©e de vie des objets et le SDK de runtime](doc:integration#objects). Pour les paquets de contenu, consultez [les mods et plugins](doc:mods#mods). Les [limites connues](doc:limitations#limits) prÃ©cisent le pÃ©rimÃ¨tre de cette premiÃ¨re version.

## Distribution {#distribution}

CyBryd utilise la licence MIT. Les moteurs de langage optionnels conservent leurs licences propres ; consultez l'[index des composants](doc:licenses#components).

Ouvrez ce manuel directement depuis `Documentation.html` ; conservez le dossier `DocData` qui l'accompagne lorsque vous le copiez. L'anglais et le franÃ§ais couvrent les mÃªmes sujets. Le sÃ©lecteur de langue permet de passer de l'un Ã  l'autre.
