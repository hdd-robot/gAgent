<p align="center"><img src="doc/_static/gagent-logo.png" alt="gAgent" width="240"></p>

# gAgent - Plateforme Multi-Agent FIPA C++17

[English](README.md) - **Français**

[![C++17](https://img.shields.io/badge/C++-17-blue.svg)](https://en.cppreference.com/w/cpp/17)
[![FIPA](https://img.shields.io/badge/FIPA-ACL-orange.svg)](https://web.archive.org/web/20250719195949/http://www.fipa.org/specs/fipa00061/)
[![License: GPL v3](https://img.shields.io/badge/license-GPLv3-blue.svg)](LICENSE)

**gAgent** est une plateforme multi-agent C++17 conforme au standard **FIPA ACL**,
conçue pour la **planification neuro-symbolique** : combiner des agents symboliques
(PDDL, HTN) avec des agents génératifs (LLM via `PythonBehaviour`).

---

## Fonctionnalités

- **Agents FIPA** - cycle de vie complet (init, active, suspend, wait, transit, delete)
- **Behaviours coopératifs** - un thread par agent, `block()` / `receive()`, aucun message perdu entre behaviours, `runAsync` pour les calculs longs
- **Messagerie ACL** - parser Flex/Bison, transport ZeroMQ PUSH/PULL, performatives FIPA
- **Transport abstrait** - interface `ITransport` pluggable (ZMQ par défaut, Email, Mock...)
- **AMS** - registre central d'agents (Unix socket)
- **DF** - annuaire de services avec recherche par type/ontologie
- **Protocoles FIPA** - Contract Net (SC00029H), Subscribe-Notify (SC00035H), Request (SC00026H)
- **PythonBehaviour** - bridge C++ <-> Python pour agents LLM (OpenAI, Ollama...)
- **Logging structuré** - JSON Lines via `GAGENT_LOG_DIR` (un fichier par processus) ou `GAGENT_LOG`, identifiant par message, `gagent-trace` pour fusionner et vérifier les journaux
- **Visualisation web** - `agentview` HTTP+SVG, zéro dépendance externe
- **CLI** - `agentmanager` pour lister, suspendre, tuer, chercher des services
- **Tests unitaires** - `MockTransport` pour tester les protocoles sans fork ni ZMQ
- **Environnement partagé** - entrées lues, écrites et surveillées par les agents, auteur noté par la plateforme, `EnvWatchBehaviour`, canal de diffusion
- **Plusieurs plateformes par machine** - `GAGENT_INSTANCE`

---

## Architecture

```
gAgent/
+-- include/gagent/
|   +-- core/              # Agent, Behaviour (Simple/Cyclic/FSM/Composite), AgentCore
|   +-- messaging/
|   |   +-- ACLMessage.hpp        # Messages FIPA ACL
|   |   +-- ITransport.hpp        # Interface abstraite de transport
|   |   +-- ZmqTransport.hpp      # Implémentation ZeroMQ (défaut)
|   |   +-- MockTransport.hpp     # Transport en mémoire (tests unitaires)
|   |   +-- AclMQ.hpp             # Fonctions acl_bind/send/receive/unlink
|   +-- protocols/
|   |   +-- ContractNet.hpp       # FIPA SC00029H
|   |   +-- Request.hpp           # FIPA SC00026H (avec AGREE+INFORM différé)
|   |   +-- SubscribeNotify.hpp   # FIPA SC00035H
|   +-- platform/          # AMSClient, DFClient, PlatformConfig
|   +-- python/            # PythonBehaviour (bridge LLM)
|   +-- utils/             # Logger (texte + JSON Lines), ErrorHandler
+-- src/                   # Implémentations
+-- platform/              # Démons AMS, DF, agentmanager, agentview
+-- python/gagent_py/      # Bibliothèque Python pour agents LLM
+-- examples/              # Exemples complets
+-- tests/                 # Tests CTest (intégration + unitaires MockTransport)
```

Chaque agent tourne dans son **propre processus** (`fork`), où un thread
d'agent exécute ses behaviours coopératifs (voir "Modèle d'exécution"). La
communication inter-agent utilise **ZeroMQ PUSH/PULL** (IPC local ou TCP
cluster).

---

## Dépendances

```bash
sudo apt install build-essential cmake pkg-config flex bison libboost-all-dev libconfig++-dev libzmq3-dev nlohmann-json3-dev python3 python3-venv
```

Ou, avec GNU Guix, depuis le dépôt (construction, tests et installation) :

```bash
guix build -f guix.scm             # construire et lancer les tests
guix shell -D -f guix.scm          # environnement de développement
guix package -f guix.scm           # installer dans son profil
```

Côté Python des agents LLM (facultatif) :

```bash
pip install ./python               # ou "./python[anthropic]", "./python[openai]"
```

## Build

```bash
mkdir build && cd build
cmake ..
make -j$(nproc)
ctest --output-on-failure
```

Option `-DGAGENT_WITH_SPLANNER=ON` : construit aussi `gagent_splanner`, le
validateur de plans PDDL des agents LLM, avec le planificateur
S-Planner installé au préalable
(`cmake --install` dans S-Planner, puis `find_package(S-Planner)`).
Installation pas à pas et exemples : `doc/pages/planning.rst` ; tutoriel :
`doc/tutorials/llm_planification.rst`.

Option `-DGAGENT_WITH_HPLANNER=ON` : construit aussi `gagent_hplanner`, la
planification hiérarchique (HTN) des agents : calculer, vérifier, exécuter
et replanifier en gardant la hiérarchie, avec le planificateur H-Planner
installé au préalable (1.0.1 ou plus ; `cmake --install` dans H-Planner, puis
`find_package(H-Planner)`). Installation et exemple : `doc/pages/htn.rst`.

Option `-DGAGENT_WITH_EPLANNER=ON` : construit aussi `gagent_eplanner`, la
planification épistémique : planifier qui informer, de quoi et dans quel
ordre, et suivre ce que sait chaque agent, avec le planificateur E-Planner
installé au préalable (`cmake --install` dans E-Planner, puis
`find_package(E-Planner)`). Installation et exemple : `doc/pages/epistemic.rst`.

Avec l'une de ces options, un agent peut aussi **suivre un plan** :
`PlannerBehaviour` (coeur de gAgent) observe, planifie hors du thread de
l'agent, exécute, et replanifie après une surprise ou un échec, en mode
Offline ou Online ; `ClassicalPlanBehaviour`, `HtnPlanBehaviour` et
`EpistemicPlanBehaviour` l'adaptent à chaque planificateur. Voir
`doc/pages/plan_behaviours.rst`.

Lancer la plateforme (AMS + DF, optionnels en mode local) :

```bash
./build/platform/agentplatform &
```

---

## Démarrage rapide

```cpp
#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/AgentCore.hpp>
using namespace gagent;

class Hello : public Behaviour {
public:
    Hello(Agent* ag) : Behaviour(ag) {}
    void action() override {
        std::cout << "Hello from agent!\n";
        done_ = true;
    }
    bool done() override { return done_; }
private:
    bool done_ = false;
};

class MyAgent : public Agent {
public:
    void setup()    override { addBehaviour(new Hello(this)); }
    void takeDown() override { /* acl_unlink si messagerie utilisée */ }
};

int main() {
    AgentCore::initAgentSystem();
    MyAgent ag;
    ag.init();
    AgentCore::syncAgentSystem();
}
```

---

## Protocoles FIPA disponibles

| Protocole | Classes | Flux |
|-----------|---------|------|
| Contract Net (SC00029H) | `ContractNetInitiator` / `ContractNetParticipant` | CFP -> PROPOSE -> ACCEPT/REJECT -> INFORM |
| Iterated Contract Net (SC00030H) | `IteratedContractNetInitiator` / `ContractNetParticipant` | CFP -> PROPOSE -> [CFP révisé -> PROPOSE]* -> ACCEPT/REJECT -> INFORM |
| Propose (SC00036H) + Cancel | `ProposeInitiator` / `ProposeResponder` | PROPOSE -> ACCEPT/REJECT ; CANCEL -> INFORM/FAILURE |
| Subscribe-Notify (SC00035H) | `SubscribeInitiator` / `SubscribeParticipant` | SUBSCRIBE -> AGREE -> INFORM* |
| Request (SC00026H) | `RequestInitiator` / `RequestParticipant` | REQUEST -> [AGREE ->] INFORM/REFUSE/FAILURE |
| Brokering (SC00033H) | `BrokeringInitiator` / `BrokeringParticipant` | PROXY -> AGREE -> le courtier trouve les agents au DF, leur transmet l'acte et relaie leurs réponses |
| Recruiting (SC00034H) | `RecruitingInitiator` / `RecruitingParticipant` | PROXY -> AGREE -> le recruteur transmet l'acte ; les agents répondent directement (`:reply-to`) |
| Request-When (SC00028H) | `RequestWhenInitiator` / `RequestWheneverInitiator` / `RequestWhenParticipant` | REQUEST_WHEN -> AGREE -> [la condition devient vraie] -> INFORM/FAILURE ; REQUEST_WHENEVER refait l'action |

### Exemple - Protocole Request

```cpp
#include <gagent/protocols/Request.hpp>
using namespace gagent::protocols;

// Côté client
class MyRequester : public RequestInitiator {
public:
    MyRequester(Agent* ag)
        : RequestInitiator(ag, "alice", "bob", "add(3,4)", "math") {}

    void handleInform(const ACLMessage& msg) override {
        std::cout << "Résultat : " << msg.getContent() << "\n";
    }
};

// Côté serveur - réponse directe
class MyServer : public RequestParticipant {
public:
    MyServer(Agent* ag) : RequestParticipant(ag, "bob") {}

    ACLMessage handleRequest(const ACLMessage& req) override {
        auto reply = req.createReply(ACLMessage::Performative::INFORM);
        reply.setContent("7");
        return reply;
    }
};

// Côté serveur - traitement long (FIPA SC00026H §3.4)
class SlowServer : public RequestParticipant {
public:
    SlowServer(Agent* ag) : RequestParticipant(ag, "bob") {}

    // Retourner true -> AGREE envoyé immédiatement, INFORM après traitement
    bool prepareAgree(const ACLMessage&) override { return true; }

    ACLMessage handleRequest(const ACLMessage& req) override {
        std::this_thread::sleep_for(std::chrono::seconds(5)); // traitement long
        auto reply = req.createReply(ACLMessage::Performative::INFORM);
        reply.setContent("done");
        return reply;
    }
};
```

### Exemple - Contract Net

```cpp
#include <gagent/protocols/ContractNet.hpp>
using namespace gagent::protocols;

class MyInitiator : public ContractNetInitiator {
public:
    MyInitiator(Agent* ag, std::vector<AgentIdentifier> parts)
        : ContractNetInitiator(ag, "manager", cfp, parts) {}

    std::vector<std::string> selectProposals(
            const std::vector<ACLMessage>& proposals) override {
        // Accepter la meilleure offre
        return { proposals[0].getSender().name };
    }
    void handleInform(const ACLMessage& msg) override {
        std::cout << "Tâche accomplie : " << msg.getContent() << "\n";
    }
};

class MyWorker : public ContractNetParticipant {
public:
    MyWorker(Agent* ag, const std::string& name)
        : ContractNetParticipant(ag, name) {}

    ACLMessage prepareProposal(const ACLMessage&) override {
        ACLMessage p(ACLMessage::Performative::PROPOSE);
        p.setContent("coût:42");
        return p;
    }
    ACLMessage executeTask(const ACLMessage&) override {
        ACLMessage r(ACLMessage::Performative::INFORM);
        r.setContent("tâche exécutée");
        return r;
    }
};
```

---

## Transport de messagerie

Les protocoles FIPA n'ont aucune dépendance directe sur ZeroMQ. Ils passent
par l'interface `ITransport` injectée dans l'agent.

### Transport par défaut (ZeroMQ)

```
Agent::transport() -> ZmqTransport -> AclMQ (ZMQ PUSH/PULL IPC/TCP)
```

Aucune configuration nécessaire - `ZmqTransport` est instancié automatiquement.

### Injecter un transport custom

```cpp
class EmailTransport : public gagent::messaging::ITransport {
public:
    EmailTransport(const SmtpConfig& cfg) : smtp_(cfg) {}

    std::string bind(const std::string& name) override {
        return "mailto:" + name + "@myplatform.org";
    }
    bool send(const std::string& to, const ACLMessage& msg) override {
        return smtp_.sendMail(to + "@myplatform.org", msg.toString());
    }
    std::optional<ACLMessage> receive(const std::string& name,
                                      int timeout_ms) override {
        auto raw = imap_.poll(name, timeout_ms);
        if (!raw) return std::nullopt;
        return ACLMessage::parse(*raw);
    }
    void unlink(const std::string&) override {}
    void flush()                    override {}
private:
    SmtpClient smtp_;
    ImapClient imap_;
};

// Dans main(), avant agent.init() :
MyAgent agent;
agent.setTransport(std::make_shared<EmailTransport>(smtpConfig));
agent.init();
```

Les protocoles ContractNet, Request et SubscribeNotify fonctionnent sans aucune
modification quel que soit le transport injecté. La boîte aux lettres de l'agent
est alors le seul appelant de `receive()`, depuis un thread qui lui est propre ;
un transport peut aussi pousser lui-même les messages entrants en
implémentant `bindPush(name, deliver)` (c'est ce que font `ZmqTransport` et
`MockTransport`).

## Environnement partagé

L'environnement est un espace partagé d'**entrées** que les agents (et
tout autre programme) lisent, écrivent et surveillent. Une entrée est un
agent, un objet ou autre chose : `{id, type, author, created_by,
created_ms, modified_ms, version, expires_ms, attrs}`, où `attrs` est un
objet JSON.

- **Les écritures ne bloquent jamais** l'agent (ZeroMQ) : `put`, `merge`,
  `unset`, `remove`, avec une durée de vie facultative (`ttl_ms`).
- **L'auteur est noté par l'environnement**, comme l'expéditeur d'un
  message ACL : le nom de l'agent dont le processus écrit. L'agent camera
  qui écrit `cube-1` donne `author = camera`, `id = cube-1`.
- **Un numéro de version global** : tous les agents voient les changements
  dans le même ordre ; `GET`, `QUERY`, `SINCE <n>` et `JOURNAL` lisent
  l'état et l'historique.
- **`EnvWatchBehaviour`** dort jusqu'à ce qu'un changement passe son
  filtre (type, id, clés) et le reçoit dans la boucle de l'agent, avec les
  valeurs avant et après et l'auteur ; en local, environ une milliseconde
  après l'écriture.
- **Un canal de diffusion** par espace (`EnvClient::broadcast`).

```cpp
#include <gagent/env/EnvWatchBehaviour.hpp>

gagent::platform::EnvClient env;
env.put("cube-1", {{"color", "rouge"}}, {/*type*/ "object"});

class Vigie : public gagent::EnvWatchBehaviour {
public:
    explicit Vigie(gagent::Agent* ag) : EnvWatchBehaviour(ag, filtre()) {}
    static gagent::platform::EnvFilter filtre() {
        gagent::platform::EnvFilter f;
        f.type = "object";
        return f;
    }
    void onEvent(const gagent::EnvEvent& ev) override {
        std::cout << ev.kind << " " << ev.id << " par " << ev.author << "\n";
    }
};
```

Détails : `doc/api/env.rst`.

**Plusieurs plateformes sur une machine.** `GAGENT_INSTANCE=nom` donne à
une plateforme, à ses agents et à son environnement leurs propres sockets
et files (`/tmp/gagent_<nom>_*`) : deux sessions ou deux séries de tests ne
se mélangent jamais.

---

## Tests unitaires avec MockTransport

`MockTransport` permet de tester les protocoles FIPA sans fork, sans ZeroMQ
et sans délais réseau. Les state machines sont pilotées manuellement.

```cpp
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/Request.hpp>

auto bus = std::make_shared<MockBus>();

// Agents de test (pas de fork, pas d'init())
class StubAgent : public Agent {
public:
    explicit StubAgent(std::shared_ptr<ITransport> t) { setTransport(std::move(t)); }
    void setup() override {}
};

StubAgent alice(std::make_shared<MockTransport>(bus));
StubAgent bob  (std::make_shared<MockTransport>(bus));

// Behaviours instanciés directement
MyRequester req(&alice, ...);
MyServer    srv(&bob,   ...);

req.onStart();  srv.onStart();
req.action();   // envoie REQUEST dans le bus mémoire
srv.action();   // reçoit REQUEST -> envoie INFORM
req.action();   // reçoit INFORM -> handleInform()

assert(req.done());
```

---

## Agent LLM (LlmAgent)

Un agent LLM est un agent gAgent : on hérite de `LlmAgent` et on décrit le
script, les outils proposés au LLM et le garde-fou.

```cpp
#include <gagent/python/LlmAgent.hpp>

class Coordinateur : public python::LlmAgent {
protected:
    void configure(python::PythonConfig& cfg) override {     // obligatoire
        cfg.script        = "coordinateur.py";
        cfg.system_prompt = "Tu répartis des tâches entre des exécutants.";
    }
    void declareTools(tools::ToolRegistry& outils) override {      // facultatif
        outils.add(specAssign(), [this](const std::string& args) { return confier(args); });
    }
    void declareValidators(tools::ToolRegistry& outils) override { // facultatif
        outils.addValidator(std::make_shared<tools::FunctionValidator>("capacite", regle));
    }
};
```

**Le LLM propose, les validateurs vérifient, l'agent exécute** : un outil
marqué `world_effect` n'est exécuté que si tous les validateurs l'acceptent ;
sinon le LLM reçoit la raison du refus et peut proposer autre chose. Les
outils sont décrits au format MCP (`name`, `description`, `inputSchema`).
`PythonBehaviour` reste utilisable directement, pour ajouter un LLM à un
agent quelconque.

Côté script, `gagent_py.llm` branche le LLM de son choix, outils compris :

```python
from gagent_py.llm import connect, Assistant
Assistant(connect("anthropic")).run()     # ou "openai", "ollama", "echo"
```

```bash
OPENAI_API_KEY=sk-... ./build/examples/llm_agent      # sans clé : mode écho
```

L'agent n'attend jamais le script : chaque événement porte un identifiant,
une réponse trop lente (délai par requête, 30 s par défaut) est ignorée au
lieu d'être attribuée à l'événement suivant, et une réponse peut contenir
plusieurs actions. `PythonConfig` choisit l'interpréteur (venv, conda), ses
arguments, son environnement et son répertoire. L'exemple fourni appelle
OpenAI ; le tutoriel montre aussi Ollama (le script peut appeler n'importe
quel LLM). Pour une expérience reproductible, les échanges enregistrés en
mode réel (`record_path`) se rejouent en simulation (`replay_path`), sans
Python ni LLM.

```cpp
void configure(PythonConfig& cfg) override {
    cfg.script = "agent.py";
    cfg.python = "/home/moi/venvs/llm/bin/python";
    cfg.env["OPENAI_API_KEY"] = cle;
}
```

---

## Logging structuré

```bash
GAGENT_LOG_DIR=logs ./build/examples/demo_visualization   # un fichier par processus
gagent-trace check logs/                                   # ce qui s'est mal passé
gagent-trace seq logs/ --format mermaid                    # diagramme de séquence
cat logs/*.jsonl | jq .
```

```json
{"schema":1,"ts":"2026-04-01T10:00:00.123Z","mono_us":81234567,"seq":12,"agent":"alice","pid":12340,"level":"info","event":"acl_send","from":"alice","to":"bob","perf":"request","conv":"req-alice-123","msg":"alice-12340-9f3c21aa-7","content":"add(3,4)"}
{"schema":1,"ts":"2026-04-01T10:00:00.145Z","mono_us":81256102,"seq":5,"agent":"bob","pid":12345,"level":"info","event":"acl_recv","to":"bob","from":"alice","perf":"request","conv":"req-alice-123","msg":"alice-12340-9f3c21aa-7","content":"add(3,4)"}
```

Chaque ligne commence par la même enveloppe ; `msg` identifie un message ACL
des deux côtés. `GAGENT_LOG=fichier.jsonl` écrit toujours tout dans un seul fichier.

Événements disponibles : `acl_send`, `acl_recv`, `acl_error`, `agent_start`, `agent_migrate`.

---

## Modèle d'exécution

Un **processus par agent** (`init()` fait un `fork()`) : isolation des pannes,
limites de ressources par agent, contrôle par signaux via `agentmanager`.
Dans ce processus, **un thread d'agent** exécute les behaviours à tour de rôle :
ils sont **coopératifs**, `action()` ne bloque jamais.

```cpp
class Serveur : public Behaviour {
public:
    explicit Serveur(Agent* ag) : Behaviour(ag) { listen("bob"); }
    void onStart() override { claim(MessageTemplate::forPerformatives({ACLMessage::Performative::REQUEST})); }
    void action() override {
        if (auto m = receive()) { repondre(*m); return; }   // sans attendre
        block();                                            // rien : attendre un message
    }
    bool done() override { return false; }
};
```

- **Attente** : `block()`, `block(d)`, `blockUntil(t)` ; réveil par un message
  aiguillé vers le behaviour, par l'échéance, ou par `restart()`.
- **Réception** : une boîte aux lettres par file, lue par **un seul** thread
  (lecteur ZeroMQ du processus). Chaque message va au behaviour qui le
  réclame : par conversation-id, puis par protocole, puis par performative ;
  sinon il attend en file par défaut. **Aucun message n'est jeté** : un agent
  peut héberger Request, Contract Net et Subscribe-Notify sous le même nom.
- **Calcul long** (planificateur, LLM) : `runAsync(f)` l'exécute sur un pool de
  workers ; le behaviour est réveillé quand le résultat est prêt.
- **Code bloquant existant** : l'envelopper dans un `ThreadedBehaviour` (ou
  `addThreadedBehaviour(b)`) - il retrouve son thread dédié. `acl_receive()` et
  `transport().receive()` restent utilisables : ils lisent la file par défaut
  de la boîte de l'agent, sans toucher au socket. `PythonBehaviour` est
  coopératif : un thread lit la sortie du script et remet chaque réponse au
  thread de l'agent.
- **Temps** : `now()` et les échéances passent par l'horloge de l'exécuteur
  (réelle, ou virtuelle avec `SimExecutor` pour les tests et la simulation).

### Simulation reproductible

`SimExecutor` exécute tous les agents dans un processus, sur un thread, en
**temps virtuel** ; `SimTransport` y simule délais, pertes et ordre des
messages. Même graine et mêmes paramètres donnent une trace JSON Lines
identique octet pour octet.

```cpp
SimExecutor::Options o;
o.seed = 42;
o.default_link.delay = laws::uniform(1ms, 20ms);
o.default_link.loss  = 0.1;                       // 10 % de messages perdus
SimExecutor sim(o);
sim.add(alice);
sim.add(bob);
sim.runUntil(time::fromMicros(60'000'000));       // 60 s virtuelles
```

Les calculs longs se modélisent avec `runAsync` ; le résultat est livré à t + delta :

```cpp
AsyncOptions opt;
opt.sim_duration = laws::exponential(40ms);       // delta tiré d'une loi
auto plan = runAsync([p = probleme_] { return planificateur.resoudre(p); }, opt);
block();                                          // réveil quand le plan est prêt
```

Le protocole FIPA Propose (`ProposeInitiator`, `ProposeResponder`, avec
annulation) complète Request, Contract Net et Subscribe-Notify.

Un agent à 4 behaviours coopératifs utilise 3 threads (agent, lecteur ZeroMQ,
signaux) contre 6 auparavant.

---

## Sécurité - mode cluster

> **Le mode cluster n'authentifie rien.** Il suppose un **réseau de confiance** :
> LAN privé, VPN (WireGuard...) ou pare-feu restreignant les ports aux seules IP
> des noeuds. Ne l'exposez pas sur Internet.

En mode local (par défaut), AMS et DF passent par des sockets Unix dans `/tmp` -
accès limité aux utilisateurs de la machine. Le mode `--master` bascule ces
services sur TCP, en écoute sur toutes les interfaces, sans mot de passe ni
chiffrement. Un tiers ayant accès au réseau peut alors :

| Surface | Conséquence |
|---|---|
| AMS TCP (40011) | `REGISTER_ENDPOINT bob 0 tcp://pirate:5555` détourne silencieusement **tous les messages destinés à `bob`** ; `DEREGISTER bob` coupe l'agent |
| DF TCP (40012) | Publier de faux services, désenregistrer les vrais |
| Migration (40016) | `ARRIVE <type> <nom>` fait **instancier des agents** sur le noeud (types enregistrés via `registerType()`, sans limite de nombre) |
| Endpoints ZMQ (50000+) | Injecter des messages ACL arbitraires dans n'importe quel agent, avec un `:sender` librement choisi |

Le champ `:sender` d'un message ACL est déclaratif : ne fondez aucun privilège
dessus en déploiement multi-machine.

**Recommandations** - isoler le cluster (VPN ou pare-feu par IP) ; ne démarrer
`AgentFactory::startMigrationServer()` que si la migration est utilisée (il est
désactivé par défaut) ; ne pas exposer `agentview` (`0.0.0.0:8080`, sans
authentification) hors de `localhost` ; ne pas faire transiter de données
sensibles dans le champ `:content`, qui circule en clair.

Ces limites sont assumées - gAgent est une plateforme de recherche. Détail
complet et exemples de règles pare-feu : `doc/tutorials/platform_multihost.rst`,
section "Modèle de menace".

---

## Tests

```bash
cd build && ctest --output-on-failure
```

| Test | Type | Durée |
|------|------|-------|
| `two_agents_acl` | Intégration ZMQ | ~0.1s |
| `test_nsap` | Intégration AMS | ~0.6s |
| `test_acl` | Unitaire ACL parser | ~0.01s |
| `test_platform` | AMS + DF sur une plateforme privée, vivacité des agents | ~0.2s |
| `test_contract_net` | Intégration ZMQ | ~0.5s |
| `test_iterated_contract_net` | Iterated Contract Net : rondes, relance partielle, nombre maximal de rondes, refus, délai, annulation (simulation) | ~0.1s |
| `test_request` | Intégration ZMQ | ~3.4s |
| `test_subscribe_notify` | Intégration ZMQ | ~14s |
| `test_concurrent_send` | Intégration ZMQ | ~0.1s |
| `test_robustness` | Arrêt, noms et files avec de vrais processus | ~6s |
| `test_environment` | Environnement partagé : entrées, auteur, événements, watchers, journal, latence | ~17s |
| `test_install_consumer` | Projet extérieur qui utilise la bibliothèque installée | ~6s |
| `test_mock_transport` | **Unitaire MockTransport** | **~0.01s** |
| `test_behaviours` | Cycle de vie des behaviours | ~0.02s |
| `test_clock_random` | Horloges, générateur, lois, trace JSON | ~0.3s |
| `test_exit_flush` | Derniers messages d'un agent qui se termine | ~0.1s |
| `test_multiprotocol` | Request + Contract Net + Subscribe sous un même nom | ~0.01s |
| `test_mailbox_stress` | 8 threads x 250 messages, ZeroMQ réel | ~0.1s |
| `test_executor` | block / runAsync / Waker / Ticker / ThreadedBehaviour, threads par agent | ~1s |
| `test_sim_transport` | Délais, pertes (10^5 messages), FIFO du SimTransport | ~1.2s |
| `test_propose` | Protocole Propose, annulation, 10 % de perte | ~0.1s |
| `test_brokering` | Brokering et Recruiting en simulation, `:reply-to` suivi par les participants | ~0.1s |
| `test_brokering_platform` | Brokering et Recruiting sur une vraie plateforme (`agentplatform --fipa`) | ~1s |
| `test_request_when` | Request-When et Request-Whenever : condition, délais, annulation, courtier ; appels depuis d'autres threads | ~0.1s |
| `test_sim_determinism` | Trace identique octet pour octet (même processus et autre processus) | ~0.1s |
| `test_sim_protocols` | Jumeaux simulés de Request, Contract Net, Subscribe ; échéance d'1 h virtuelle | ~0.01s |
| `test_python_behaviour` | PythonBehaviour v2 : réponse lente, actions multiples, venv, JSON piégé, script v1 | ~24s |
| `test_python_replay` | Enregistrer puis rejouer les échanges LLM en simulation | ~0.3s |
| `test_tools` | Outils proposés à un LLM : registre, appels, outil long, rejeu | ~1.5s |
| `test_validators` | Garde-fou : refus avec la raison, rien d'exécuté, messages ACL | ~0.3s |
| `test_llm_agent` | LlmAgent : outils, garde-fou et behaviour C++, en réel puis en rejeu ; chaîne complète avec `gagent_py.llm` | ~0.5s |
| `test_pddl_planner` | Validateur de plans PDDL (avec `-DGAGENT_WITH_SPLANNER=ON`) | ~0.1s |
| `test_htn_planner` | Planification HTN : calcul, vérification, replanification, threads (avec `-DGAGENT_WITH_HPLANNER=ON`) | ~0.1s |
| `test_epistemic_planner` | Planification épistémique : calcul, vérification, suivi des connaissances, threads (avec `-DGAGENT_WITH_EPLANNER=ON`) | ~0.1s |
| `test_classical_plan_behaviour` | PlannerBehaviour PDDL : écart, replanification, Online, annulation (avec `-DGAGENT_WITH_SPLANNER=ON`) | ~0.01s |
| `test_htn_plan_behaviour` | PlannerBehaviour HTN : réparation hiérarchique, actions longues, temps réel (avec `-DGAGENT_WITH_HPLANNER=ON`) | ~0.05s |
| `test_epistemic_plan_behaviour` | PlannerBehaviour épistémique : croyance, observation, information hors plan (avec `-DGAGENT_WITH_EPLANNER=ON`) | ~0.01s |
| `test_python_llm` | Fournisseurs LLM de `gagent_py` (Anthropic, OpenAI, Ollama, echo) avec de faux clients | ~0.1s |
| `example_sim_delegation` | Exemple de délégation de tâches simulée : trace comparée à la référence | ~0.01s |
| `example_pddl_check` | Exemple : calculer et vérifier des plans PDDL (avec `-DGAGENT_WITH_SPLANNER=ON`) | ~0.01s |
| `example_llm_planner` | Exemple : agent LLM (de démonstration) qui planifie sous le contrôle de S-Planner | ~0.4s |
| `example_htn_check` | Exemple : plan hiérarchique, vérification, replanification après une surprise (avec `-DGAGENT_WITH_HPLANNER=ON`) | ~0.01s |
| `example_epistemic_check` | Exemple : qui informer en privé pour que bob et carol sachent et pas dave (avec `-DGAGENT_WITH_EPLANNER=ON`) | ~0.01s |
| `example_htn_robot` | Exemple : un robot suit un plan HTN et replanifie quand un collègue livre à sa place (avec `-DGAGENT_WITH_HPLANNER=ON`) | ~0.01s |
| `example_epistemic_meeting` | Exemple : un plan épistémique exécuté par messages ACL entre quatre agents (avec `-DGAGENT_WITH_EPLANNER=ON`) | ~0.01s |

---

## Licence

Licence publique générale GNU, version 3 ou (à votre choix) toute version
ultérieure (GPL-3.0-or-later) - voir `LICENSE`.
