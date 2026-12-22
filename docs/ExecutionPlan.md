# CyBryd — Plan d'architecture & spécification

> **Document de conception.** Rien n'est encore implémenté. Ce document fixe les décisions prises, les
> interfaces proposées, l'ordre de réalisation et les points encore ouverts. Les signatures C++ sont des
> **propositions** : elles seront ajustées à l'implémentation.
>
> Résumé en anglais : [Architecture.md](Architecture.md).

---

## 1. Vision

**CyBryd** est la couche de scripting de Cyngine. Elle utilise la réflexion de **CySigyr** pour exposer
**une seule fois** les types, champs, méthodes, énums et signaux C++ à plusieurs langages de script, et
permet de **compiler** ces scripts aussi bien **dans l'éditeur** qu'**au runtime**.

```text
  Code C++20 (moteur / jeu / plugins)
  └── CYSIGYR_REFLECT(...)                        une seule déclaration
            │
        CySigyr   TypeRegistry · Variant · MethodMeta · SignalMeta · IScriptRuntime · ScriptHost · C ABI
            │
        CyBryd    BrydHost · ApiLibrary/ApiProfile · ObjectTable · compilateurs · codegen · nodal · mods
       /   |    \        \         \          \            \
    Luau  AS   Wasm      C#      LuaJIT   Python(éditeur)  langages / graphes tiers (plugins)
```

Objectifs :

1. **Modulaire et à la carte** : chaque langage est un module optionnel ; on choisit ce qu'on supporte,
   à la compilation (liaison statique) **et** au chargement (plugins dynamiques).
2. **Bibliothèques d'API** : on définit quelles fonctions sont disponibles, pour quel contexte (jeu,
   mod, éditeur), dans tous les langages à la fois.
3. **Compilation** : éditeur, outil en ligne de commande (CyngineBuild) et, quand le langage le permet,
   sur l'appareil.
4. **Extensible** : un langage ou un système nodal supplémentaire s'ajoute en plugin, sans modifier CyBryd.
5. **Mods** : chargement de contenu tiers, sandboxé, en statique comme en dynamique.
6. **Outillage éditeur** : débogueur unifié et profilage via CyInsightLib.

### Ce que CyBryd ne fait pas

| CyBryd fait | CyBryd ne fait pas |
|---|---|
| Embarquer les moteurs de script et les relier à CySigyr | La réflexion elle-même (CySigyr) |
| Bibliothèques et profils d'API, sandbox, quotas | Le modèle objet / ECS (CyngineCore, CyOrbe) |
| Compilation et génération de déclarations | L'éditeur de graphes visuel (CyngineEditor), seulement son modèle et son exécution |
| Chargement des mods (manifeste, versions, sandbox) | Le packaging et le téléchargement des mods (CyPakyr, outils) |
| Pont DAP et pont CyInsightLib | L'interface du débogueur et du profileur (CyngineEditor, CyInsight) |

---

## 2. Standards d'ingénierie

* **Langage & build** : C++20, CMake **3.24+**, `find_package(CyBryd CONFIG REQUIRED)`, presets CMake
  et toolchains alignés sur CySokl / CySkalyr (`windows-msvc`, `windows-clang-cl`, `linux-clang`,
  `android-arm64`).
* **Dépendances Cyngine** :
  * `CySokl::CySokl` (obligatoire),
  * `CySigyr::Core` + `CySigyr::ScriptContract` (obligatoires, avec `CYSIGYR_WITH_SCRIPT_BINDINGS=ON`),
  * `CySigyr::CAbi` (pour C# uniquement),
  * `CySkalyr::CySkalyr` (optionnel, `CYBRYD_WITH_CYSKALYR`, types maths en valeurs natives),
  * `CyInsightLib::CyInsightLib` partagé (optionnel, `CYBRYD_TRACE`).
* **Dépendances tierces** : figées sur une révision précise, sources dans `third_party/<nom>` avec un
  fichier de provenance, licence copiée et listée dans `THIRD_PARTY_NOTICES.md`.
  **Aucun téléchargement au configure par défaut** ; `CYBRYD_FETCH_DEPS=ON` autorise un `FetchContent`
  figé, sur le modèle de `CYSOKL_TRACE_FETCH`. `find_package` d'un paquet déjà installé reste possible.
* **Plateformes** : Windows x64 (MSVC et clang-cl), Linux x64 (Clang/GCC), Android arm64 (NDK Clang).
* **Licence** : **MIT**, Copyright © 2026 MrMybal CyberAlien. La **build par défaut n'active que des
  dépendances MIT ou zlib**. Les moteurs sous Apache-2.0 (WAMR, Wasmtime) ou PSF (CPython) sont
  optionnels ; CyBryd reste MIT, il suffit de livrer leurs notices.
* **Validation** : `CYBRYD_BUILD_TESTS`, `CYBRYD_BUILD_EXAMPLES`, `CYBRYD_BUILD_MEASUREMENTS`,
  `CYBRYD_SANITIZE_ADDRESS` (OFF par défaut), plus la suite `cybryd_conformance` exécutée sur chaque runtime.

---

## 3. Cibles CMake et arborescence

### 3.1 Cibles

| Cible | Rôle | Dépend de |
|---|---|---|
| `CyBryd::Core` | `BrydHost`, `ObjectTable`, `ApiLibraryRegistry`, `ApiProfileRegistry`, `IScriptCompiler`, chargeur de plugins et de mods | CySigyr::ScriptContract |
| `CyBryd::SDK` | Interfaces pour écrire un runtime (marshalling, pont objets, codegen, debug), utilitaires communs | Core |
| `CyBryd::Conformance` | Suite de tests générique, paramétrée par un runtime | SDK |
| `CyBryd::Codegen` | Génération des déclarations et des bindings statiques | Core |
| `CyBryd::Graph` | Modèle de graphe, palette, runtime `nodal`, transpileurs | SDK |
| `CyBryd::Interop` | Appels directs entre runtimes (optionnel) | Core |
| `CyBryd::Debug` | Serveur DAP (éditeur) | SDK |
| `CyBryd::Trace` | Pont CyInsightLib (optionnel) | Core, CyInsightLib |
| `CyBryd::Luau`, `CyBryd::AngelScript`, `CyBryd::Wasm`, `CyBryd::CSharp`, `CyBryd::LuaJIT`, `CyBryd::Python` | Un runtime par langage, chacun avec son compilateur et sa cible de codegen | SDK |
| `CyBryd::CyBryd` | Agrégat de tout ce qui est activé + `cybryd::registerEnabledRuntimes()` généré | — |
| `cybrydc` | Exécutable : compilation, codegen, vérification de mods | Core, Codegen, runtimes |

### 3.2 Options

| Option | Défaut | Effet |
|---|---|---|
| `CYBRYD_WITH_LUAU` | ON | Runtime Luau (+ `CYBRYD_LUAU_COMPILER`, `CYBRYD_LUAU_CODEGEN`, `CYBRYD_LUAU_ANALYSIS`) |
| `CYBRYD_WITH_ANGELSCRIPT` | ON | Runtime AngelScript |
| `CYBRYD_WITH_WASM` | OFF | Frontend Wasm ; moteurs : `CYBRYD_WASM_WASM3`, `CYBRYD_WASM_WAMR`, `CYBRYD_WASM_WASMTIME` |
| `CYBRYD_WITH_CSHARP` | OFF | Runtime C# (CoreCLR sur desktop, Mono sur Android ; build : SDK .NET 8+) |
| `CYBRYD_WITH_LUAJIT` | OFF | Runtime LuaJIT |
| `CYBRYD_WITH_PYTHON` | OFF | Runtime CPython, **refusé hors presets éditeur/outils** |
| `CYBRYD_WITH_GRAPH` | ON | Noyau nodal + runtime `nodal` |
| `CYBRYD_WITH_INTEROP` | OFF | Appels directs entre langages |
| `CYBRYD_WITH_DEBUG` | OFF | Serveur DAP (ON dans les presets éditeur) |
| `CYBRYD_TRACE` | OFF | Pont CyInsightLib (exige le runtime CyInsightLib partagé) |
| `CYBRYD_TRACE_FETCH` | OFF | Avec `CYBRYD_TRACE` : récupère CyInsightLib 0.1.1 (FetchContent) faute de paquet ou de cible |
| `CYBRYD_WITH_CYSKALYR` | ON si trouvé | Types maths en valeurs natives |
| `CYBRYD_PLUGINS` | ON | Chargement dynamique de runtimes |
| `CYBRYD_ALLOW_NATIVE_MODS` | OFF | Autorise des mods contenant du code natif (non sandboxés) |
| `CYBRYD_BUILD_TOOLS` | ON | Outil `cybrydc` de base (sans types de projet) ; les bindings statiques se choisissent par cible avec `cybryd_add_static_bindings()` (P3, remplace l'option `CYBRYD_STATIC_BINDINGS` prévue) |
| `CYBRYD_BUILD_SHARED` | `BUILD_SHARED_LIBS` | Bibliothèques partagées (exige CySigyr partagé) |
| `CYBRYD_FETCH_DEPS` | OFF | Récupération figée des sources tierces |

Chaque runtime est produit sous deux formes : une **bibliothèque statique** (`cybryd_luau.lib`) et un
**plugin** (`cybryd_luau_plugin.dll/.so`), mince enveloppe qui exporte le descripteur C (§ 8.3). En P5, le plugin
n'est produit qu'en build partagé (`CYBRYD_BUILD_SHARED`), la bibliothèque étant alors partagée elle aussi.

### 3.3 Arborescence

```text
CyBryd/
├── CMakeLists.txt · CMakePresets.json · LICENSE · THIRD_PARTY_NOTICES.md · README.md · README.fr.md
├── cmake/                     CyBrydConfig.cmake.in, toolchains/, Runtime.cmake (cybryd_add_runtime)
├── include/cybryd/
│   ├── core/                  BrydHost.h, ObjectTable.h, ApiLibrary.h, ApiProfile.h, Compiler.h, Plugin.h, Mod.h
│   ├── sdk/                   Marshal.h, ObjectBridge.h, CodegenTarget.h, DebugAdapter.h, RuntimeBase.h
│   ├── graph/                 Graph.h, Palette.h, NodalRuntime.h, Transpiler.h, SourceMap.h
│   ├── interop/ · debug/ · trace/
│   └── c_api/cybryd_plugin.h  descripteur de plugin en C pur
├── src/{core,sdk,codegen,graph,interop,debug,trace}/
├── runtimes/{luau,angelscript,wasm,csharp,luajit,python}/
│   └── <lang>/                Runtime, Compiler, Marshal, CodegenTarget, DebugAdapter, plugin.cpp
├── guest/                     SDK invité Wasm (C/C++, Rust, Zig, AssemblyScript) et assemblies C#
├── tools/cybrydc/
├── third_party/               sources tierces figées + provenance
├── conformance/               cybryd_conformance (scripts de test par langage)
├── tests/ · examples/ · docs/
```

---

## 4. Concepts clés

### 4.1 `BrydHost`

Façade possédée par l'hôte (CyngineCore ou l'éditeur). Elle contient un `cysigyr::ScriptHost` et y
ajoute les registres de bibliothèques et de profils, la table d'objets et le chargeur de mods.

```cpp
namespace cybryd {
class BrydHost {
public:
    cysokl::Status initialize(cysigyr::TypeRegistry& registry, const BrydConfig& config);
    void shutdown() noexcept;

    cysigyr::ScriptHost& scriptHost() noexcept;      // accès direct au contrat CySigyr
    ApiLibraryRegistry& libraries() noexcept;
    ApiProfileRegistry& profiles() noexcept;
    ObjectTable& objects() noexcept;

    cysokl::Status registerRuntime(std::unique_ptr<IBrydRuntime> runtime);
    cysokl::Status loadRuntimePlugin(const cysokl::Path& path);   // § 8.3

    cysokl::Result<cysigyr::HostScriptHandle> loadScript(const ScriptLoadDesc& desc); // avec profil
    cysokl::Result<CompileOutput> compile(std::string_view runtime, const CompileInput& in);

    ModLoader& mods() noexcept;                                    // § 9
    void tick(f32 dt);
};
}
```

`IBrydRuntime` dérive de `cysigyr::IScriptRuntime` et ajoute le contexte CyBryd : profil, compilateur,
cible de codegen, adaptateur de debug. `cysigyr::ScriptHost` reste utilisable tel quel pour un hôte qui
ne veut que le contrat de base.

### 4.2 Bibliothèques d'API (`ApiLibrary`)

Un **ensemble nommé et versionné** de ce qu'un script peut voir : types, champs, méthodes (dont les
statiques), signaux, énums.

