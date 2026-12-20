<p align="center"><img src="doc/_static/gagent-logo.png" alt="gAgent" width="240"></p>

# gAgent - C++17 FIPA Multi-Agent Platform

**English** - [Français](README_fr.md)

[![C++17](https://img.shields.io/badge/C++-17-blue.svg)](https://en.cppreference.com/w/cpp/17)
[![FIPA](https://img.shields.io/badge/FIPA-ACL-orange.svg)](https://web.archive.org/web/20250719195949/http://www.fipa.org/specs/fipa00061/)
[![License: GPL v3](https://img.shields.io/badge/license-GPLv3-blue.svg)](LICENSE)

**gAgent** is a C++17 multi-agent platform compliant with the **FIPA ACL** standard,
designed for **neuro-symbolic planning**: combining symbolic agents
(PDDL, HTN) with generative agents (LLMs through `PythonBehaviour`).

The detailed documentation and tutorials are available in English (`doc/en/`) and in French (`doc/`).

---

## Features

- **FIPA agents** - full life cycle (init, active, suspend, wait, transit, delete)
- **Cooperative behaviours** - one thread per agent, `block()` / `receive()`, no message lost between behaviours, `runAsync` for long computations
- **ACL messaging** - Flex/Bison parser, ZeroMQ PUSH/PULL transport, FIPA performatives
- **Abstract transport** - pluggable `ITransport` interface (ZMQ by default, Email, Mock...)
- **AMS** - central agent registry (Unix socket)
- **DF** - service directory with search by type/ontology
- **FIPA protocols** - Contract Net (SC00029H), Subscribe-Notify (SC00035H), Request (SC00026H)
- **PythonBehaviour** - C++ <-> Python bridge for LLM agents (OpenAI, Ollama...)
- **Structured logging** - JSON Lines through `GAGENT_LOG_DIR` (one file per process) or `GAGENT_LOG`, message identifiers, `gagent-trace` to merge and check the logs
- **Web visualization** - `agentview` HTTP+SVG, no external dependency
- **CLI** - `agentmanager` to list, suspend, kill agents and search services
- **Unit tests** - `MockTransport` to test protocols without fork or ZMQ
- **Shared environment** - entries read, written and watched by agents, author noted by the platform, `EnvWatchBehaviour`, broadcast channel
- **Several platforms per machine** - `GAGENT_INSTANCE`

---

## Architecture

```
gAgent/
+-- include/gagent/
|   +-- core/              # Agent, Behaviour (Simple/Cyclic/FSM/Composite), AgentCore
|   +-- messaging/
|   |   +-- ACLMessage.hpp        # FIPA ACL messages
|   |   +-- ITransport.hpp        # Abstract transport interface
|   |   +-- ZmqTransport.hpp      # ZeroMQ implementation (default)
|   |   +-- MockTransport.hpp     # In-memory transport (unit tests)
|   |   +-- AclMQ.hpp             # acl_bind/send/receive/unlink functions
|   +-- protocols/
|   |   +-- ContractNet.hpp       # FIPA SC00029H
|   |   +-- Request.hpp           # FIPA SC00026H (with deferred AGREE+INFORM)
|   |   +-- SubscribeNotify.hpp   # FIPA SC00035H
|   +-- platform/          # AMSClient, DFClient, PlatformConfig
|   +-- python/            # PythonBehaviour (LLM bridge)
|   +-- utils/             # Logger (text + JSON Lines), ErrorHandler
+-- src/                   # Implementations
+-- platform/              # AMS and DF daemons, agentmanager, agentview
+-- python/gagent_py/      # Python library for LLM agents
+-- examples/              # Complete examples
+-- tests/                 # CTest tests (integration + MockTransport unit tests)
```

Each agent runs in its **own process** (`fork`), where an agent thread
runs its cooperative behaviours (see "Execution model"). Inter-agent
communication uses **ZeroMQ PUSH/PULL** (local IPC or TCP across a cluster).

---

## Dependencies

```bash
sudo apt install build-essential cmake pkg-config flex bison libboost-all-dev libconfig++-dev libzmq3-dev nlohmann-json3-dev python3 python3-venv
```

Or, with GNU Guix, from the repository (build, tests and installation):

```bash
guix build -f guix.scm             # build and run the tests
guix shell -D -f guix.scm          # development environment
guix package -f guix.scm           # install into your profile
```

Python side of LLM agents (optional):

```bash
pip install ./python               # or "./python[anthropic]", "./python[openai]"
```

## Build

```bash
mkdir build && cd build
cmake ..
make -j$(nproc)
ctest --output-on-failure
```

Option `-DGAGENT_WITH_SPLANNER=ON` also builds `gagent_splanner`, the PDDL
plan validator for LLM agents, using the S-Planner planner, which must be
installed first (`cmake --install` in S-Planner, then
`find_package(S-Planner)`). Step-by-step installation and examples:
`doc/en/pages/planning.rst`; tutorial: `doc/en/tutorials/llm_planification.rst`.

Option `-DGAGENT_WITH_HPLANNER=ON` also builds `gagent_hplanner`,
hierarchical (HTN) planning for agents: compute, check, execute and replan
while keeping the hierarchy, using the H-Planner planner, which must be
installed first (`cmake --install` in H-Planner, then
`find_package(H-Planner)`; 1.0.1 or later). Installation and example: `doc/en/pages/htn.rst`.

Option `-DGAGENT_WITH_EPLANNER=ON` also builds `gagent_eplanner`, epistemic
planning: plan who to inform, of what and in which order, and follow what
each agent knows, using the E-Planner planner, which must be installed
first (`cmake --install` in E-Planner, then `find_package(E-Planner)`).
Installation and example: `doc/en/pages/epistemic.rst`.

With any of these options, an agent can also **follow a plan**:
`PlannerBehaviour` (gAgent core) observes, plans off the agent thread,
executes, and replans after a surprise or a failure, in Offline or Online
mode; `ClassicalPlanBehaviour`, `HtnPlanBehaviour` and
`EpistemicPlanBehaviour` adapt it to each planner. See
`doc/en/pages/plan_behaviours.rst`.

Start the platform (AMS + DF, optional in local mode):

```bash
./build/platform/agentplatform &
```

---

## Quick start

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
    void takeDown() override { /* acl_unlink if messaging is used */ }
};

int main() {
    AgentCore::initAgentSystem();
    MyAgent ag;
    ag.init();
    AgentCore::syncAgentSystem();
}
```

---

## Available FIPA protocols

| Protocol | Classes | Flow |
|-----------|---------|------|
| Contract Net (SC00029H) | `ContractNetInitiator` / `ContractNetParticipant` | CFP -> PROPOSE -> ACCEPT/REJECT -> INFORM |
| Iterated Contract Net (SC00030H) | `IteratedContractNetInitiator` / `ContractNetParticipant` | CFP -> PROPOSE -> [revised CFP -> PROPOSE]* -> ACCEPT/REJECT -> INFORM |
| Propose (SC00036H) + Cancel | `ProposeInitiator` / `ProposeResponder` | PROPOSE -> ACCEPT/REJECT ; CANCEL -> INFORM/FAILURE |
| Subscribe-Notify (SC00035H) | `SubscribeInitiator` / `SubscribeParticipant` | SUBSCRIBE -> AGREE -> INFORM* |
| Request (SC00026H) | `RequestInitiator` / `RequestParticipant` | REQUEST -> [AGREE ->] INFORM/REFUSE/FAILURE |
| Brokering (SC00033H) | `BrokeringInitiator` / `BrokeringParticipant` | PROXY -> AGREE -> the broker finds the agents in the DF, forwards the act and relays their replies |
| Recruiting (SC00034H) | `RecruitingInitiator` / `RecruitingParticipant` | PROXY -> AGREE -> the recruiter forwards the act; the agents reply directly (`:reply-to`) |
| Request-When (SC00028H) | `RequestWhenInitiator` / `RequestWheneverInitiator` / `RequestWhenParticipant` | REQUEST_WHEN -> AGREE -> [the condition becomes true] -> INFORM/FAILURE ; REQUEST_WHENEVER repeats the action |

### Example - Request protocol

```cpp
#include <gagent/protocols/Request.hpp>
using namespace gagent::protocols;

// Client side
class MyRequester : public RequestInitiator {
public:
    MyRequester(Agent* ag)
        : RequestInitiator(ag, "alice", "bob", "add(3,4)", "math") {}

    void handleInform(const ACLMessage& msg) override {
        std::cout << "Result: " << msg.getContent() << "\n";
    }
};

// Server side - direct answer
class MyServer : public RequestParticipant {
public:
    MyServer(Agent* ag) : RequestParticipant(ag, "bob") {}

    ACLMessage handleRequest(const ACLMessage& req) override {
        auto reply = req.createReply(ACLMessage::Performative::INFORM);
        reply.setContent("7");
        return reply;
    }
};

// Server side - long processing (FIPA SC00026H §3.4)
class SlowServer : public RequestParticipant {
public:
    SlowServer(Agent* ag) : RequestParticipant(ag, "bob") {}

    // Return true -> AGREE sent at once, INFORM after processing
    bool prepareAgree(const ACLMessage&) override { return true; }

    ACLMessage handleRequest(const ACLMessage& req) override {
        std::this_thread::sleep_for(std::chrono::seconds(5)); // long processing
        auto reply = req.createReply(ACLMessage::Performative::INFORM);
        reply.setContent("done");
        return reply;
    }
};
```

### Example - Contract Net

```cpp
#include <gagent/protocols/ContractNet.hpp>
using namespace gagent::protocols;

class MyInitiator : public ContractNetInitiator {
public:
    MyInitiator(Agent* ag, std::vector<AgentIdentifier> parts)
        : ContractNetInitiator(ag, "manager", cfp, parts) {}

    std::vector<std::string> selectProposals(
            const std::vector<ACLMessage>& proposals) override {
        // Accept the best offer
        return { proposals[0].getSender().name };
    }
    void handleInform(const ACLMessage& msg) override {
        std::cout << "Task done: " << msg.getContent() << "\n";
    }
};

class MyWorker : public ContractNetParticipant {
public:
    MyWorker(Agent* ag, const std::string& name)
        : ContractNetParticipant(ag, name) {}

    ACLMessage prepareProposal(const ACLMessage&) override {
        ACLMessage p(ACLMessage::Performative::PROPOSE);
        p.setContent("cost:42");
        return p;
    }
    ACLMessage executeTask(const ACLMessage&) override {
        ACLMessage r(ACLMessage::Performative::INFORM);
        r.setContent("task executed");
        return r;
    }
};
```

---

## Messaging transport

FIPA protocols have no direct dependency on ZeroMQ. They go through the
`ITransport` interface injected into the agent.

### Default transport (ZeroMQ)

```
Agent::transport() -> ZmqTransport -> AclMQ (ZMQ PUSH/PULL IPC/TCP)
```

No configuration needed - `ZmqTransport` is created automatically.

### Injecting a custom transport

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

// In main(), before agent.init():
MyAgent agent;
agent.setTransport(std::make_shared<EmailTransport>(smtpConfig));
agent.init();
```

The ContractNet, Request and SubscribeNotify protocols work unchanged
whatever transport is injected. The agent's mailbox is then the only caller
of `receive()`, from a thread of its own; a transport can also push incoming
messages itself by implementing `bindPush(name, deliver)` (as `ZmqTransport`
and `MockTransport` do).

## Shared environment

The environment is a shared space of **entries** that agents (and any
other program) read, write and watch. An entry is an agent, an object or
anything else: `{id, type, author, created_by, created_ms, modified_ms,
version, expires_ms, attrs}`, with `attrs` a JSON object.

- **Writes never block** the agent (ZeroMQ): `put`, `merge`, `unset`,
  `remove`, with an optional lifetime (`ttl_ms`).
- **The author is noted by the environment**, like the sender of an ACL
  message: the name of the agent whose process writes. The camera agent
  writing `cube-1` gives `author = camera`, `id = cube-1`.
- **A global version number**: every agent sees the changes in the same
  order; `GET`, `QUERY`, `SINCE <n>` and `JOURNAL` read the state and the
  history.
- **`EnvWatchBehaviour`** sleeps until a change passes its filter (type,
  id, keys) and receives it in the agent's loop, with the old and new
  values and the author; locally about one millisecond after the write.
- **A broadcast channel** per space (`EnvClient::broadcast`).

```cpp
#include <gagent/env/EnvWatchBehaviour.hpp>

gagent::platform::EnvClient env;
env.put("cube-1", {{"color", "red"}}, {/*type*/ "object"});

class Lookout : public gagent::EnvWatchBehaviour {
public:
    explicit Lookout(gagent::Agent* ag) : EnvWatchBehaviour(ag, filter()) {}
    static gagent::platform::EnvFilter filter() {
        gagent::platform::EnvFilter f;
        f.type = "object";
        return f;
    }
    void onEvent(const gagent::EnvEvent& ev) override {
        std::cout << ev.kind << " " << ev.id << " by " << ev.author << "\n";
    }
};
```

Details: `doc/en/api/env.rst`.

**Several platforms on one machine.** `GAGENT_INSTANCE=name` gives a
platform, its agents and its environment their own sockets and queues
(`/tmp/gagent_<name>_*`), so that two sessions or two test runs never mix.

---

## Unit tests with MockTransport

`MockTransport` lets you test FIPA protocols without fork, without ZeroMQ
and without network delays. The state machines are driven by hand.

```cpp
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/Request.hpp>

auto bus = std::make_shared<MockBus>();

// Test agents (no fork, no init())
class StubAgent : public Agent {
public:
    explicit StubAgent(std::shared_ptr<ITransport> t) { setTransport(std::move(t)); }
    void setup() override {}
};

StubAgent alice(std::make_shared<MockTransport>(bus));
StubAgent bob  (std::make_shared<MockTransport>(bus));

// Behaviours created directly
MyRequester req(&alice, ...);
MyServer    srv(&bob,   ...);

req.onStart();  srv.onStart();
req.action();   // sends REQUEST on the in-memory bus
srv.action();   // receives REQUEST -> sends INFORM
req.action();   // receives INFORM -> handleInform()

assert(req.done());
```

---

## LLM agent (LlmAgent)

An LLM agent is a gAgent agent: inherit from `LlmAgent` and describe the
script, the tools offered to the LLM and the guard.

```cpp
#include <gagent/python/LlmAgent.hpp>

class Coordinator : public python::LlmAgent {
protected:
    void configure(python::PythonConfig& cfg) override {          // required
        cfg.script        = "coordinator.py";
        cfg.system_prompt = "You assign tasks to workers.";
    }
    void declareTools(tools::ToolRegistry& tools) override {       // optional
        tools.add(assignSpec(), [this](const std::string& args) { return assign(args); });
    }
    void declareValidators(tools::ToolRegistry& tools) override {  // optional
        tools.addValidator(std::make_shared<tools::FunctionValidator>("capacity", rule));
    }
};
```

**The LLM proposes, the validators check, the agent executes**: a tool
marked `world_effect` runs only if every validator accepts it; otherwise the
LLM receives the reason for the refusal and can propose something else.
Tools are described in the MCP format (`name`, `description`, `inputSchema`).
`PythonBehaviour` can still be used directly, to add an LLM to any agent.

On the script side, `gagent_py.llm` connects the LLM of your choice, tools
included:

```python
from gagent_py.llm import connect, Assistant
Assistant(connect("anthropic")).run()     # or "openai", "ollama", "echo"
```

```bash
OPENAI_API_KEY=sk-... ./build/examples/llm_agent      # without a key: echo mode
```

The agent never waits for the script: every event carries an identifier,
a reply that comes too late (per-request timeout, 30 s by default) is
ignored instead of being attributed to the next event, and a reply may hold
several actions. `PythonConfig` chooses the interpreter (venv, conda), its
arguments, its environment and its working directory. The provided example
calls OpenAI; the tutorial also shows Ollama (the script can call any LLM).
For a reproducible experiment, the exchanges recorded in real mode
(`record_path`) are replayed in simulation (`replay_path`), without Python or
an LLM.

```cpp
void configure(PythonConfig& cfg) override {
    cfg.script = "agent.py";
    cfg.python = "/home/me/venvs/llm/bin/python";
    cfg.env["OPENAI_API_KEY"] = key;
}
```

---

## Structured logging

```bash
GAGENT_LOG_DIR=logs ./build/examples/demo_visualization   # one file per process
gagent-trace check logs/                                   # what went wrong
gagent-trace seq logs/ --format mermaid                    # sequence diagram
cat logs/*.jsonl | jq .
```

```json
{"schema":1,"ts":"2026-04-01T10:00:00.123Z","mono_us":81234567,"seq":12,"agent":"alice","pid":12340,"level":"info","event":"acl_send","from":"alice","to":"bob","perf":"request","conv":"req-alice-123","msg":"alice-12340-9f3c21aa-7","content":"add(3,4)"}
{"schema":1,"ts":"2026-04-01T10:00:00.145Z","mono_us":81256102,"seq":5,"agent":"bob","pid":12345,"level":"info","event":"acl_recv","to":"bob","from":"alice","perf":"request","conv":"req-alice-123","msg":"alice-12340-9f3c21aa-7","content":"add(3,4)"}
```

Every line starts with the same envelope; `msg` identifies one ACL message at
both ends. `GAGENT_LOG=file.jsonl` still writes everything to one file.

Available events: `acl_send`, `acl_recv`, `acl_error`, `agent_start`, `agent_migrate`.

---

## Execution model

**One process per agent** (`init()` does a `fork()`): fault isolation,
per-agent resource limits, control by signals through `agentmanager`.
Inside that process, **one agent thread** runs the behaviours in turn:
they are **cooperative**, `action()` never blocks.

```cpp
class Server : public Behaviour {
public:
    explicit Server(Agent* ag) : Behaviour(ag) { listen("bob"); }
    void onStart() override { claim(MessageTemplate::forPerformatives({ACLMessage::Performative::REQUEST})); }
    void action() override {
        if (auto m = receive()) { answer(*m); return; }   // without waiting
        block();                                          // nothing to do: wait for a message
    }
    bool done() override { return false; }
};
```

- **Waiting**: `block()`, `block(d)`, `blockUntil(t)`; woken up by a message
  routed to the behaviour, by the deadline, or by `restart()`.
- **Receiving**: one mailbox per queue, read by **a single** thread (the
  process's ZeroMQ reader). Each message goes to the behaviour that claims
  it: by conversation-id, then by protocol, then by performative; otherwise
  it waits in the default queue. **No message is dropped**: an agent can host
  Request, Contract Net and Subscribe-Notify under the same name.
- **Long computation** (planner, LLM): `runAsync(f)` runs it on a pool of
  workers; the behaviour is woken up when the result is ready.
- **Existing blocking code**: wrap it in a `ThreadedBehaviour` (or
  `addThreadedBehaviour(b)`) - it gets its dedicated thread back.
  `acl_receive()` and `transport().receive()` remain usable: they read the
  default queue of the agent's mailbox, without touching the socket.
  `PythonBehaviour` is cooperative: a thread reads the script's output and
  hands each reply to the agent thread.
- **Time**: `now()` and deadlines go through the executor's clock (real, or
  virtual with `SimExecutor` for tests and simulation).

### Reproducible simulation

`SimExecutor` runs all agents in one process, on one thread, in **virtual
time**; `SimTransport` simulates message delays, losses and ordering. The
same seed and parameters give a byte-for-byte identical JSON Lines trace.

```cpp
SimExecutor::Options o;
o.seed = 42;
o.default_link.delay = laws::uniform(1ms, 20ms);
o.default_link.loss  = 0.1;                       // 10 % of messages lost
SimExecutor sim(o);
sim.add(alice);
sim.add(bob);
sim.runUntil(time::fromMicros(60'000'000));       // 60 virtual seconds
```

Long computations are modelled with `runAsync`; the result is delivered at t + delta:

```cpp
AsyncOptions opt;
opt.sim_duration = laws::exponential(40ms);       // delta drawn from a law
auto plan = runAsync([p = problem_] { return planner.solve(p); }, opt);
block();                                          // woken up when the plan is ready
```

The FIPA Propose protocol (`ProposeInitiator`, `ProposeResponder`, with
cancellation) complements Request, Contract Net and Subscribe-Notify.

An agent with 4 cooperative behaviours uses 3 threads (agent, ZeroMQ reader,
signals) instead of 6 before.

---

## Security - cluster mode

> **Cluster mode authenticates nothing.** It assumes a **trusted network**:
> private LAN, VPN (WireGuard...) or a firewall restricting the ports to the
> nodes' IP addresses only. Do not expose it on the Internet.

In local mode (the default), AMS and DF use Unix sockets in `/tmp` - access
is limited to the machine's users. The `--master` mode switches these
services to TCP, listening on all interfaces, with no password or
encryption. Anyone with access to the network can then:

| Surface | Consequence |
|---|---|
| AMS TCP (40011) | `REGISTER_ENDPOINT bob 0 tcp://attacker:5555` silently diverts **all messages addressed to `bob`**; `DEREGISTER bob` cuts the agent off |
| DF TCP (40012) | Publish fake services, deregister the real ones |
| Migration (40016) | `ARRIVE <type> <name>` makes the node **instantiate agents** (types registered through `registerType()`, with no limit on their number) |
| ZMQ endpoints (50000+) | Inject arbitrary ACL messages into any agent, with a freely chosen `:sender` |

The `:sender` field of an ACL message is declarative: do not base any
privilege on it in a multi-machine deployment.

**Recommendations** - isolate the cluster (VPN or per-IP firewall); start
`AgentFactory::startMigrationServer()` only if migration is used (it is
disabled by default); do not expose `agentview` (`0.0.0.0:8080`, no
authentication) beyond `localhost`; do not send sensitive data in the
`:content` field, which travels in clear text.

These limits are deliberate - gAgent is a research platform. Full details
and example firewall rules: `doc/en/tutorials/platform_multihost.rst`, section
"Modèle de menace" (threat model).

---

## Tests

```bash
cd build && ctest --output-on-failure
```

| Test | Type | Duration |
|------|------|-------|
| `two_agents_acl` | ZMQ integration | ~0.1s |
| `test_nsap` | AMS integration | ~0.6s |
| `test_acl` | ACL parser unit test | ~0.01s |
| `test_platform` | AMS + DF on a private platform, agent liveness | ~0.2s |
| `test_contract_net` | ZMQ integration | ~0.5s |
| `test_iterated_contract_net` | Iterated Contract Net: rounds, partial re-launch, maximum rounds, refusal, timeout, cancellation (simulation) | ~0.1s |
| `test_request` | ZMQ integration | ~3.4s |
| `test_subscribe_notify` | ZMQ integration | ~14s |
| `test_concurrent_send` | ZMQ integration | ~0.1s |
| `test_robustness` | Stop, names and queues with real processes | ~6s |
| `test_environment` | Shared environment: entries, author, events, watchers, journal, latency | ~17s |
| `test_install_consumer` | External project using the installed library | ~6s |
| `test_mock_transport` | **MockTransport unit test** | **~0.01s** |
| `test_behaviours` | Behaviour life cycle | ~0.02s |
| `test_clock_random` | Clocks, generator, laws, JSON trace | ~0.3s |
| `test_exit_flush` | Last messages of an agent that terminates | ~0.1s |
| `test_multiprotocol` | Request + Contract Net + Subscribe under one name | ~0.01s |
| `test_mailbox_stress` | 8 threads x 250 messages, real ZeroMQ | ~0.1s |
| `test_executor` | block / runAsync / Waker / Ticker / ThreadedBehaviour, threads per agent | ~1s |
| `test_sim_transport` | Delays, losses (10^5 messages), SimTransport FIFO | ~1.2s |
| `test_propose` | Propose protocol, cancellation, 10 % loss | ~0.1s |
| `test_brokering` | Brokering and Recruiting in simulation, `:reply-to` followed by the participants | ~0.1s |
| `test_brokering_platform` | Brokering and Recruiting on a real platform (`agentplatform --fipa`) | ~1s |
| `test_request_when` | Request-When and Request-Whenever: condition, deadlines, cancellation, broker; calls from other threads | ~0.1s |
| `test_sim_determinism` | Byte-for-byte identical trace (same process and another process) | ~0.1s |
| `test_sim_protocols` | Simulated twins of Request, Contract Net, Subscribe; 1-hour virtual deadline | ~0.01s |
| `test_python_behaviour` | PythonBehaviour v2: slow reply, multiple actions, venv, tricky JSON, v1 script | ~24s |
| `test_python_replay` | Record then replay LLM exchanges in simulation | ~0.3s |
| `test_tools` | Tools offered to an LLM: registry, calls, long tool, replay | ~1.5s |
| `test_validators` | Guard: refusal with its reason, nothing executed, ACL messages | ~0.3s |
| `test_llm_agent` | LlmAgent: tools, guard and C++ behaviour, real then replayed; full chain with `gagent_py.llm` | ~0.5s |
| `test_pddl_planner` | PDDL plan validator (with `-DGAGENT_WITH_SPLANNER=ON`) | ~0.1s |
| `test_htn_planner` | HTN planning: computing, checking, replanning, threads (with `-DGAGENT_WITH_HPLANNER=ON`) | ~0.1s |
| `test_epistemic_planner` | Epistemic planning: computing, checking, following knowledge, threads (with `-DGAGENT_WITH_EPLANNER=ON`) | ~0.1s |
| `test_classical_plan_behaviour` | PDDL PlannerBehaviour: deviation, replanning, Online, cancellation (with `-DGAGENT_WITH_SPLANNER=ON`) | ~0.01s |
| `test_htn_plan_behaviour` | HTN PlannerBehaviour: hierarchical repair, long actions, real time (with `-DGAGENT_WITH_HPLANNER=ON`) | ~0.05s |
| `test_epistemic_plan_behaviour` | Epistemic PlannerBehaviour: belief, observation, information outside the plan (with `-DGAGENT_WITH_EPLANNER=ON`) | ~0.01s |
| `test_python_llm` | `gagent_py` LLM providers (Anthropic, OpenAI, Ollama, echo) with fake clients | ~0.1s |
| `example_sim_delegation` | Simulated task delegation example: trace compared with the reference | ~0.01s |
| `example_pddl_check` | Example: compute and check PDDL plans (with `-DGAGENT_WITH_SPLANNER=ON`) | ~0.01s |
| `example_llm_planner` | Example: (demo) LLM agent that plans under the control of S-Planner | ~0.4s |
| `example_htn_check` | Example: hierarchical plan, checking, replanning after a surprise (with `-DGAGENT_WITH_HPLANNER=ON`) | ~0.01s |
| `example_epistemic_check` | Example: whom to inform privately so that bob and carol know and dave does not (with `-DGAGENT_WITH_EPLANNER=ON`) | ~0.01s |
| `example_htn_robot` | Example: a robot follows an HTN plan and replans when a colleague delivers in its place (with `-DGAGENT_WITH_HPLANNER=ON`) | ~0.01s |
| `example_epistemic_meeting` | Example: an epistemic plan executed through ACL messages between four agents (with `-DGAGENT_WITH_EPLANNER=ON`) | ~0.01s |

---

## License

GNU General Public License, version 3 or (at your option) any later version
(GPL-3.0-or-later) - see `LICENSE`.
