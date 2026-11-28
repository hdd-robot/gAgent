17 ter - An LLM agent that plans: PDDL and S-Planner
====================================================

In this tutorial, an LLM agent, the **builder**, must stack blocks. It
proposes a plan; **S-Planner checks** this plan before anything is
executed. If the plan is wrong, the agent does nothing and the LLM
receives the reason; it can then correct it, or ask S-Planner for a
plan.

The full example is in the repository: ``examples/llm_planner.cpp``
(the agents) and ``examples/llm_planner.py`` (the LLM script). It works
without an API key, with a demonstration LLM.

Prerequisites: gAgent built with ``-DGAGENT_WITH_SPLANNER=ON`` (see
:doc:`../pages/planning`), and the :doc:`llm_outils` tutorial for the
notions of tool and guard.

Step 1 - Describing the world
-----------------------------

The world is described in PDDL, in two files (``examples/pddl/``).

The **domain** says what the arm can do. Each action has preconditions
(what must be true before) and effects:

.. code-block:: lisp

   (:action pickup                    ; pick up a block lying on the table
     :parameters (?x)
     :precondition (and (clear ?x) (ontable ?x) (handempty))
     :effect (and (holding ?x) (not (ontable ?x)) (not (clear ?x)) (not (handempty))))

   (:action stack                     ; put the held block on another block
     :parameters (?x ?y)
     :precondition (and (holding ?x) (clear ?y))
     :effect (and (on ?x ?y) (clear ?x) (handempty) (not (holding ?x)) (not (clear ?y))))

(and ``putdown``, ``unstack``.) The **problem** gives the initial state
and the goal:

.. code-block:: lisp

   (:init (ontable a) (ontable b) (ontable c) (clear a) (clear b) (clear c) (handempty))
   (:goal (and (on a b) (on b c)))

Step 2 - Loading the world
--------------------------

.. code-block:: cpp

   #include <gagent/planning/PddlPlanner.hpp>

   auto pddl = planning::PddlPlanner::fromFiles("examples/pddl/blocks-domain.pddl",
                                                "examples/pddl/blocks-problem.pddl");

Loading happens once; the object is immutable afterwards. A missing
file or invalid PDDL throws ``std::runtime_error``.

Step 3 - The LLM agent, its tools and its guard
-----------------------------------------------

The builder inherits from ``LlmAgent``. It has two tools:

- ``execute_plan`` **acts on the world** (``world_effect``): it
  therefore goes through the guard;
- ``pddl_plan`` **computes** a plan (provided by gAgent, without effect
  on the world).

The guard is ``PddlPlanValidator``: it checks every plan given to
``execute_plan``.

.. code-block:: cpp

   class Builder : public python::LlmAgent {
   public:
       explicit Builder(std::shared_ptr<planning::PddlPlanner> pddl) : pddl_(std::move(pddl)) {
           setAgentName("builder");
       }

   protected:
       void configure(python::PythonConfig& cfg) override {
           cfg.script        = "examples/llm_planner.py";
           cfg.system_prompt =
               "You control an arm that stacks blocks (PDDL world \"blocks\": "
               "actions pickup, putdown, stack, unstack). To act, call the "
               "execute_plan tool with the list of actions. If the plan is refused, "
               "read the reason and fix it, or ask for a plan with the pddl_plan tool.";
       }

       void declareTools(tools::ToolRegistry& tools) override {
           tools::ToolSpec exec;
           exec.name         = "execute_plan";
           exec.description  = "Executes a plan: list of PDDL actions, in order";
           exec.world_effect = true;
           exec.input_schema = R"({"type":"object","properties":{
               "plan":{"type":"array","items":{"type":"string"}}},"required":["plan"]})";
           tools.add(exec, [](const std::string& args) {
               std::cout << "[builder] executing plan " << args << "\n";
               return tools::ToolResult::success(R"({"executed":true})");
           });
           planning::addPlanTool(tools, pddl_);
       }

       void declareValidators(tools::ToolRegistry& tools) override {
           tools.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_));
       }

   private:
       std::shared_ptr<planning::PddlPlanner> pddl_;
   };

In a real application, ``execute_plan`` would drive the arm (or send
the steps to other agents); here, it prints the plan.

Step 4 - The LLM script
-----------------------

The script plugs in the LLM with ``gagent_py.llm``: it passes the
received request and the list of tools to the LLM, and turns its tool
requests into calls to the C++ agent.

.. code-block:: python

   from gagent_py.llm import Assistant, connect

   llm = connect("anthropic")          # or "openai" / "ollama" (model=...)

   class Builder(Assistant):
       def on_message(self, msg):
           if msg.performative == "cancel":
               return self.delete()
           return super().on_message(msg)

   Builder(llm).run()