* Exemples : `cy.core`, `cy.math`, `cy.insight`, `game.ai`, `game.ui`, `editor.assets`.
* Version **semver** : un ajout incrémente le mineur ; une suppression ou une signature modifiée
  incrémente le majeur. `SchemaExporter::diff` de CySigyr détecte automatiquement les changements cassants
  et le codegen refuse un mineur qui casse.
* Le filtrage respecte les flags CySigyr existants : `TypeFlags::Scriptable`,
  `MethodFlags::ScriptCallable` / `EditorCallable`, `FieldFlags::ScriptReadOnly` / `ScriptReadWrite`,
  `SignalFlags::ScriptBindable`.
* **Fonctions libres** : CySigyr ne réfléchit que des types. Une fonction libre est une méthode statique
  d'un type « espace de noms » (par exemple `cy.Math` avec `lerp`, `clamp`…).

**Déclaration.** `AttributeSet` est retiré par CySigyr quand `CYSIGYR_WITH_EDITOR_META=OFF`, ce qui est
le cas en shipping. L'appartenance à une bibliothèque **ne peut donc pas reposer sur un attribut** au
runtime. Deux sources possibles, qui aboutissent au même registre :

> Ce n'est pas la même chose que **désactiver tout le scripting** : ça, c'est
> `CYSIGYR_WITH_SCRIPT_BINDINGS=OFF` (ou `CYSIGYR_ENABLED=OFF`), et CyBryd n'est alors plus lié du tout
> (§ 12). Le problème ici concerne le profil « Shipping (jeu scripté) » : les scripts tournent, mais
> les métadonnées éditeur, dont `AttributeSet`, ont été retirées.

**Mise à jour CySigyr 0.2.0** : CySigyr fournit désormais des *attributs de script* conservés tant que
`CYSIGYR_WITH_SCRIPT_BINDINGS=ON` (donc aussi en shipping), dont la clé `script.library`. C'est la voie
principale :

```cpp
// 1. Dans la réflexion : le type (ou un membre) dit à quelle bibliothèque il appartient.
CYSIGYR_REFLECT(MathFns, "cy.Math") {
    type.flags(TypeFlags::Namespace).scriptAttribute(script_attr::kLibrary, "cy.math");
    ...
}

// 2. Côté CyBryd : la bibliothèque est déclarée avec sa version.
host.declareLibrary({"cy.math", {1, 2, 0}, "Fonctions mathématiques"});

// 3. Pour un type qu'on ne peut pas modifier (tiers) : appartenance explicite.
host.libraries().assignType("cy.math", "cyskalyr.Vec3");
```

Un membre peut porter son propre `script.library` (il quitte alors la bibliothèque de son type), et
`script.hidden` le retire de tous les profils.

### 4.3 Profils d'API (`ApiProfile`)

Un profil = **bibliothèques (avec contrainte de version) + `ScriptLimits` + droits**. C'est la seule
chose qu'un script reçoit.

| Profil (exemple) | Bibliothèques | Limites | Usage |
|---|---|---|---|
| `Editor` | tout, dont `editor.*` | `unlimited()` | Outils, Python, automatisation |
| `Gameplay` | `cy.*`, `game.*` | `trustedGameplay()` | Scripts du jeu |
| `Mod` | `cy.core`, `cy.math`, `game.modding` | `sandboxed()` | Contenu tiers |

* L'hôte attribue le profil. Un mod **demande** un profil dans son manifeste mais ne peut pas s'en
  donner un.
* Chaque profil correspond à un `cysigyr::ScriptContextId` (CySigyr 0.2.0) : `ScriptLoadRequest::context`
  le transporte et `ScriptHost::setContextLimits` fixe ses limites. Le contexte 0 est le profil implicite
  `default`, qui expose tout ce qui est scriptable, avec les limites globales du `ScriptHost`.

### 4.4 Table d'objets (`ObjectTable`)

C'est le point le plus délicat : des langages avec GC manipulent des objets C++.

