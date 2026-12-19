Architecture
============

Project layout
--------------

.. code-block:: text

   gAgent/
   +-- include/gagent/          # Public API (headers)
   |   +-- core/                # Agent, Behaviour, AgentCore, AgentID.
   |   +-- messaging/           # ACLMessage, AgentIdentifier
   |   +-- env/                 # Environnement, VisualAgent
   |   +-- platform/            # AMSClient, DFClient, EnvClient, PlatformConfig
   |   +-- utils/               # Logger, ErrorHandler, udp_client_server
   |
   +-- src/                     # Private implementation > libgagent.so
   |   +-- core/
   |   +-- messaging/           # fipa_acl.l, fipa_acl.y, FipaAclDriver
   |   +-- env/
   |   +-- platform/            # AMSClient, DFClient, EnvClient
   |   +-- utils/
   |
   +-- platform/                # FIPA daemon (BUILD_PLATFORM=ON)
   |   +-- ams/                 # AMS - agent registry
   |   +-- df/                  # DF - service directory
   |   +-- manager/             # agentmanager CLI
   |   +-- monitor/             # agentmonitor UDP
   |
   +-- view/                    # Web visualization (BUILD_VIEW=ON)
   |                            # > agentview (HTTP + SVG)
   |
   +-- tests/                   # Tests and demonstrations
   +-- examples/                # Usage examples
   +-- doc/                     # This documentation (doc/en/ in English)

Agent life cycle
----------------

.. code-block:: text

   main()
     |
     +- AgentCore::initAgentSystem()     # signal handlers, config
     |
     +- MyAgent agent;                   # constructor: generates the AgentID
     |
     +- agent.init()                     # fork()
     |     |
     |     +- [PARENT] returns           # continues in main()
     |     |
     |     +- [CHILD] _init()
     |           +- thread: listener_extern_signals_Thread()
     |           +- setup()                       # addBehaviour(...)
     |           +- RealExecutor::run()           # agent thread: cooperative
     |           |                                # behaviours, one at a time
     |           |   (+ single ZeroMQ reader thread, runAsync workers)
     |           +- takeDown()
     |           +- _exit(0)                      # after messages are delivered
     |
     +- AgentCore::syncAgentSystem()     # waitpid()

Agent states
------------

The full life cycle (states, transitions, diagram, RT signals) is
documented on its own page:

:doc:`agent_lifecycle`

Communication between agents
----------------------------

Agents communicate through **ZeroMQ PUSH/PULL**:

- Internal control channel: ``/{8-char-random-id}`` - POSIX MQ queue (life-cycle signals)
- Application ACL channel: ``ipc:///tmp/acl_<name>`` - ZeroMQ PULL/PUSH socket

PUSH connections are persistent (``PushCache``, one per destination) to
avoid the ZeroMQ *slow joiner* problem. The message is serialized in the
FIPA ACL s-expression format and parsed by the built-in Flex/Bison parser.

FIPA ACL parser
---------------

The parser is generated automatically by **Bison LALR(1)** + **Flex** in C++ mode:

.. code-block:: text

   src/messaging/fipa_acl.y  ->  (bison)  ->  fipa_acl_parser.cpp/.hpp
   src/messaging/fipa_acl.l  ->  (flex)   ->  fipa_acl_lexer.cpp
                |
                +- FipaAclDriver drives lexer + parser
                   -> ACLMessage::parse(string) returns std::optional<ACLMessage>

FIPA-SL message contents have their own parser, generated the same way
(``src/content/fipa_sl.y`` and ``fipa_sl.l``, driven by ``SLDriver``, behind
``sl::parse``): see :doc:`fipa_sl`.

Format of a FIPA ACL message
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: text

   (inform
    :sender    (agent-identifier :name alice)
    :receiver  (set (agent-identifier :name bob))
    :content   "It is 21:00:00"
    :language  fipa-sl
    :ontology  time-query
    :conversation-id conv-1
   )