In the example, ``GAGENT_LLM`` chooses the provider; without it, a
demonstration LLM (a sequence of answers written in advance) plays the
role of the LLM and makes a deliberate mistake on the first try.

Step 5 - Running
----------------

.. code-block:: bash

   ./build/examples/llm_planner

Output (demonstration LLM; start-up lines omitted; the example prints
in French):

.. code-block:: text

   [client] demande : Construis la tour : a sur b, et b sur c.
   [llm] appelle execute_plan {"plan": ["(stack a b)", "(stack b c)"]}
   [llm] reçoit le résultat de execute_plan : erreur : refusé par pddl : step 1 (line 1) (stack a b): not applicable: unsatisfied precondition(s) (holding a)
   [llm] appelle pddl_plan {}
   [llm] reçoit le résultat de pddl_plan : {"cost": 4.0, "plan": ["(pickup b)", "(stack b c)", "(pickup a)", "(stack a b)"], "status": "solved"}
   [llm] appelle execute_plan {"plan": ["(pickup b)", "(stack b c)", "(pickup a)", "(stack a b)"]}
   [constructeur] exécute le plan {"plan":["(pickup b)","(stack b c)","(pickup a)","(stack a b)"]}
   [llm] reçoit le résultat de execute_plan : {"executed": true}
   [llm] répond : Tour construite en 4 étapes : (pickup b) (stack b c) (pickup a) (stack a b)
   [client] réponse (inform) : Tour construite en 4 étapes : (pickup b) (stack b c) (pickup a) (stack a b)

What happened:

1. the LLM proposes ``(stack a b)`` while the arm is not holding ``a``;
2. the guard refuses: **nothing is executed** (no
   ``[constructeur] exécute`` line), and the LLM receives the reason;
3. the LLM asks S-Planner for a plan (``pddl_plan``);
4. it proposes this plan, which the guard accepts; the agent executes
   it.

With a real LLM:

.. code-block:: bash

   pip install anthropic && export ANTHROPIC_API_KEY=...
   GAGENT_LLM=anthropic ./build/examples/llm_planner

   GAGENT_LLM=ollama GAGENT_LLM_MODEL=llama3.1 ./build/examples/llm_planner

The course of events then depends on the model: it may succeed on the
first try, correct its plan itself after a refusal, or ask for
``pddl_plan``. In every case, no wrong plan is executed.

Step 6 - Starting from the current state
----------------------------------------

The plan is checked from the initial state of the problem. When the
world changes (blocks have already been moved), give the validator and
the tool a function that returns the current state:

.. code-block:: cpp

   planning::PddlPlanValidator::Options o;
   o.current_state = [this] { return world_.trueAtoms(); };   // {"(on b c)", "(clear b)", ...}
   tools.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_, o));

   planning::PlanToolOptions t;
   t.current_state = [this] { return world_.trueAtoms(); };   // called on a worker
   planning::addPlanTool(tools, pddl_, t);

The function of the ``pddl_plan`` tool is called outside the agent
thread: it must be thread-safe (a ``std::mutex`` around the state, for
example). Likewise, ``current_goal`` changes the goal; and the LLM can
ask for a plan towards an intermediate goal: ``pddl_plan`` with
``{"goal": ["(on b c)"]}``.

If a fact that no action changes (a road, a door) can change in the
real world, read the "Static facts" section of
:doc:`../pages/planning`.

Step 7 - Refusing useless steps
-------------------------------

A plan can be valid but contain useless actions. With
``reject_removable_steps``, the guard refuses it too, naming those
steps:

.. code-block:: cpp

   planning::PddlPlanValidator::Options o;
   o.reject_removable_steps = true;
   tools.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_, o));

.. code-block:: text

   refusé par pddl : plan valide mais avec des étapes inutiles (le plan reste
   valide sans elles) : étape 1 (look a)

(that is: refused by pddl, valid plan but with useless steps - the plan
stays valid without them: step 1 ``(look a)``.)

``pddl->analyze(plan)`` gives the details: what each step provides, and
to which later step (or to the goal).

Key points
----------

- The LLM **proposes** a plan, ``PddlPlanValidator`` **checks** it, the
  agent **executes** it only if it is valid.
- A refusal says which step fails and why: the LLM can correct it.
- ``pddl_plan`` gives the LLM a safe plan when it cannot find one.
- The same agent runs in simulation, with the LLM exchanges replayed
  (``record_path`` / ``replay_path``): S-Planner really runs.

Reference and installation: :doc:`../pages/planning`.
