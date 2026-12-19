Feuille de route
================

Phase 1 - Stabilisation ---------------------------

- [x] Suppression de CORBA
- [x] Migration ``char*`` -> ``std::string``
- [x] Parser FIPA ACL Flex/Bison C++ (remplacement Boost.Spirit)
- [x] Réorganisation CMake moderne (``include/`` / ``src/``)
- [x] Démonstration échange ACL entre deux agents

Phase 2 - Infrastructure FIPA ----------------------------------

- [x] **AMS** : registre central d'agents (Unix socket, protocole texte)
- [x] **DF** : annuaire de services fonctionnel (recherche par type/ontologie)
- [x] **Clients C++** : ``AMSClient``, ``DFClient``, ``EnvClient`` dans ``libgagent``
- [x] **Auto-enregistrement** : ``Agent::_init()`` s'enregistre dans l'AMS automatiquement
- [x] **agentmanager** CLI : list, watch, kill, suspend, wake, df search
- [x] **agentmonitor** : logs UDP temps réel
- [x] **Visualisation web** : ``agentview`` - HTTP + SVG, zéro dépendance externe
- [x] **Socket Environnement** : ``Environnement::serve()`` expose ``list_visual_agents`` en JSON
- [x] **Tests unitaires** : ``test_acl`` (66 assertions), ``test_platform`` (24 assertions)
- [x] **Cycle de vie documenté** : états, transitions, signaux RT, diagramme Graphviz

Phase 3 - Neuro-symbolique ------------------------------

- [x] **Transport ZeroMQ** : PUSH/PULL sur ``ipc:///tmp/acl_<nom>`` (local) ou ``GAGENT_ENDPOINT_<NOM>=tcp://...`` (réseau), ``PullCache`` + ``PushCache`` (connexions persistantes)
- [x] **Behaviours coopératifs** (2.0) : un thread d'agent, ``block()`` / ``receive()``, boîte aux lettres sans perte, ``runAsync``, ``ThreadedBehaviour``
- [x] **Simulation reproductible** (2.0) : ``SimExecutor``, ``SimTransport`` (délais, pertes, graine), trace identique octet pour octet
- [x] **Propose** (FIPA SC00036H) avec annulation : ``ProposeInitiator`` / ``ProposeResponder``
- [ ] **Plusieurs agents par processus** (option E2) : agents légers sans ``fork`` en mode réel
- [ ] **Supervision** (E6) : relance par l'AMS d'un agent mort, temps d'indisponibilité mesuré
- [ ] **Couche ontologie** : définitions formelles liées aux champs ACL
- [x] **HTN-Planner** : planificateur hiérarchique externe (H-Planner, dépôt séparé),
  module ``gagent_hplanner`` (calcul, vérification, replanification qui garde la hiérarchie)
- [x] **Planification épistémique** : planificateur externe (E-Planner, dépôt séparé),
  module ``gagent_eplanner`` (qui informer, de quoi ; suivi de ce que sait chaque agent)
- [x] **PlannerBehaviour** : behaviour générique observer, planifier, exécuter, replanifier
  (modes Offline et Online), dérivé pour S-Planner, H-Planner et E-Planner
  (``ClassicalPlanBehaviour``, ``HtnPlanBehaviour``, ``EpistemicPlanBehaviour``)
- [ ] **Bridge PDDL** : interface vers fast-downward ou un solver externe
- [x] **PythonAgent** : ``PythonBehaviour`` - bridge C++ <-> Python avec historique,
  config depuis C++ (system_prompt, model, max_tokens), détection crash
- [x] **PythonBehaviour v2** (E7a) : protocole avec identifiants (plus de réponse
  attribuée au mauvais événement), behaviour coopératif, ``PythonConfig``
  (venv, conda, environnement), JSON par nlohmann/json
- [x] **Rejeu des échanges LLM** (E7c) : cassette enregistrée en mode réel,
  rejouée en simulation, trace reproductible
- [x] **Outils et garde-fou** (E7b) : ``ToolRegistry`` (format MCP), appel
  d'outils par le LLM, ``IActionValidator`` (le LLM propose, les validateurs
  vérifient, l'agent exécute), ``LlmAgent``, fournisseurs Anthropic / OpenAI /
  Ollama (``gagent_py.llm``)
- [x] **Validateur de plans S-Planner** (fin d'E7b) : ``PddlPlanValidator`` et
  outil de planification ``pddl_plan``, option ``GAGENT_WITH_SPLANNER``
- [ ] **Client MCP** (E7d, seulement sur besoin) : outils de serveurs MCP
  externes, soumis au même garde-fou
- [x] **Contract Net** (FIPA SC00029H) : ``ContractNetInitiator`` / ``ContractNetParticipant``
- [x] **Subscribe-Notify** (FIPA SC00035H) : ``SubscribeInitiator`` / ``SubscribeParticipant``
- [x] **Request** (FIPA SC00026H) : ``RequestInitiator`` / ``RequestParticipant``
- [x] **Brokering** (FIPA SC00033H) et **Recruiting** (FIPA SC00034H) :
  ``BrokeringInitiator`` / ``BrokeringParticipant``, ``RecruitingInitiator`` /
  ``RecruitingParticipant`` (:doc:`brokering`)
- [x] **Request-When** (FIPA SC00028H) et Request-Whenever :
  ``RequestWhenInitiator`` / ``RequestWheneverInitiator`` /
  ``RequestWhenParticipant`` (:doc:`request_when`)
- [x] **Iterated Contract Net** (FIPA SC00030H) : ``IteratedContractNetInitiator``,
  avec ``ContractNetParticipant`` (:doc:`protocols`)
- [ ] **Autres protocoles FIPA** : English Auction, Dutch Auction, etc.
- [x] **Logging structuré** : JSON Lines (``GAGENT_LOG``), events ``agent_start/stop/lifecycle``, ``acl_send/recv``
