---
title: 'gAgent: a C++17 FIPA multi-agent platform for neuro-symbolic agents that combine language models and symbolic planning'
tags:
  - C++
  - Python
  - multi-agent systems
  - FIPA ACL
  - automated planning
  - PDDL
  - large language models
  - reproducibility
authors:
  - name: Halim Djerroud
    orcid: 0000-0002-1243-8320
    affiliation: 1
affiliations:
  - name: Université Paris-Saclay, UVSQ, LISV, France
    index: 1
    ror: 01hcc6p91
date: 28 November 2026
bibliography: paper.bib
---

# Summary

Software agents are programs that act on their own and work together by
exchanging messages: one agent asks for a service, another offers to do
it, a third watches a resource and reports when it changes. gAgent is a
library and a small runtime platform for building such agents in C++17.
Agents talk with the message language standardised by the Foundation for
Intelligent Physical Agents (FIPA ACL) [@fipa_acl], find each other
through a registry and a service directory, and follow standard
interaction protocols such as Contract Net [@smith1980contractnet;
@fipa_contractnet].

gAgent is designed for *neuro-symbolic* agents (\autoref{fig:overview}).
An agent can delegate its decisions to a large language model (LLM)
through a Python bridge, while the C++ side keeps control: the model only
proposes actions and plans, and validators written by the developer check
them before anything is executed. In particular, a plan written by the
model can be checked by a PDDL planner [@mcdermott1998pddl] before its
first step runs; if the plan is not executable, the model receives the
failing step and the reason, and can try again. The same agent code runs
either as real processes exchanging messages over ZeroMQ
[@hintjens2013zeromq] or inside a deterministic simulation, where a given
seed produces the same message trace, byte for byte, with the same binary
on the same platform. gAgent is free software (GPL-3.0-or-later).

Originally developed in 2016, gAgent is a long-standing research
platform. It was built during the
author's doctoral research on robot navigation among movable obstacles
[@djerroud2021thesis], where it provided the multi-agent model of the
robot's environment, and was published as a FIPA-compliant C++ framework
with an environment engine [@djerroud2019environment]. Version 2.0
(2026; current release 2.0.1) modernises this research infrastructure with a
cooperative execution model, a deterministic simulator, LLM integration,
symbolic plan validation and the replay of LLM interactions.

![Overview of gAgent. An LLM agent proposes actions through a Python
bridge; validators, including a PDDL plan checker, decide whether they are
executed. The same agent code runs in real mode or in a reproducible
simulation.\label{fig:overview}](figures/overview.png){ width=100% }

# Statement of need

Research on LLM-based agents has shown that language models are useful
to interpret goals and to propose actions [@yao2023react; @wu2023autogen],
but that the plans they produce are often not executable
[@valmeekam2023planning]. A common answer is to keep the model in a loop
with external, sound verifiers [@kambhampati2024llmmodulo]. Studying this
idea in a *multi-agent* setting, where several agents negotiate, delegate
tasks and share partial knowledge, requires three things at the same
time: a standard agent communication layer, a symbolic planner that can be
called as a verifier, and a way to rerun an experiment and obtain exactly
the same execution, even when the network loses messages or when an LLM
is involved.

gAgent provides these three things in a single code base. It targets
researchers in multi-agent systems, automated planning and robotics who
need (i) agents that can be embedded in C++ programs, for example robot
controllers or simulators; (ii) FIPA-compliant protocols out of the box;
and (iii) reproducible experiments that mix symbolic agents and LLM
agents. Exchanges with an LLM can be recorded once and replayed in
simulation, so that a run with a paid or non-deterministic model can be
reproduced offline, without an API key.

# State of the field

JADE [@bellifemine2007jade] is the reference FIPA platform; it is written
in Java and inspired the agent, behaviour and protocol vocabulary used by
gAgent. SPADE [@palanca2020spade] offers a similar model in Python over
XMPP. BDI platforms such as Jason [@bordini2007jason] focus on an agent
programming language rather than on embedding agents in an existing C++
program. LLM frameworks such as AutoGen [@wu2023autogen] orchestrate
conversations between models; they are not built around FIPA protocols,
a symbolic plan verifier used as a guard, or a discrete-event simulation
of the message layer. Plan validators such as VAL
[@howey2004val] check plans, but are not integrated into an agent
runtime.

Contributing to an existing platform was tried first. JEX
[@djerroud2018jex], an environment extension for JADE, showed the limits
of that route [@djerroud2021thesis, Section 5.5]: environment laws that
act on agent attributes required changes to the internals of JADE, the
state of the multi-agent system could not be saved and restored to run
simulations in a sandbox, and the integration with ROS raised
compatibility problems. gAgent therefore keeps the JADE programming model,
which many researchers already know, and re-implements it natively; version
2.0 adds the LLM bridge, the action guard, the plan validator and a
discrete-event simulation of the message layer with controlled delays and
losses. We do not claim that each of these features is new on its own:
the contribution is their integration in one native platform.

# Software design

