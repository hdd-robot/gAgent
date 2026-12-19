Roadmap
=======

Phase 1 - Stabilization
-----------------------

- [x] CORBA removed
- [x] ``char*`` -> ``std::string`` migration
- [x] C++ Flex/Bison FIPA ACL parser (replaces Boost.Spirit)
- [x] Modern CMake layout (``include/`` / ``src/``)
- [x] Demonstration of an ACL exchange between two agents

Phase 2 - FIPA infrastructure
-----------------------------

- [x] **AMS**: central agent registry (Unix socket, text protocol)
- [x] **DF**: working service directory (search by type/ontology)
- [x] **C++ clients**: ``AMSClient``, ``DFClient``, ``EnvClient`` in ``libgagent``
- [x] **Self-registration**: ``Agent::_init()`` registers with the AMS automatically
- [x] **agentmanager** CLI: list, watch, kill, suspend, wake, df search
- [x] **agentmonitor**: real-time UDP logs
- [x] **Web visualization**: ``agentview`` - HTTP + SVG, no external dependency
- [x] **Environment socket**: ``Environnement::serve()`` exposes ``list_visual_agents`` as JSON
- [x] **Unit tests**: ``test_acl`` (66 assertions), ``test_platform`` (24 assertions)
- [x] **Documented life cycle**: states, transitions, RT signals, Graphviz diagram

Phase 3 - Neuro-symbolic
------------------------

- [x] **ZeroMQ transport**: PUSH/PULL on ``ipc:///tmp/acl_<name>`` (local) or ``GAGENT_ENDPOINT_<NAME>=tcp://...`` (network), ``PullCache`` + ``PushCache`` (persistent connections)
- [x] **Cooperative behaviours** (2.0): one agent thread, ``block()`` / ``receive()``, mailbox without message loss, ``runAsync``, ``ThreadedBehaviour``
- [x] **Reproducible simulation** (2.0): ``SimExecutor``, ``SimTransport`` (delays, losses, seed), byte-for-byte identical trace
- [x] **Propose** (FIPA SC00036H) with cancellation: ``ProposeInitiator`` / ``ProposeResponder``
- [ ] **Several agents per process** (option E2): lightweight agents without ``fork`` in real mode
- [ ] **Supervision** (E6): the AMS restarts a dead agent, downtime is measured
- [ ] **Ontology layer**: formal definitions linked to ACL fields
- [x] **HTN planner**: external hierarchical planner (H-Planner, separate repository),
  ``gagent_hplanner`` module (computing, checking, replanning that keeps the hierarchy)
- [x] **Epistemic planning**: external planner (E-Planner, separate repository),
  ``gagent_eplanner`` module (whom to inform, of what; following what each agent knows)
- [x] **PlannerBehaviour**: generic behaviour that observes, plans, executes and replans
  (Offline and Online modes), derived for S-Planner, H-Planner and E-Planner
  (``ClassicalPlanBehaviour``, ``HtnPlanBehaviour``, ``EpistemicPlanBehaviour``)
- [ ] **PDDL bridge**: interface to fast-downward or an external solver
- [x] **PythonAgent**: ``PythonBehaviour`` - C++ <-> Python bridge with history,
  configuration from C++ (system_prompt, model, max_tokens), crash detection
- [x] **PythonBehaviour v2** (E7a): protocol with identifiers (no reply
  attributed to the wrong event), cooperative behaviour, ``PythonConfig``
  (venv, conda, environment), JSON through nlohmann/json
- [x] **Replay of LLM exchanges** (E7c): cassette recorded in real mode,
  replayed in simulation, reproducible trace
- [x] **Tools and guard** (E7b): ``ToolRegistry`` (MCP format), tool calls
  by the LLM, ``IActionValidator`` (the LLM proposes, the validators
  check, the agent executes), ``LlmAgent``, Anthropic / OpenAI / Ollama
  providers (``gagent_py.llm``)
- [x] **S-Planner plan validator** (end of E7b): ``PddlPlanValidator`` and
  the ``pddl_plan`` planning tool, ``GAGENT_WITH_SPLANNER`` option
- [ ] **MCP client** (E7d, only if needed): tools from external MCP
  servers, subject to the same guard
- [x] **Contract Net** (FIPA SC00029H): ``ContractNetInitiator`` / ``ContractNetParticipant``
- [x] **Subscribe-Notify** (FIPA SC00035H): ``SubscribeInitiator`` / ``SubscribeParticipant``
- [x] **Request** (FIPA SC00026H): ``RequestInitiator`` / ``RequestParticipant``
- [x] **Brokering** (FIPA SC00033H) and **Recruiting** (FIPA SC00034H):
  ``BrokeringInitiator`` / ``BrokeringParticipant``, ``RecruitingInitiator`` /
  ``RecruitingParticipant`` (:doc:`brokering`)
- [x] **Request-When** (FIPA SC00028H) and Request-Whenever:
  ``RequestWhenInitiator`` / ``RequestWheneverInitiator`` /
  ``RequestWhenParticipant`` (:doc:`request_when`)
- [x] **Iterated Contract Net** (FIPA SC00030H): ``IteratedContractNetInitiator``,
  with ``ContractNetParticipant`` (:doc:`protocols`)
- [ ] **Other FIPA protocols**: English Auction, Dutch Auction, etc.
- [x] **Structured logging**: JSON Lines (``GAGENT_LOG``), ``agent_start/stop/lifecycle``, ``acl_send/recv`` events
