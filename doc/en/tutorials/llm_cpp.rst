17 - Plugging an LLM agent into C++
===================================

On the C++ side, an LLM agent uses ``PythonBehaviour`` instead of a
classic behaviour. This behaviour starts your Python script as a
subprocess and orchestrates the communication.

The simplest way: inherit from LlmAgent
---------------------------------------

``LlmAgent`` creates the ``PythonBehaviour`` for you; you only describe
the script and its settings:

.. code-block:: cpp

   #include <gagent/python/LlmAgent.hpp>
   using namespace gagent;

   class LLMAgent : public python::LlmAgent {
   public:
       LLMAgent() { setAgentName("llm-agent"); }
   protected:
       void configure(python::PythonConfig& cfg) override {
           cfg.script        = "llm_agent.py";
           cfg.system_prompt = "You are an expert in FIPA multi-agent systems. "
                               "Answer concisely.";
           cfg.model         = "gpt-4o-mini";
       }
   };

``declareTools()`` and ``declareValidators()`` give it tools and a guard
(:doc:`llm_outils`); ``setupBehaviours()`` adds other behaviours.
``examples/llm_agent.cpp`` is written this way.

The rest of this page presents ``PythonBehaviour`` itself, useful to add
an LLM to any agent.

PythonBehaviour
---------------

.. code-block:: cpp

   #include <gagent/python/PythonBehaviour.hpp>
   using namespace gagent::python;

Constructor:

.. code-block:: cpp

   PythonBehaviour(
       Agent*             ag,
       const std::string& my_name,       // ACL name of this agent
       const std::string& script_path,   // path of the .py
       const std::string& system_prompt, // personality of the LLM
       const std::string& model,         // "gpt-4o-mini", "llama3"...
       int                max_tokens,    // maximum reply length
       int                max_history,   // conversation turns remembered
       int                tick_ms        // tick interval (ms)
   );

.. list-table::
   :widths: 25 75
   :header-rows: 1

   * - Parameter
     - Description
   * - ``my_name``
     - Name of the ACL queue (``ipc:///tmp/acl_<my_name>``)
   * - ``script_path``
     - Absolute or relative path of the Python script
   * - ``system_prompt``
     - Defines the role / personality of the agent for the LLM
   * - ``model``
     - Passed to the Python script - used to choose the LLM model
   * - ``max_tokens``
     - Limits the length of the generated answers
   * - ``max_history``
     - Number of conversation turns kept in memory
   * - ``tick_ms``
     - How often ``on_tick()`` is called in Python

Complete example
----------------

Two agents: ``LLMAgent`` answers questions through an LLM,
``TesterAgent`` sends it three questions and prints the answers.

.. code-block:: cpp

   #include <gagent/core/AgentCore.hpp>
   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/messaging/AclMQ.hpp>
   #include <gagent/messaging/ACLMessage.hpp>
   #include <gagent/python/PythonBehaviour.hpp>
   #include <iostream>
   #include <thread>
   #include <chrono>

   using namespace gagent;
   using namespace gagent::messaging;
   using namespace gagent::python;

   // -- The LLM agent ------------------------------------------------------------

   class LLMAgent : public Agent {
       std::string script_;
   public:
       explicit LLMAgent(const std::string& script) : script_(script) {}

       void setup() override {
           addBehaviour(new PythonBehaviour(
               this,
               "llm-agent",          // ACL name
               script_,              // path of the .py
               "You are an expert in FIPA multi-agent systems. "
               "Answer concisely.",
               "gpt-4o-mini",        // model
               200,                  // max_tokens
               10                    // max_history
           ));
       }

       void takeDown() override {
           acl_unlink("llm-agent");
       }
   };

   // -- The tester agent ----------------------------------------------------------

   class TesterBehaviour : public Behaviour {
       std::vector<std::string> questions_ = {
           "What is the role of an AMS agent in FIPA?",
           "Explain the Contract Net protocol in one sentence.",
           "What is the difference between an agent and a thread?",
       };
       int  idx_     = 0;
       bool waiting_ = false;
       bool finished_   = false;
       time::TimePoint deadline_;

   public:
       explicit TesterBehaviour(Agent* ag) : Behaviour(ag) { listen("tester"); }

       void onStart() override { claim(MessageTemplate::any()); }

       void action() override {
           if (waiting_) {
               auto rep = receive();
               if (!rep && now() < deadline_) {    // wait for the answer (6 s at most)
                   blockUntil(deadline_);
                   return;
               }
               if (rep && rep->getPerformative() == ACLMessage::Performative::INFORM)
                   std::cout << "[Tester] answer: " << rep->getContent() << std::endl;
               else
                   std::cout << "[Tester] timeout or error" << std::endl;
               waiting_ = false;
               idx_++;
           }

           if (idx_ >= (int)questions_.size()) {
               // All questions asked -> stop the LLMAgent
               ACLMessage cancel(ACLMessage::Performative::CANCEL);
               cancel.setSender(AgentIdentifier{"tester"});
               cancel.addReceiver(AgentIdentifier{"llm-agent"});
               send(cancel);
               finished_ = true;
               return;
           }

           ACLMessage req(ACLMessage::Performative::REQUEST);
           req.setSender(AgentIdentifier{"tester"});
           req.addReceiver(AgentIdentifier{"llm-agent"});
           req.setContent(questions_[idx_]);
           req.setConversationId("q-" + std::to_string(idx_));

           std::cout << "[Tester] question " << idx_ + 1
                     << ": " << questions_[idx_] << std::endl;

           send(req);
           waiting_ = true;
           deadline_  = now() + std::chrono::seconds(6);
           blockUntil(deadline_);
       }

       bool done() override { return finished_; }
       void onEnd() override { this_agent->doDelete(); }
   };

   class TesterAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new TesterBehaviour(this));
       }
   };

   // -- main ---------------------------------------------------------------------

   int main(int argc, char* argv[]) {
       std::string script = (argc >= 2) ? argv[1] : "llm_agent.py";

       AgentCore::initAgentSystem();

       LLMAgent    llm(script);
       TesterAgent tester;

       llm.init();
       // Give the Python script time to start
       std::this_thread::sleep_for(std::chrono::milliseconds(300));
       tester.init();

       AgentCore::syncAgentSystem();
       return 0;
   }