```cpp
struct ObjectHandle { u32 index = 0; u32 generation = 0; };   // 64 bits, 0 = invalide

enum class Ownership : u8 { Engine, Script, Shared };

class ObjectTable {
public:
    ObjectHandle acquire(cysigyr::TypedPtrValue object, Ownership, cysigyr::ModuleId owner);
    cysokl::Result<cysigyr::TypedPtrValue> resolve(ObjectHandle) const noexcept; // échec si mort
    void retain(ObjectHandle) noexcept;    // référence tenue par un script
    void release(ObjectHandle) noexcept;   // finaliseur du GC
    void onObjectDestroyed(const void* object) noexcept;       // appelé par le propriétaire C++
    void onModuleUnregistered(cysigyr::ModuleId) noexcept;     // invalidation en masse
};
```

Règles :

* **Aucun pointeur brut** n'est donné à un script, seulement un `ObjectHandle`.
* `Engine` : l'objet appartient au moteur ; le script tient une référence faible. Accéder à un objet
  détruit renvoie une **erreur de script**, jamais un crash.
* `Script` : créé par le script ; détruit par la fabrique de `TypeMeta` quand le finaliseur du GC
  relâche la dernière référence.
* Les entités passent directement en `EntityHandle` (déjà générationnel dans `Variant`).
* Le propriétaire C++ doit signaler la destruction avant de libérer la mémoire. Le contrat proposé à
  CyngineCore (point d'extension `IObjectLifetimeListener`, bit « exposé » dans les objets, libérations
  différées des GC) est décrit dans [ObjectLifetimeContract.md](ObjectLifetimeContract.md).
* Implémentation sur `cysokl::SlotMap` ; lecture concurrente, écriture sous verrou.

### 4.5 Conversion des valeurs

Le `Variant` 32 octets de CySigyr est le format pivot. Chaque runtime fournit un `IValueMarshaller`
(Variant ↔ valeur native). Types maths de CySkalyr :

| Type | Luau | LuaJIT | AngelScript | C# | Wasm |
|---|---|---|---|---|---|
| `Vec3f` | `vector` natif | userdata valeur (`Vec3`) | type valeur POD | struct blittable | 3 × f32 ou mémoire linéaire |
| `Vec2f` / `Vec4f` / `Quatf` | userdata valeur | userdata valeur | type valeur POD | struct blittable | mémoire linéaire |
| `DVec3` (f64, LWC) | **userdata dédiée** (le `vector` de Luau est f32) | userdata valeur (f64) | type valeur POD | struct blittable | 3 × f64 |
| `Name` | chaîne internée | chaîne | `string` | `string` / struct | `u32` |
| Objet C++ | userdata → `ObjectHandle` | userdata → `ObjectHandle` | handle de type référence | struct `Handle<T>` | `u64` |

**Réalisé en P9** pour LuaJIT : des userdata (comme Luau) plutôt que des structs FFI, la FFI n'étant ouverte
qu'aux profils `allowNativeFfi` ; les objets et les valeurs mathématiques ont donc la même forme dans tous les
profils.

### 4.6 Deux niveaux de bindings

1. **Dynamique** (par défaut) : résolution par `TypeRegistry`, appels par `MethodMeta::invoke` avec des
   `Variant`. Aucun code généré, compatible hot-reload, idéal en éditeur. Coût mesuré par CySigyr :
   environ 35 ns par appel, sans allocation.
2. **Statique** (optionnel, `cybryd_add_static_bindings()`) : le codegen (`cpp.static`, via `cybrydc`)
   produit, par bibliothèque, du C++ qui appelle directement la fonction sans passer par `Variant`. Pour le
   shipping, activable bibliothèque par bibliothèque (typiquement `cy.math`).
   **Réalisé en P3** avec une ABI commune à tous les langages (`StaticValue`, `StaticBinding`) plutôt qu'un
   code généré par langage : un seul fichier par bibliothèque, chaque runtime lit ses arguments directement
   dans cette ABI. Une signature (types, valeurs par défaut) est vérifiée contre la réflexion à la
   construction de la surface ; un binding périmé reste inutilisé. Le chemin statique ne prend que les
   arguments de forme simple et rend la main au chemin dynamique sinon : mêmes résultats, mêmes erreurs.

Les deux niveaux exposent exactement la même API au script : passer de l'un à l'autre ne change aucun script.

---

## 5. Compilation

```cpp
struct CompileInput  { std::string_view virtualPath; cysokl::ByteSpan source; std::string_view profile;
                       CompileOptions options; };   // optimisation, infos de debug, cible
struct CompileOutput { cysokl::Vector<u8> artifact; cysigyr::ScriptSourceKind kind;
                       std::vector<cysigyr::ScriptDiagnostic> diagnostics; SourceMap sourceMap; };

class IScriptCompiler {
public:
    virtual ~IScriptCompiler() = default;
    virtual CompilerCapabilities capabilities() const noexcept = 0; // InProcess, OnDevice, External, TypeCheck
    virtual cysokl::Result<CompileOutput> compile(const CompileInput&) = 0;
    virtual cysokl::Result<std::vector<cysigyr::ScriptDiagnostic>> check(const CompileInput&) { ... }
};
```

Le même compilateur sert l'éditeur (diagnostics en direct), `cybrydc` (CyngineBuild, CI) et le runtime
quand le langage le permet.

| Langage | Éditeur | `cybrydc` | Sur l'appareil | Artefact | Remarques |
|---|---|---|---|---|---|
| Luau | ✅ en processus | ✅ | ✅ (`CYBRYD_LUAU_COMPILER`) | bytecode Luau | + vérification de types (Luau Analysis) avec les `.d.luau` générés |
| AngelScript | ✅ | ✅ | ✅ | bytecode AS | le bytecode exige une API enregistrée identique (CySigyr trie déjà par nom) |
| LuaJIT | ✅ | ✅ | ✅ | bytecode LuaJIT | bytecode lié au mode (GC64) et à l'architecture |
| Wasm | via toolchains externes (clang/wasi-sdk, Rust, Zig, AssemblyScript) | ✅ (+ AOT moteur) | AOT moteur seulement | `.wasm`, AOT WAMR, `.cwasm` Wasmtime | pas de compilateur de langage source embarqué |
| C# | ✅ Roslyn | ✅ | ❌ | assembly IL, ou natif via NativeAOT | Roslyn trop lourd pour l'appareil |
| Python | ✅ `compile()` | ✅ | — (éditeur seul) | `.pyc` | lié à la version de CPython |
| Graphe | ✅ | ✅ | ✅ | graphe compact ou script transpilé | § 7 |

Le bytecode produit pour le jeu peut être livré **uniquement pour le contenu de confiance** (§ 9.3).

---

## 6. Runtimes

### 6.1 Licences et plateformes

| Runtime / moteur | Licence | Windows | Linux | Android arm64 | Statut |
|---|---|---|---|---|---|
| Luau | MIT | ✅ | ✅ | ✅ | **cœur** |
| AngelScript | zlib | ✅ | ✅ | ✅ | **cœur** |
| Wasm3 | MIT | ✅ | ✅ | ✅ | optionnel — maintenance minimale depuis 2024 |
| WAMR (wasm-micro-runtime) | Apache-2.0 + exception LLVM | ✅ | ✅ | ✅ | optionnel — **moteur Wasm recommandé** |
| Wasmtime | Apache-2.0 + exception LLVM | ✅ | ✅ | ⚠️ build Rust | optionnel — éditeur/desktop |
| .NET CoreCLR / Mono / Roslyn | MIT | ✅ | ✅ | ⚠️ Mono ou NativeAOT | optionnel — lourd |
| LuaJIT | MIT | ✅ | ✅ | ✅ | optionnel |
| CPython | PSF (permissive) | ✅ | ✅ | — | **éditeur uniquement** |
| Haxe | compilateur GPL, std/HashLink MIT | — | — | — | **retiré du cœur** (§ 6.8) |

### 6.2 Luau (cœur)

* Sandbox native (`luaL_sandbox`, environnement par script), interruptions (`interrupt`) pour les quotas
  d'instructions et de temps, allocateur personnalisé pour le quota mémoire.
* Génération de code native optionnelle (Luau CodeGen, x64 et arm64) : `CYBRYD_LUAU_CODEGEN`.
* Hot-reload, coroutines, points d'arrêt et pas-à-pas via les crochets de debug de la VM.
* Codegen : fichiers de définitions `.d.luau` pour l'autocomplétion et la vérification de types.

### 6.3 AngelScript (cœur)

