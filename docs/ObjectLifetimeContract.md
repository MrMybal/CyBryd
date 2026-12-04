# CyBryd — Contrat de durée de vie des objets avec CyngineCore

> **Document de conception**, à valider avec CyngineCore. Les signatures sont des propositions.
> Contexte : [ExecutionPlan.md § 4.4](ExecutionPlan.md#44-table-dobjets-objecttable).

## 1. Le problème

Les scripts manipulent des objets C++ à travers des `ObjectHandle` (index + génération) de
`cybryd::ObjectTable`. Un script peut garder une référence aussi longtemps qu'il veut : dans une
variable globale, une table Lua, un champ C#, une instance Wasm…

Si le moteur détruit l'objet sans prévenir CyBryd, l'entrée de la table pointe vers de la mémoire
libérée et le prochain accès du script provoque un crash ou une corruption.

Il faut donc que **le propriétaire C++ de l'objet signale sa destruction** à CyBryd **avant** de
libérer la mémoire. C'est ce crochet que CyngineCore doit fournir.

Ce qui est déjà couvert sans crochet :

| Cas | Pourquoi c'est déjà sûr |
|---|---|
| Entités ECS | `EntityHandle` est déjà générationnel et passe tel quel dans `Variant` ; l'ECS dit si l'entité vit encore |
| Valeurs (maths, `Name`, POD ≤ 16 octets) | copiées, aucune référence |
| Objets créés par un script | CyBryd les possède et les détruit lui-même (finaliseur du GC) |
| Déchargement d'un module C++ | `TypeRegistry::unregisterModule` → `onModuleUnregistered` invalide tous les handles du module |

Ce qui ne l'est pas : **tout objet C++ non-entité possédé par le moteur** et exposé à un script
(composant, asset, sous-système, objet d'éditeur…).

## 2. Exigences

1. **Avant la libération** : la notification arrive avant que la mémoire soit rendue, l'objet est
   encore lisible pendant l'appel (comme `unregisterModule` dans CySigyr).
2. **Pas de résurrection** : pendant et après la notification, un script ne peut plus obtenir l'objet.
   `resolve()` échoue avec une erreur de script.
3. **Coût nul pour un objet jamais vu par un script** : pas de recherche dans une table, pas de verrou.
4. **Multi-thread** : la destruction peut arriver sur n'importe quel thread du moteur ; la notification
   ne doit pas prendre de verrou tenu par une VM en cours d'exécution.
5. **Désactivable** : quand le scripting est retiré (`CYSIGYR_WITH_SCRIPT_BINDINGS=OFF` ou CyBryd non
   lié), le crochet ne coûte rien.
6. **Pas de dépendance de CyngineCore vers CyBryd** : CyngineCore expose un point d'extension, CyBryd
   s'y abonne.

## 3. Options étudiées

| Option | Principe | Pour | Contre |
|---|---|---|---|
| **A. Bit « exposé » dans l'objet** | une classe de base moteur porte un drapeau mis par CyBryd au premier passage vers un script ; le destructeur notifie seulement si le drapeau est levé | coût quasi nul ; notification exacte | impose une base commune aux objets scriptables |
| B. Notification systématique | chaque destruction appelle le crochet, CyBryd cherche dans sa table | aucune contrainte sur les types | recherche à chaque destruction : coût sur tous les objets |
| C. Fabrique de `TypeMeta` | la destruction passe par `TypeFactoryOps` de CySigyr | centralisé | ne couvre pas les objets créés hors réflexion |
| D. Handles moteur partout | le moteur ne donne que ses propres handles générationnels (comme les entités) | aucun crochet nécessaire | demande que chaque sous-système ait des handles |

**Recommandation : A pour les objets, D quand le sous-système a déjà des handles** (entités, assets
gérés par un gestionnaire de ressources). B reste une solution de secours pour un type tiers qu'on ne
peut pas modifier.

## 4. Contrat proposé

### 4.1 Côté CyngineCore

```cpp
namespace cyngine {

/// Point d'extension appelé avant la libération d'un objet exposé à un système externe.
class IObjectLifetimeListener {
public:
    virtual ~IObjectLifetimeListener() = default;
    /// `object` est encore lisible pendant l'appel. noexcept, sans allocation sur le chemin courant.
    virtual void onObjectDestroying(const void* object, cysigyr::TypeId type) noexcept = 0;
};

/// Base optionnelle des objets moteur exposables aux scripts (option A).
class ScriptExposable {
public:
    /// Mis par le système de scripting au premier passage vers un script.
    void markExposed() noexcept { exposed_.store(true, std::memory_order_release); }
    [[nodiscard]] bool isExposed() const noexcept { return exposed_.load(std::memory_order_acquire); }
protected:
    ~ScriptExposable();   // si isExposed() : appelle les listeners enregistrés
private:
    std::atomic<bool> exposed_{false};
};

/// Enregistrement des listeners (un seul attendu : CyBryd).
void addObjectLifetimeListener(IObjectLifetimeListener*);
void removeObjectLifetimeListener(IObjectLifetimeListener*);
}
```

Remarque : le destructeur d'une base s'exécute **après** celui de la classe dérivée. Pour garantir que
l'objet est encore entièrement lisible, la notification doit être faite par la fonction de destruction
du moteur (`destroyObject`, gestionnaire de ressources, `delete` centralisé) **avant** d'appeler le
destructeur, et non dans `~ScriptExposable`. Le destructeur de la base sert seulement de filet de
sécurité en debug (assertion si l'objet exposé n'a pas été notifié).

### 4.2 Côté CyBryd

```cpp
class ObjectTable : public cyngine::IObjectLifetimeListener {
public:
    void onObjectDestroying(const void* object, cysigyr::TypeId type) noexcept override;
    // marque l'entrée morte (génération incrémentée), sans appeler de VM
};
```

* À l'`acquire()` d'un objet `Ownership::Engine`, CyBryd appelle `markExposed()` (option A) et indexe
  l'objet par adresse.
* `onObjectDestroying` : retire l'entrée et incrémente sa génération ; les handles existants deviennent
  invalides. **Aucun appel dans une VM** depuis ce crochet (exigence 4).
* Les VM découvrent la mort au prochain `resolve()` et lèvent une erreur de script.

### 4.3 Libérations venant des GC

Certains GC finalisent sur un autre thread (finaliseurs .NET) ou à un moment arbitraire.
`ObjectTable::release()` appelé depuis un finaliseur **ne détruit rien directement** : la demande est
mise dans une file traitée par `BrydHost::tick()` sur le thread principal (ou le thread propriétaire
du monde). Un objet `Ownership::Script` est donc détruit au plus tard au tick suivant.

## 5. Cas particuliers

| Cas | Règle |
|---|---|
| Objet détruit pendant qu'un script l'utilise (appel en cours sur la pile) | l'appel C++ en cours se termine sur un objet encore valide (notification avant libération) ; l'accès suivant échoue |
| Destruction depuis un script (`obj:destroy()`) | passe par la fonction de destruction du moteur, donc par la même notification |
| Transfert de propriété script → moteur | `Ownership::Script` devient `Engine` ; le finaliseur ne détruit plus l'objet |
| Destruction en masse (changement de niveau) | notifications groupées possibles (`onObjectsDestroying(span)`) pour limiter le coût |
| Rechargement d'un module C++ | déjà couvert par `onModuleUnregistered` |
| Arrêt du moteur | `BrydHost::shutdown()` avant la destruction des sous-systèmes ; ensuite plus aucun listener |
| Scripting désactivé | aucun listener enregistré, `markExposed()` jamais appelé : coût nul |

## 6. Tests à prévoir

* Script qui garde un objet, objet détruit par le moteur, accès suivant → erreur de script propre (ASan).
* Destruction sur un thread pendant qu'une VM s'exécute sur un autre (TSan).
* Finaliseur .NET qui relâche un objet `Script` → destruction au tick suivant, sur le bon thread.
* Changement de niveau avec destruction en masse : coût mesuré.
* Objet jamais exposé : aucun appel de listener (compteur).

## 7. Questions ouvertes pour CyngineCore

* Existe-t-il (ou existera-t-il) une fonction de destruction centralisée des objets moteur ?
* Quels sous-systèmes auront leurs propres handles générationnels (option D) : ressources, composants ?
* Thread propriétaire du monde : un seul, ou un par monde ?