**Execution model.** Each agent runs in its own operating-system process,
where a single agent thread runs JADE-style *behaviours* (one-shot,
cyclic, ticker, waker, finite-state-machine, composite) cooperatively, one
`action()` at a time. A behaviour never blocks the agent: it calls
`block()` and is woken up by a message routed to it, a deadline, or the
end of a `runAsync()` computation. A per-agent mailbox routes each message
to the behaviour that claims it, so several protocols can share one agent
without losing messages. This model removes locks from user code and
makes the order of events explicit, which is the basis of the simulation
mode.

**Two executors.** In real mode, messages travel over ZeroMQ, through
local IPC or TCP; a registry (AMS) and a service directory (DF) provide
FIPA platform services, locally or in a cluster, and a command-line
manager and a web viewer show the running agents. In simulation mode, `SimExecutor` runs all agents in one
process with a virtual clock and jumps from event to event; `SimTransport`
draws per-link delays and losses from configurable distributions. Each
link has its own random stream derived from the seed, so adding an agent
does not change the draws of the others. Every run writes a JSON Lines
trace; the test suite replays an example with a fixed seed and compares
its trace, byte for byte, with a versioned reference. Transports are
pluggable through an `ITransport` interface, and an in-memory
`MockTransport` lets protocols be unit-tested without processes.

**Protocols and environment.** FIPA Request, Contract Net,
Subscribe-Notify and Propose are provided as reusable initiator and
participant behaviours [@fipa_request; @fipa_contractnet;
@fipa_subscribe; @fipa_propose]; ACL messages are parsed with a Flex/Bison grammar. The
environment engine of the original version, with its laws and its stack
of state snapshots that can be restored, is still part of the library.

**LLM agents and guard.** `LlmAgent` and `PythonBehaviour` connect an
agent to a Python script through a JSON protocol in which every event and
reply carries an identifier, so a late answer is never attributed to the
wrong event. The `gagent_py` package provides ready-made providers for
Anthropic, OpenAI and Ollama models. The C++ agent declares tools in the
MCP format; arguments are checked against their schema, and tools that act
on the world run only if every validator accepts the proposed action. A
refusal, with its reason, is returned to the model. Exchanges can be
recorded to a cassette and replayed in simulation with their recorded
latencies, while tools and validators still really run.

**Plan validation.** The optional `gagent_splanner` library uses the
S-Planner PDDL planner [@splanner] to implement a validator for plans: it
replays a proposed plan from the current state, reports the failing step
and the unsatisfied preconditions or goals, can reject valid plans that
contain useless steps after a causal analysis, and offers the LLM a
`pddl_plan` tool that computes a plan itself. The core library depends
neither on S-Planner nor on Python.

# Research impact statement

gAgent has supported the author's research since 2016. Its original
version is described in the author's doctoral dissertation
[@djerroud2021thesis, Sections 5.6--5.8], which gives its public GPL
repository [@djerroud2021thesis, p. 157]. It was developed for VICA, a cognitive architecture for
navigation among movable obstacles [@djerroud2021vica], in which the robot
represents its environment as a multi-agent system and simulates its
actions on snapshots of that system before acting
[@djerroud2021thesis, p. 91]. The environment engine was published in
@djerroud2019environment.

Version 2.0 is the execution platform of ongoing research at LISV on
multi-agent planning under obligations and partial knowledge. The
experiments of a manuscript in preparation [@djerroud_amaas] are
implemented with gAgent and S-Planner: robots that share a set of drawers,
and workers that share storage stations, transfer obligations to each
other through the FIPA Propose protocol and plan their actions with
S-Planner. Several coordination regimes are compared over hundreds of
seeded runs in simulation; because the same seed produces the same tasks
and the same network events, the measurements are paired across regimes,
and any run can be replayed exactly. Real mode is used to calibrate communication and planning delays and to
check that the simulation results hold with one process per agent.

gAgent is also intended to become the multi-agent coordination layer of
Ratbot [@ratbot], an open-source, low-cost ROS 2 mobile robot platform
developed at LISV for multi-robot research and education. The aim is to
let physical robots ask a language model for plans, have these plans
checked before execution, and coordinate through FIPA protocols, and to
move experiments from deterministic simulation to real robots. This
integration is planned and not yet implemented.

The software is developed openly on Codeberg. Its 29 automated tests (26
for the core library, 3 for the optional S-Planner module) include unit
tests with `MockTransport`, protocol tests, trace-comparison determinism
tests and LLM replay tests; none needs an API key, and those of the core
library run in continuous integration. The documentation, in English and
French, contains a user guide, 35 tutorials, a migration guide and an API
reference.

# AI usage disclosure

The architecture of gAgent, its environment engine and its first French
documentation date from 2016--2021, before the availability of modern
generative AI tools. During the modernisation for version 2.0 (2026), the
author used Claude Code (Anthropic) with the Claude Opus 5.5 model for
code generation and refactoring (execution model, simulation, LLM
integration), test scaffolding, continuous-integration and packaging
files, the English translation of the documentation, the documentation
figures, and the drafting of this paper. ChatGPT (OpenAI) was used to
obtain feedback on a draft of the paper. No AI tool made architectural,
design or scientific decisions. AI-assisted code was checked by the test
suite and by manual review, documentation examples were compiled against
the library, and the claims of this paper were checked against the code,
the documentation and the cited sources. The author takes full
responsibility for the software and for this paper.

# Acknowledgements

This work received no specific funding.

# References