* **Convention d'appel générique** (`asCALL_GENERIC`) partout : portable sur toutes les architectures et
  naturellement branchée sur les thunks `MethodMeta` de CySigyr.
* Un moteur par contexte de confiance ; modules par script ; callback de ligne pour les quotas et le debug.
* Sauvegarde et chargement du bytecode pour le contenu de confiance.
* Codegen : en-tête `.as` de déclarations pour l'IDE.

### 6.4 Wasm

Un seul runtime `wasm`, moteurs interchangeables derrière une interface interne :

```cpp
class IWasmEngine {   // implémentations : Wasm3, WAMR, Wasmtime
public:
    virtual WasmEngineCapabilities capabilities() const noexcept = 0; // Jit, Aot, Fuel, MemoryLimit, Debug
    virtual cysokl::Result<WasmModule> compile(cysokl::ByteSpan wasm) = 0;
    virtual cysokl::Result<WasmInstance> instantiate(const WasmModule&, const WasmImports&, const WasmLimits&) = 0;
    // appel d'export, accès à la mémoire linéaire, carburant / budget d'instructions ...
};
```

* **ABI CyBryd pour Wasm** (Wasm « core », sans Component Model pour rester compatible avec les trois
  moteurs) : imports du module `cybryd` (`invoke(methodId, args, argc, ret)`, champs, signaux, handles) et
  imports typés générés pour les bibliothèques activées. Valeurs dans un `Variant` Wasm de taille fixe
  copié dans la mémoire linéaire ; objets en `u64` (`ObjectHandle`).
* **SDK invité** généré dans `guest/` : en-têtes C/C++, crate Rust, module Zig, déclarations AssemblyScript.
* Une instance par script ou par mod : isolation mémoire complète. C'est la voie recommandée pour du
  **code compilé venant de tiers**.
* Les quotas dépendent du moteur (carburant de Wasmtime, comptage d'instructions selon la configuration
  de WAMR, ...) : ils sont annoncés dans `capabilities()` et la conformance vérifie ce qui est annoncé.

**Réalisé en P4.** L'interface interne est plus étroite que l'esquisse ci-dessus (`src/wasm/WasmEngine.h`) :
`IWasmEngine::compile` / `instantiate`, `IWasmInstance::call` / `memory` / `setLimits`, et des fonctions
hôtes à convention unique (arguments et résultat dans des emplacements `u64`), liées une fois par moteur. Le
reste (ABI, table d'objets, appels, signaux, chargement, rechargement à chaud) est commun aux trois moteurs dans
`WasmRuntime.cpp` ; un programme choisit le moteur par son nom (`WasmRuntimeOptions::engine`).

* **ABI v1** : module d'import `cybryd`, 18 fonctions (`type`, `method`, `field`, `signal`, `enum_value`,
  `invoke`, `get`, `set`, `construct`, `release`, `connect`, `disconnect`, `arg_count`, `arg`,
  `return_value`, `string_take`, `log`, `fail`). Les membres sont résolus une fois par nom puis désignés par
  une référence `u32` ; les valeurs passent par un `cy_value` de 32 octets dans la mémoire linéaire ; les
  objets sont des handles `u64` de la table d'objets. Le module exporte `cy_abi_version` (vérifiée au
  chargement : `VersionMismatch`) et `cy_dispatch` (rappels de signaux et de callables). Pas d'imports
  typés par bibliothèque : le SDK généré les remplace côté invité.
* **SDK invité** : `guest/c` (en-tête et `cybryd.c`) et la crate `guest/rust/cybryd` (`no_std`). La cible
  de génération `wasm.guest` (`cybrydc codegen wasm.guest --profile ...`) écrit pour un profil un en-tête C
  et un module Rust typés (types maths, enums, objets ; chaînes en paramètre), qui mettent les références en
  cache. Zig et AssemblyScript ne sont pas faits.
* **Quotas par moteur** :

  | Moteur | Budget d'instructions | Plafond mémoire | Échéance dans le code invité |
  |---|---|---|---|
  | WAMR 2.4.6 (interpréteur rapide) | compteur d'instructions (patch CyBryd pour la boucle `switch`) | ✅ | non (aux appels hôtes) |
  | Wasm3 0.9.0 | rappel `m3_Yield` aux appels et aux boucles (patch CyBryd) | ✅ (`maxPages`) | ✅ |
  | Wasmtime 51.0.0 (JIT, desktop) | carburant | ✅ (limiteur du store) | non (aux appels hôtes) |

  `maxCallDepth` n'est pas appliqué : la pile du moteur (`stackBytes`) déclenche un trap à la place.
* Acceptation : suite de conformance (16 modules C) verte sur les trois moteurs ; module C et module Rust
  appelant `cy.math` par les liaisons générées, mêmes résultats qu'en natif sur les trois moteurs.
* **Moteur par défaut sur Android (proposition) : WAMR.** Écrit en C, il se compile avec le NDK sans
  toolchain Rust, propose un interpréteur (pas besoin de mémoire exécutable) et un mode AOT
  (`wamrc` au build) pour les performances. Wasm3 reste un repli très léger ; Wasmtime est réservé au
  desktop et à l'éditeur. À confirmer par des mesures en phase P4.
  **Mesures P4** (Windows x64, clang++ Release, test `Wasm_Benchmark`) : boucle invitée de WAMR 18 ns par
  itération, Wasm3 13 ns, Wasmtime 1,1 ns. Appel hôte (méthode réfléchie) : environ 110 à 135 ns sur les trois
  moteurs, car le coût vient du chemin commun de CyBryd et non du moteur. L'interpréteur de WAMR ne bat donc pas
  celui de Wasm3, en partie à cause du comptage d'instructions. La proposition WAMR tient pour la maintenance
  (Wasm3 est peu maintenu, § 16) et pour son mode AOT, qui n'est pas construit en P4. Reste à mesurer sur un
  appareil Android, avec AOT.

### 6.5 C#

