/*
 * llm_planner.cpp — Un agent LLM qui planifie, sous le contrôle de S-Planner
 *
 * Deux agents :
 *   constructeur — LlmAgent. Son LLM doit construire une tour de blocs. Il
 *                  dispose de deux outils : execute_plan (agit sur le monde,
 *                  donc contrôlé par le garde-fou PDDL) et pddl_plan (demande
 *                  un plan à S-Planner). Script : llm_planner.py.
 *   client       — lui demande la tour, affiche la réponse, puis l'arrête.
 *
 * Le LLM propose, S-Planner vérifie, l'agent exécute : un plan faux est
 * refusé avec sa raison, et le LLM peut corriger.
 *
 * Lancement (depuis la racine du dépôt) :
 *   ./build/examples/llm_planner                       # LLM de démonstration, sans clé
 *   GAGENT_LLM=anthropic ./build/examples/llm_planner  # ou openai / ollama (+ GAGENT_LLM_MODEL)
 *
 * Construit avec -DGAGENT_WITH_SPLANNER=ON.
 */

#include <gagent/core/AgentCore.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/env/Environnement.hpp>
#include <gagent/messaging/AclMQ.hpp>
#include <gagent/planning/PddlPlanner.hpp>
#include <gagent/python/LlmAgent.hpp>

#include <chrono>
#include <iostream>
#include <memory>
#include <string>

using namespace gagent;
using namespace gagent::messaging;
using namespace std::chrono_literals;

class DummyEnv : public Environnement {
public:
    void init_env()      override {}
    void link_attribut() override {}
    void event_loop()    override {}
};

// ── L'agent LLM ──────────────────────────────────────────────────────────────

class Constructeur : public python::LlmAgent {
public:
    explicit Constructeur(std::shared_ptr<planning::PddlPlanner> pddl) : pddl_(std::move(pddl)) {
        setAgentName("constructeur");
    }
    void takeDown() override { acl_unlink("constructeur"); }

protected:
    void configure(python::PythonConfig& cfg) override {
        cfg.script             = GAGENT_EXAMPLES_DIR "/llm_planner.py";
        cfg.tick_ms            = 0;
        cfg.request_timeout_ms = 120000;   // un vrai LLM peut prendre son temps
        cfg.system_prompt =
            "Tu commandes un bras qui empile des blocs (monde PDDL « blocks » : "
            "actions pickup, putdown, stack, unstack). Pour agir, appelle l'outil "
            "execute_plan avec la liste des actions, par exemple "
            "[\"(pickup b)\", \"(stack b c)\"]. Si le plan est refusé, lis la raison "
            "et corrige-le, ou demande un plan avec l'outil pddl_plan.";
    }

    void declareTools(tools::ToolRegistry& outils) override {
        tools::ToolSpec exec;
        exec.name         = "execute_plan";
        exec.description  = "Exécute un plan : liste d'actions PDDL, dans l'ordre";
        exec.world_effect = true;   // agit sur le monde → contrôlé par le garde-fou
        exec.input_schema = R"({"type":"object","properties":{
            "plan":{"type":"array","items":{"type":"string"}}},"required":["plan"]})";
        outils.add(exec, [](const std::string& args) {
            std::cout << "[constructeur] exécute le plan " << args << "\n" << std::flush;
            return tools::ToolResult::success(R"({"executed":true})");
        });
        planning::addPlanTool(outils, pddl_);   // outil « pddl_plan »
    }

    void declareValidators(tools::ToolRegistry& outils) override {
        outils.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_));
    }

private:
    std::shared_ptr<planning::PddlPlanner> pddl_;
};

// ── Le client ────────────────────────────────────────────────────────────────

class Demande : public Behaviour {
public:
    explicit Demande(Agent* ag) : Behaviour(ag) { listen("client"); }

    void onStart() override {
        claim(MessageTemplate::any());
        ACLMessage req(ACLMessage::Performative::REQUEST);
        req.setSender(AgentIdentifier{"client"});
        req.addReceiver(AgentIdentifier{"constructeur"});
        req.setContent("Construis la tour : a sur b, et b sur c.");
        req.setConversationId("tour-1");
        req.setReplyWith("tour-1-q");
        std::cout << "[client] demande : " << req.getContent() << "\n" << std::flush;
        send(req);
        limite_ = now() + 180s;
    }

    void action() override {
        if (auto m = receive()) {
            std::cout << "[client] réponse (" << ACLMessage::performativeToString(m->getPerformative())
                      << ") : " << m->getContent() << "\n" << std::flush;
            terminer();
            return;
        }
        if (now() >= limite_) {
            std::cout << "[client] pas de réponse\n";
            terminer();
            return;
        }
        blockUntil(limite_);
    }

    bool done() override { return fini_; }

private:
    void terminer() {
        ACLMessage cancel(ACLMessage::Performative::CANCEL);
        cancel.setSender(AgentIdentifier{"client"});
        cancel.addReceiver(AgentIdentifier{"constructeur"});
        send(cancel);
        fini_ = true;
    }
    time::TimePoint limite_{};
    bool fini_ = false;
};

class Client : public Agent {
public:
    Client() { setAgentName("client"); }
    void setup() override { addBehaviour(new Demande(this)); }
    void takeDown() override { acl_unlink("client"); }
};

int main()
{
    std::shared_ptr<planning::PddlPlanner> pddl;
    try {
        pddl = planning::PddlPlanner::fromFiles(GAGENT_EXAMPLES_DIR "/pddl/blocks-domain.pddl",
                                                GAGENT_EXAMPLES_DIR "/pddl/blocks-problem.pddl");
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }

    acl_unlink("constructeur");
    acl_unlink("client");
    AgentCore::initAgentSystem();
    DummyEnv env;
    AgentCore::initEnvironnementSystem(env);

    Constructeur constructeur(pddl);
    Client client;
    constructeur.init();
    std::this_thread::sleep_for(300ms);   // laisser le script démarrer
    client.init();

    AgentCore::syncAgentSystem();
    AgentCore::syncAgentSystem();
    return 0;
}