Running the example
-------------------

.. code-block:: bash

   # With OpenAI
   export OPENAI_API_KEY=sk-...
   ./build/examples/llm_agent examples/llm_agent.py

   # Without a key (echo mode - works without an LLM)
   ./build/examples/llm_agent examples/llm_agent.py

   # With Ollama (local)
   ollama run llama3
   ./build/examples/llm_agent examples/my_ollama_agent.py

Expected output (with an LLM):

.. code-block:: text

   [Tester] question 1: What is the role of an AMS agent in FIPA?
   [Tester] answer: The AMS (Agent Management System) is the central
   directory of the FIPA platform. It manages the life cycle of agents:
   creation, registration, suspension, deletion.

   [Tester] question 2: Explain the Contract Net protocol in one sentence.
   [Tester] answer: Contract Net is a negotiation protocol in which a
   coordinator issues a call for proposals (CFP), candidates propose or
   refuse, and the coordinator selects the best one.

Robustness of PythonBehaviour
-----------------------------

``PythonBehaviour`` handles failures of the Python process transparently:

- If Python dies during a write -> ``EPIPE`` detected, behaviour ended cleanly
- If Python closes its ``stdout`` -> ``read()`` returns 0, behaviour ended
- If Python stops answering -> the next tick checks with ``waitpid`` that the process is alive
- If the LLM raises an exception -> the Python script catches it and returns an error action;
  the C++ process is not affected

Several LLM agents at once
--------------------------

You can run several LLM agents in the same MAS, each with its own
personality and its own model:

.. code-block:: cpp

   LLMAgent expert   ("agents/expert.py", "gpt-4o",      "You are a FIPA expert.");
   LLMAgent moderator("agents/modo.py",   "gpt-4o-mini", "You are a moderator.");
   LLMAgent local    ("agents/local.py",  "llama3",      "You are a local assistant.");

   expert.init();
   moderator.init();
   local.init();

   AgentCore::syncAgentSystem();

Each Python script is an independent process with its own conversation
history. Agents communicate with each other through ACL messages like
any other gAgent agent.