* Desktop : CoreCLR chargé via `hostfxr` (trouvé dans l'installation .NET, sans `nethost`), un
  `AssemblyLoadContext` collectible par script pour le hot-reload et le déchargement. Le runtime .NET démarre au
  premier chargement et reste vivant jusqu'à la fin du processus.
* Android : **Mono** (décidé en P8). C'est le runtime officiel de .NET pour Android et il sait charger des
  assemblies au runtime : condition indispensable pour les mods C# et le hot-reload. Le runtime pack Mono .NET 8
  (workload Android du SDK) est copié dans `csharp/runtime` et chargé par `dlopen`, en JIT, globalisation
  invariante (pas d'ICU à déployer). Validé sur Quest 3 : conformance identique au desktop, ALC collectibles et
  hot-reload compris. **NativeAOT** reste une option non implémentée pour un jeu non moddable (démarrage et taille
  meilleurs, aucune assembly chargeable après le build).
* Frontière C++/C# : deux tables de pointeurs de fonctions (`HostApi` côté natif, `ManagedApi` côté pont,
  `[UnmanagedCallersOnly]`), valeurs blittables de 32 octets (`Value`, même codage que l'ABI Wasm). Les scripts
  utilisent l'API dynamique de `CyBryd.dll` (`Cy.Type`, `Cy.Call`...) ; `cybrydc codegen cs.guest` génère des
  bindings typés par profil par-dessus.
* Compilation éditeur avec le Roslyn du SDK .NET installé (`CyBryd.Compiler.dll`) ; pas de compilation sur
  l'appareil, qui charge des assemblies compilées par `cybrydc compile`.
* Débogage : on s'attache au débogueur .NET plutôt que de passer par `IScriptDebugHook` ; les scripts compilés avec
  informations de débogage embarquent leur PDB.
* Limites : code de confiance, sans quotas d'instructions ni de mémoire ; la limite de temps est vérifiée à chaque
  appel vers C++. Les mods non fiables passent par Wasm.
* Coût : runtime volumineux (environ 26 Mo pour le pack Mono arm64) ; à réserver aux projets qui le demandent.

### 6.6 LuaJIT

* Très rapide, mais : **FFI désactivée** dans tout profil sans `allowNativeFfi` (elle contourne la
  sandbox) ; le quota d'instructions est approximatif (le code compilé par le JIT ne passe pas toujours
  par les crochets) ; le quota mémoire dépend du mode d'allocation, à valider.
* **Conflit possible avec Luau** : les deux fournissent `lua.h` et une API `lua_*`. Chaque backend est
  compilé dans ses propres unités de compilation, avec des chemins d'inclusion séparés, et un test de
  link « tous les runtimes activés » est obligatoire dans la CI. Si un conflit de symboles apparaît en
  build statique monolithique, LuaJIT n'est proposé qu'en plugin dynamique.
* **Réalisé en P9** (LuaJIT 2.1, x64 et arm64, GC64) :
  * Pas de conflit : l'API de LuaJIT a une liaison C (`lua_*`, `luaL_*`), celle de Luau une liaison C++, et seuls
    les sources du runtime LuaJIT voient ses en-têtes. Luau et LuaJIT se lient dans un même binaire statique :
    `cybryd_conformance_luajit` charge tous les runtimes du build et passe les deux suites de conformance côte à
    côte. LuaJIT est aussi livré en plugin (`cybryd_luajit_plugin`) dans les builds partagés.
  * Budgets : un contexte avec un budget d'instructions, de temps ou de profondeur d'appel tourne dans
    l'interpréteur, avec un crochet de comptage toutes les `hookInterval` instructions (1000 par défaut) : les
    budgets tiennent, à la granularité du crochet près (annoncée comme approximative). Un contexte sans budget
    (`ScriptLimits::unlimited()`, ou un simple plafond mémoire) exécute le code compilé par le JIT, environ 4 fois
    plus vite sur une boucle numérique. `LuaJitRuntimeOptions::jitUnderBudgets` garde le JIT partout, les budgets ne
    tenant alors que dans le code interprété.
  * Mémoire : quota exact, posé sur l'allocateur de LuaJIT (fondé sur mmap : GC64 exige des adresses sur 47 bits,
    ce que `malloc` ne donne pas partout, les pointeurs étiquetés d'Android par exemple), hors code machine du JIT ;
    après un dépassement, la VM fait une collecte complète (LuaJIT n'a pas de collecte d'urgence).
  * Sandbox : un environnement par script, avec ses propres copies des bibliothèques ; ni `load`, `loadstring`,
    `require`, `debug`, `jit`, `getfenv`/`setfenv`, ni `string.dump` ; `io` et le reste de `os` seulement avec
    `allowFileIo`, `ffi` seulement avec `allowNativeFfi`. Un mod ne reçoit jamais un profil qui ouvre la FFI, les
    fichiers ou le réseau (§ 9.3).
  * Erreurs : LuaJIT déroule en SEH sous Windows, en DWARF sous Linux, avec son dérouleur interne sous Android
    (le libunwind de l'NDK n'accepte pas l'enregistrement du code JIT tel que LuaJIT le fait) ; aucune erreur Lua
    ne traverse un cadre C++ vivant (les fonctions C lèvent une exception C++ convertie en erreur Lua une fois leur
    cadre quitté).

### 6.7 Python (éditeur uniquement)

* **CPython complet**, pour profiter de son écosystème (numpy, outils de pipeline) ; module `cyngine`
  exposé via l'API C de CPython (ou nanobind, BSD-3).
* Profil `Editor` : surtout les méthodes `EditorCallable` ; automatisation, import d'assets, build.
* Pas de sandbox ni de quotas (CPython ne le permet pas sérieusement) : c'est accepté car l'éditeur est
  un environnement de confiance.
* `CYBRYD_WITH_PYTHON` est **refusé par CMake** dans les presets shipping et Android.
* **Réalisé en P10** (CPython 3.10 ou plus récent, celui de la machine, lié et non embarqué) :
  * API C de CPython, sans nanobind : le module natif `_cyngine` et le module `cyngine` (Python, embarqué dans la
    bibliothèque) résolvent l'API du profil par nom à l'usage (`cyngine.Counter()`, `c.add(5)`,
    `c.changed.connect(fn)`, arguments nommés). Même objet C++, même objet Python ; énumérations en `IntEnum` ;
    valeurs maths en tuples immuables. `cybrydc codegen python.stubs` produit `cyngine.pyi` pour les éditeurs.
  * Un CPython par processus, démarré au premier chargement et jamais finalisé (CPython ne redémarre pas de façon
    fiable) ; un éditeur qui embarque déjà CPython garde son interpréteur. Le GIL n'est tenu que pendant les appels
    venus de CyBryd ; chaque script est un module à part (hors `sys.modules`).
  * Refus : CMake refuse l'option pour Android et les autres systèmes d'appareils, et contre un CySigyr sans
    métadonnées éditeur (build shipping) ; `ModLoader` refuse le runtime `python` quelle que soit la politique.
    Les limites d'un contexte ne sont pas appliquées ; un profil qui en pose reçoit un avertissement
    (`python:limits`). Profil `Editor` prêt à l'emploi : `python::editorProfile()`.
  * Artefact : `.pyc` au format de CPython, lié à sa version mineure (refusé avec `python:bytecode` sinon).

### 6.8 Haxe

Retiré du cœur : compilateur externe, JIT HashLink limité à x86/x64, choix de cible incertain. Il sert en
revanche de **cas d'école pour le SDK** : un tiers doit pouvoir l'ajouter en plugin (Haxe → Lua sur le
runtime Luau/LuaJIT, ou HashLink) sans modifier CyBryd.

---

## 7. Systèmes nodaux (`CyBryd::Graph`)

CySigyr a déjà prévu ce cas : `ScriptSourceKind::GraphJson`, points d'arrêt par `nodeId`, champ
`nodeId` dans `ScriptDiagnostic`.

### 7.1 Noyau commun

* **Modèle** : nœuds, broches typées par `TypeId`, liens d'exécution et de données, variables, sous-graphes.
  Format JSON versionné, avec migrations.
* **Validation** : types des broches, cycles de données, nœuds inconnus (bibliothèque retirée), droits du profil.
* **Palette générée** depuis les mêmes `ApiLibrary` que les langages texte :
  * méthode `ScriptCallable` → nœud d'appel,
  * méthode `Pure` → nœud pur, sans broche d'exécution,
  * signal `ScriptBindable` → nœud d'événement,
  * champ → nœuds lecture/écriture,
  * `EditorMeta` (catégorie, nom affiché, tooltip) → présentation dans l'éditeur.
* **Nœuds latents** (attente, délai, asynchrone) : exécution suspendable, comme une coroutine.

### 7.2 Exécution

1. **Interpréteur** (runtime `nodal`) : exécute le graphe directement. Idéal en éditeur : hot-reload
   immédiat, débogage nœud par nœud, visualisation des valeurs sur les liens.
2. **Transpileur** : convertit le graphe en Luau (en premier), puis AngelScript ou Wasm. Pour le shipping
   ou les graphes coûteux.

Dans les deux cas une **source map nœud ↔ ligne** relie l'exécution au graphe : erreurs, points d'arrêt,
pas-à-pas et profilage pointent toujours vers le nœud.

**Décision : les deux modes existent aussi en shipping.**

* Le **transpileur** sert les graphes figés et coûteux.
* L'**interpréteur** reste embarqué pour le **live coding** : modifier un graphe pendant que le jeu
  tourne (en développement, sur l'appareil, ou dans un jeu qui le permet aux joueurs et aux moddeurs).
  Un graphe modifié est rechargé à chaud dans l'interpréteur sans recompilation.
* Le choix se fait **par graphe** : un graphe transpilé peut repasser en interprété dès qu'on l'édite
  en live, puis être retranspilé plus tard.
* Le live coding en shipping est un **droit du profil** (désactivé dans `Mod` par défaut) ; c'est
  l'hôte qui l'accorde.

### 7.3 Familles de graphes

Blueprints gameplay, behaviour trees, dialogues, machines à états… Chaque famille déclare un **schéma**
(nœuds spéciaux, règles de connexion, point d'entrée) et réutilise le modèle, la palette, la validation,
l'exécution et le débogage. Une famille peut être fournie par un plugin.

L'éditeur visuel lui-même appartient à CyngineEditor ; CyBryd fournit le modèle et l'exécution.

**Réalisé en P6** (`include/cybryd/graph/`). Format JSON `cybryd.graph` version 1 (`.cygraph`), membres stricts,
`ui` libre pour l'éditeur, crochet de migration pour les versions futures. Les broches sont typées par les valeurs
de Luau (nil, booléen, nombre f64, chaîne, valeurs maths, objet d'un type exposé, fonction) plutôt que par `TypeId` :
c'est ce qui rend l'interprété et le transpilé identiques. Les fonctions d'un graphe tiennent lieu de
sous-graphes (valeurs de fonction passées au C++ ou branchées sur un signal). Validation complète à chaque
chargement, chaque problème nommant son nœud. L'interpréteur et le code Luau généré suivent les mêmes règles
(évaluation des nœuds purs à la demande, une fois par nœud d'exécution ; `and` / `or` paresseux ; erreurs de type
au nœud fautif), vérifiées par la suite de conformance et 31 appels comparés dans les deux modes. Le mode se
choisit par graphe ; une édition en direct garde les variables et repasse un graphe transpilé en interprété
(`setExecution` pour le retranspiler) ; `LiveEditPolicy::ProfileRight` réserve le live coding aux profils qui ont
`ProfileRights::LiveEditing`. Palette générée (cible `graph.palette`), compilateur `nodal` (Luau + source map).
Non faits : familles de graphes et schémas (§ 7.3), nœud d'appel direct d'une fonction du graphe, nœuds latents,
valeurs affichées sur les liens, transpilation vers AngelScript ou Wasm, points d'arrêt en mode transpilé, quotas
mémoire de l'interpréteur.

---

## 8. Extensibilité : ajouter un langage

### 8.1 `CyBryd::SDK`

Toutes les briques qu'un runtime réutilise :

| Interface | Rôle |
|---|---|
| `IBrydRuntime` | `cysigyr::IScriptRuntime` + contexte CyBryd (profil, compilateur, codegen, debug) |
| `IValueMarshaller` | `Variant` ↔ valeurs natives |
| `ObjectBridge` | intégration de `ObjectTable` avec le GC du langage (retain, release, finaliseur) |
| `IScriptCompiler` | § 5 |
| `ICodegenTarget` | génère les déclarations du langage à partir des bibliothèques du profil |
| `IDebugAdapter` | traduit les événements de la VM vers `IScriptDebugHook` et le DAP |
| `RuntimeBase` | implémentation partielle : gestion des handles de modules, limites, statistiques |

`cybryd_add_runtime(NAME luau SOURCES ... DEPS ...)` produit la bibliothèque statique, le plugin et
l'enregistrement dans la conformance.

### 8.2 Suite de conformance

`cybryd_conformance` est la définition de « langage pris en charge ». Chaque runtime, interne ou tiers,
fournit de petits scripts de test dans son langage et doit passer :

* appels de méthodes (instance, statiques, valeurs par défaut), champs, héritage, énums, signaux ;
* conversions de toutes les sortes de `Variant`, dont les types maths et `DVec3` ;
* handles morts, objets possédés par le script, finalisation ;
* hot-reload d'un script, `onModuleUnregistered` d'un module C++ ;
* respect des limites annoncées dans `capabilities()` ;
* diagnostics (ligne, colonne, message) et points d'arrêt si annoncés ;
* filtrage par profil (un membre hors profil est invisible).

### 8.3 Plugins dynamiques

Le point d'entrée est en **C pur**, pour pouvoir refuser proprement un plugin incompatible au lieu de
planter sur une ABI C++ différente :

```c
typedef struct cybryd_plugin_desc_t {
    uint32_t struct_size;
    uint32_t cybryd_abi_version;
    const char* name;                 /* "luau" */
    const char* version;              /* "0.1.0" */
    const char* const* extensions;    /* { ".luau", ".lua" } */
    uint32_t extension_count;
    uint32_t capabilities;
    const char* license_spdx;         /* "MIT" */
    const char* cysigyr_abi_config;   /* combinaison des flags CySigyr (cf. AbiGuard.h) */
    uint64_t toolchain_hash;          /* compilateur, bibliothèque standard, options d'exécution */
    void* (*create_runtime)(const struct cybryd_host_api_t* host);
    void  (*destroy_runtime)(void* runtime);
} cybryd_plugin_desc_t;

CYBRYD_PLUGIN_EXPORT const cybryd_plugin_desc_t* cybryd_plugin_query(void);
```

* Vérifications au chargement : version d'ABI, configuration CySigyr (même principe que `AbiGuard.h`),
  empreinte de la toolchain. En cas d'écart : refus avec un message clair.
* Une fois validé, le runtime est utilisé en C++ (`IBrydRuntime`), avec le même CySigyr partagé que l'hôte.
* Un plugin de langage est **du code natif de confiance**, installé avec le jeu ou l'éditeur. Ce n'est
  pas un mod.

**Réalisé en P5** (`include/cybryd/c_api/cybryd_plugin.h`, `include/cybryd/core/Plugin.h`). Le descripteur
ajoute la version de CyBryd (major.minor doit correspondre) et le texte de l'empreinte de toolchain, pour que le
message de refus nomme les deux côtés. L'empreinte couvre compilateur, ABI C++, bibliothèque standard, runtime C,
architecture, ASan et CyBryd statique ou partagé. Les plugins de runtime (`cybryd_<lang>_plugin`) ne sont produits
qu'en build partagé : un plugin lié à une copie statique de CyBryd ne partagerait pas les registres de l'hôte.
`registerStaticPlugin` accepte un descripteur lié dans le binaire (plugins statiques). `CYBRYD_PLUGINS=OFF` retire le
chargement dynamique (`NotSupported`).

---

## 9. Mods

### 9.1 Deux modes

* **Statique** : le mod est intégré au jeu au build (scripts embarqués, bindings statiques possibles).
* **Dynamique** : le mod est chargé depuis le disque au runtime.

Dans les deux cas c'est le même format et le même chargeur.

### 9.2 Manifeste

**Décision provisoire : JSON**, fichier `mod.cybryd.json` à la racine du mod. Le contenu ci-dessous est
une première version, à affiner (champs, signature, schéma JSON pour la validation).

```json
{
  "id": "com.exemple.monmod",
  "version": "1.3.0",
  "cybryd": "^0.1",
  "dependencies": { "com.exemple.base": "^2.0" },
  "runtimes": ["luau", "wasm"],
  "libraries": { "cy.core": "^1.0", "cy.math": "^1.2", "game.modding": "^3.1" },
  "requestedProfile": "Mod",
  "entryPoints": [ { "file": "scripts/main.luau", "export": "onLoad" } ],
  "files": ["scripts/**", "wasm/**"]
}
```

Au chargement, `ModLoader` :

1. vérifie les dépendances et l'ordre de chargement ;
2. vérifie que les runtimes demandés sont présents ;
3. vérifie la compatibilité semver de chaque bibliothèque ;
4. **attribue** un profil (celui demandé si l'hôte l'autorise, sinon refus ou profil réduit) ;
5. crée une VM ou une instance **isolée par mod** (`lua_State`/environnement Luau dédié, moteur
   AngelScript dédié, instance Wasm dédiée).

`cybrydc mod check` fait les mêmes vérifications hors ligne.

**Réalisé en P5** (`include/cybryd/core/Mod.h`). Le manifeste ajoute `name` et `description` ; JSON strict
(membres inconnus ou dupliqués refusés). L'isolation passe par un contexte d'exécution par mod
(`BrydHost::createContext`) : chaque runtime y crée sa VM Luau, son moteur AngelScript et ses instances Wasm, sous les
quotas du profil attribué. `ModPolicy` décrit ce que l'hôte accorde (profil par défaut, profils accordables, refus
ou profil réduit, langages permis : par défaut Luau, AngelScript, graphes et WebAssembly, donc ni C# ni LuaJIT). Un mod en échec est déchargé entièrement et ses dépendants refusés ; les autres se chargent.

### 9.3 Règles de sécurité

* **Pas de bytecode Lua, LuaJIT ou AngelScript venant d'un mod** : ces VM ne valident pas leur bytecode,
  en charger un non fiable est dangereux. Un mod livre **du source** (compilé au chargement) ou **du Wasm**
  (validé par conception).
* Le bytecode reste permis pour le contenu de confiance du jeu (signé ou embarqué).
* Les mods contenant du code natif ne sont acceptés qu'avec `CYBRYD_ALLOW_NATIVE_MODS=ON` **et** un
  accord explicite de l'hôte ; ils ne sont pas sandboxés. **En P5**, ils restent refusés : `PermissionDenied`
  par défaut, `NotSupported` quand l'option et la politique les autorisent (non implémentés).
* FFI de LuaJIT et E/S fichiers ou réseau toujours interdites dans le profil `Mod`. **Réalisé en P9** : le
  `ModLoader` refuse un mod dont le profil accordé a `allowNativeFfi`, `allowFileIo` ou `allowNetwork`.

---

## 10. Interop entre langages (optionnelle)

* **Par défaut** : les langages communiquent par les **signaux CySigyr** (un script émet, un autre écoute).
  Aucun couplage entre les VM, aucun coût supplémentaire.
* **`CyBryd::Interop`** (`CYBRYD_WITH_INTEROP`) : appels directs via `ScriptHost::invokeExport`.
  Ne traversent la frontière que des valeurs `Variant` et des `ObjectHandle`. **Jamais** un objet natif
  d'une VM (table Lua, objet .NET, référence Wasm) : sinon les GC s'entremêlent et les cycles deviennent
  impossibles à collecter.
* Profils respectés : un script ne peut appeler un export que si son profil le permet.
* **Réalisé en P11** ([Interop.h](../include/cybryd/interop/Interop.h)) :
  * L'hôte publie ce qui est appelable : `interop->publish("inventory", script, {exports, callers})`, un nom, les
    exports offerts (tous par défaut) et les profils appelants (tous ceux qui ont le droit, par défaut).
  * Côté script, la bibliothèque `cy.interop` : `Interop.find("inventory", "addItem")` rend une fonction,
    `Interop.has(...)` un booléen. Le profil de l'appelant doit lister `cy.interop` **et** avoir
    `ProfileRights::Interop` (le profil par défaut voit toutes les bibliothèques mais n'a pas ce droit). Tout est
    revérifié à chaque appel : dépublier un script ou retirer un profil arrête les fonctions déjà données.
  * Le profil de l'appelant est connu sans toucher aux runtimes : `Binder::call` / `callFast`, par où passent tous
    les appels de scripts vers C++, posent le contexte appelant sur le thread (`cybryd/sdk/CallingScript.h`).
  * Ne passent que des valeurs et des objets C++ (le même objet, en handle du runtime cible) ; une fonction en
    argument ou en résultat est refusée. Appels synchrones par `ScriptHost::invokeExport`, la cible sous les limites
    de son propre contexte ; imbrication bornée (`InteropOptions::maxDepth`, 16 par défaut).
  * Appelants : Luau, LuaJIT, Python. Cibles : tous les runtimes. C#, AngelScript, Wasm et les graphes ne sont
    encore que cibles (ils ne reçoivent pas de fonction venue de C++, ou pas sans type).

---

## 11. Outillage éditeur

### 11.1 Débogage (`CyBryd::Debug`, éditeur)

* Implémente `cysigyr::IScriptDebugHook` et le publie en **DAP** (Debug Adapter Protocol), en TCP local
  ou stdio. Clients : CyngineEditor, CyngineIDE, VS Code.
* Chaque runtime fournit son `IDebugAdapter` : crochets de pas-à-pas et points d'arrêt de Luau, callback
  de ligne d'AngelScript, interpréteur nodal par `nodeId`, débogage Wasm selon le moteur.
* C# : attachement au débogueur .NET.
* Les source maps (graphes transpilés, scripts générés) sont appliquées avant d'envoyer les positions au client.

### 11.2 Profilage (`CyBryd::Trace`, `CYBRYD_TRACE`)

Sur le modèle de `CYSOKL_TRACE` : exige le runtime CyInsightLib **partagé** ; l'application possède la
session.

* Côté C++ : portées sur `tick`, `invokeExport`, `loadScript`, `compile`, appels liés et handlers de signaux.
* Métriques : `ScriptRuntimeStats` publiés en valeurs et compteurs par runtime ; `ScriptDiagnostic`
  envoyés via `CYI_LOG`.
* Côté scripts : bibliothèque `cy.insight` (portée, compteur, valeur, événement, log) dans chaque langage.

Avec CyInsightLib 0.1.1 :

1. **Noms dynamiques** : `cyi::MakeSite` copie les chaînes, déduplique (même nom, fichier, ligne → même
   `Site`) et garde le `Site` vivant jusqu'à la fin du processus. Un hot-reload réutilise donc les sites.
   `MakeSite` prend un verrou : CyBryd le met en cache par fonction de script, jamais sur le chemin chaud.
2. **Portées explicites** : `cyi::ScopeBegin` / `ScopeEnd` (jeton trivialement copiable, stocké dans la
   frame de la VM).
3. **Coroutines** : une piste logique (`cyi::TrackCreate`) par coroutine, fibre ou exécution latente ;
   `TrackLeave` à la suspension, `TrackEnter` à la reprise (éventuellement sur un autre thread).

CySigyr 0.2.0 trace déjà ses propres appels (`CySigyr/Script/<runtime>/InvokeExport`, `/Tick`) ;
CyBryd ajoute les portées internes aux scripts et ne double pas celles de CySigyr.

**Réalisé en P7.** La logique commune vit dans le SDK (`cybryd::DebugAdapter`) plutôt que dans un
`IDebugAdapter` par runtime : points d'arrêt par ligne ou par nœud, pas à pas par profondeur d'appel, pause,
arrêt sur erreur, et les deux modèles de CySigyr. Luau, AngelScript et `nodal` suivent le modèle asynchrone : le
thread arrêté est garé dans un `ScriptDebugGate` et inspecté sur lui-même (`runOnStopped`) ; les méthodes de
débogage ne prennent jamais le verrou du runtime, que tient le thread garé. Luau passe par le pas à pas unitaire
(armé seulement quand un point d'arrêt, un pas ou une pause est en attente) et l'interruption pour la pause ; le
source chargé sous débogueur est compilé en O0 / debug 2. AngelScript passe par son callback de ligne et s'arrête
sur exception à l'endroit levé. Le temps passé arrêté n'est pas décompté du budget du script.
`CyBryd::Debug` (`CYBRYD_WITH_DEBUG`) fournit `DapServer` (TCP local, stdio, flux en mémoire),
`cybrydc debug` et une extension VS Code (`tools/vscode-cybryd`). `CYBRYD_TRACE` instrumente les runtimes depuis le
SDK (`cybryd/sdk/Trace.h`) : une portée par appel C++ → script (site par fonction, catégorie = runtime), par
chargement, statistiques par tick, diagnostics en logs, et la bibliothèque `cy.insight`.
Non fait : conditions, compteurs de passage et points de journal ; modification de variables ; évaluation
d'expressions arbitraires ; points d'arrêt dans les graphes transpilés et les modules Wasm ; pistes de coroutines.

---

## 12. Profils de build (CyngineBuild)

| Profil | CySigyr | CyBryd |
|---|---|---|
| **Éditeur** | tout ON | runtimes choisis + Python, compilateurs, Analysis Luau, `Debug`, `Trace`, plugins, bindings dynamiques |
| **Développement (jeu)** | tout ON | runtimes du jeu, compilateurs embarqués, `Debug` optionnel, `Trace` optionnel |
| **Shipping (jeu scripté)** | `EDITOR_META=OFF` | runtimes du jeu, bytecode de confiance, bindings statiques au choix, pas de Python ni de `Debug` |
| **Shipping (moddable)** | `EDITOR_META=OFF` | idem + `ModLoader`, compilateur Luau embarqué, Wasm |
| **100 % C++** | `SCRIPT_BINDINGS=OFF` | CyBryd non lié |

---

## 13. Évolutions demandées aux bibliothèques amont

> **État au 2026-12-04** : CySigyr 0.2.0 a livré les six premières lignes CySigyr (contextes, callables,
> debug asynchrone, attributs de script, conteneurs, diagnostics) ; les fonctions libres restent exposées
> par des types `TypeFlags::Namespace`. CyInsightLib 0.1.1 a livré `MakeSite`, `ScopeBegin`/`ScopeEnd`
> et les pistes logiques (`TrackCreate`/`TrackEnter`/`TrackLeave`). Reste : le crochet de CyngineCore.

| Bibliothèque | Évolution | Priorité |
|---|---|---|
| CySigyr | **Contexte de chargement** : `contextId` dans `ScriptLoadRequest` et **limites par contexte** (aujourd'hui `setLimits` est global à chaque runtime, impossible d'avoir un mod sandboxé à côté de scripts de confiance) | nécessaire (P1) |
| CySigyr | **Callables** : passer une fonction de script à du C++ (minuteries, callbacks, comparateurs) et l'appeler plus tard ; invalidée au déchargement du script | nécessaire (P1) |
| CySigyr | **Contrat de debug enrichi** : variables et portées d'une frame, évaluation d'expression, pause à la demande, colonne et identifiant de frame, reprise asynchrone (aujourd'hui `onBreakpoint` bloque le thread du script jusqu'à la décision) ; requis pour le DAP | nécessaire (P7) |
| CySigyr | **Attributs runtime** conservés avec `SCRIPT_BINDINGS` (bibliothèque, nom côté script, dépréciation), séparés des attributs éditeur retirés en shipping ; rendrait `cybryd.lib` utilisable directement dans `CYSIGYR_REFLECT` | souhaitable |
| CySigyr | **Collections** en paramètre et retour de méthode : `SequenceOps` au niveau du type (aujourd'hui seulement sur les champs), à vérifier pour `cysokl::Vector<T>` dans un `Variant` ; dictionnaires à définir | souhaitable |
| CySigyr | **Diagnostics** : plage (ligne/colonne de fin) et code d'erreur dans `ScriptDiagnostic` pour le soulignement dans l'éditeur | souhaitable |
| CySigyr | Fonctions libres réfléchies, sans type « espace de noms » | facultative |
| CyInsightLib | API de portées explicites (début/fin par identifiant), compatible avec la suspension (coroutines) | souhaitable |
| CyInsightLib | création de `Site` au runtime avec une durée de vie gérée | facultative |
| CyngineCore | crochet commun de destruction d'objet, voir [ObjectLifetimeContract.md](ObjectLifetimeContract.md) | nécessaire avant les objets non-entités |

---

## 14. Phases de réalisation

Chaque phase se termine par sa validation (tests + conformance) sur Windows, Linux et Android.

> **État au 2026-12-05** : P11 (Interop) est validée sur Windows, Linux et Android (Quest 3, C# sur Mono) : un
> script Luau appelle un script C# avec des handles d'objets, et un script hors profil est refusé. Toutes les phases du plan sont réalisées :
> c'est la version **0.1.0** (VERSION.md liste son contenu et ses limites connues).
> P10 (Python, éditeur uniquement) est validée sur Windows et Linux (pas d'Android, par
> conception) : un script d'automatisation éditeur importe, renomme et étiquette des assets puis lance un build.
> P9 (LuaJIT) est validée sur Windows, Linux et Android (Quest 3), Luau et LuaJIT liés
> dans un même binaire. P8 (C#) est validée sur Windows et Linux (CoreCLR) et sur Android (Mono, Quest 3). P0 à
> P7 sont validées sur Windows, sur Linux (WSL Ubuntu 24.04, GCC 13 et Clang 18, statique, partagé, trace,
> ASan/UBSan) et sur Android (NDK 27.2, arm64-v8a, tests exécutés sur un Quest 3 par `scripts/build_android.py
> --run-tests`), Wasmtime compris sous Linux. Restent : builds partagés Android (pas de préfixe partagé Android de
> CySigyr), et les builds partagés Linux contre le préfixe officiel de CyKive 0.5.0, dont les archives ne sont pas
> compilées en PIC (voir VERSION.md).

| Phase | Contenu | Critère d'acceptation |
|---|---|---|
| **P0 — Squelette** | CMake, presets, toolchains, `CyBryd::Core` (`BrydHost`, `ObjectTable`, registres de bibliothèques et de profils), `CyBryd::SDK`, conformance avec un runtime factice | conformance verte sur le runtime factice ; ASan propre |
| **P1 — Luau** | runtime, compilateur, sandbox et quotas, types maths, `.d.luau` | conformance verte ; compilation éditeur et sur l'appareil |
| **P2 — AngelScript** | runtime en convention générique, bytecode, déclarations `.as` | conformance verte ; test de link Luau + AngelScript |
| **P3 — Codegen** | cibles de génération enregistrables, `cybrydc`, bindings statiques | mêmes résultats en dynamique et en statique ; mesures de gain |
| **P4 — Wasm** | `IWasmEngine`, WAMR puis Wasm3 puis Wasmtime, ABI CyBryd, SDK invité C/C++ et Rust | conformance verte par moteur ; module Rust et module C appelant `cy.math` |
| **P5 — Plugins et mods** | descripteur C, chargement dynamique, `ModLoader`, manifeste, `cybrydc mod check` | refus propre d'un plugin incompatible ; mod Luau et mod Wasm isolés |
| **P6 — Nodal** | modèle, palette générée, interpréteur `nodal`, transpileur Luau, source maps, live coding | même comportement interprété et transpilé ; erreurs pointant le bon nœud ; graphe modifié en jeu sans redémarrage |
| **P7 — Debug et Trace** | serveur DAP, adaptateurs Luau/AngelScript/nodal, pont CyInsightLib | point d'arrêt depuis VS Code ; capture `.cytrace` avec portées de scripts |
| **P8 — C#** | CoreCLR desktop, NativeAOT ou Mono Android, bindings générés, Roslyn éditeur | conformance verte sur desktop ; exemple Android |
| **P9 — LuaJIT** | runtime, FFI liée au profil, test de coexistence avec Luau | conformance verte (quotas annoncés comme approximatifs) |
| **P10 — Python** | CPython éditeur, module `cyngine`, profil `Editor` | script d'automatisation éditeur fonctionnel |
| **P11 — Interop** | `CyBryd::Interop` | appel Luau → C# avec handles ; refus hors profil |

---

## 15. Décisions

### 15.1 Prises

* Plugins **statiques et dynamiques**, les deux ; mods pris en charge dans les deux modes.
* Python **réservé à l'éditeur** (CPython complet).
* Haxe **retiré du cœur**, cas d'école pour le SDK.
* Interop entre langages **optionnelle** ; les signaux sont la voie par défaut.
* Débogage **en mode éditeur**, via DAP ; profilage via **CyInsightLib**.
* Langages et systèmes nodaux **ajoutables en plugins** via le SDK et la conformance.
* Manifeste de mod en **JSON** (provisoire, contenu à affiner).
* Graphes **interprétés et transpilés**, y compris en shipping, pour permettre le **live coding** (§ 7.2).
* C# sur Android : **Mono** (mods, hot-reload), validé en P8 ; NativeAOT reste une option à implémenter.
* Contrat de durée de vie des objets rédigé pour CyngineCore : [ObjectLifetimeContract.md](ObjectLifetimeContract.md).

### 15.2 Ouvertes

* Contenu final du manifeste de mod, et signature des mods.
* Moteur Wasm par défaut sur Android : **WAMR proposé**. Les mesures desktop de P4 (§ 6.4) ne le départagent
  pas de Wasm3 en interprété ; il reste à mesurer WAMR AOT sur appareil.
* API de portées explicites dans CyInsightLib (demande envoyée au projet CyInsightLib).
* Évolutions de CySigyr listées au § 13 (demande envoyée au projet CySigyr). Si les attributs runtime
  sont acceptés, `CYBRYD_LIBRARY` devient facultatif (§ 4.2).
* Réponses de CyngineCore aux questions de [ObjectLifetimeContract.md § 7](ObjectLifetimeContract.md#7-questions-ouvertes-pour-cynginecore).

---

## 16. Risques

| Risque | Conséquence | Parade |
|---|---|---|
| Conflit `lua.h` / `lua_*` entre Luau et LuaJIT | échec de link en build monolithique | TU séparées, test « tous ON », LuaJIT en plugin seulement si besoin ; écarté en P9 (liaisons C et C++ distinctes) |
| ABI C++ entre l'hôte et un plugin | crash au chargement | descripteur C, vérification de la configuration CySigyr et de la toolchain |
| Objets C++ détruits pendant qu'un script les référence | accès mémoire invalide | `ObjectTable` générationnelle, crochet de destruction |
| Wasm3 peu maintenu | failles non corrigées | WAMR par défaut, Wasm3 optionnel |
| Poids de .NET sur Android | taille, démarrage | NativeAOT, module optionnel |
| Version de CPython de l'éditeur différente de celle du build | `.pyc` refusés, extension incompatible | `.pyc` recompilés depuis les sources ; CPython lié est celui trouvé par CMake, `pythonVersion()` le donne |
| Quotas imprécis (LuaJIT, certains moteurs Wasm) | sandbox plus faible | capacités annoncées, conformance, profil `Mod` limité aux runtimes fiables |
| Bytecode non fiable | exécution de code arbitraire | interdit pour les mods (§ 9.3) |
| `AttributeSet` retiré en shipping | bibliothèques vides en shipping | registre CyBryd indépendant des attributs (§ 4.2) |
