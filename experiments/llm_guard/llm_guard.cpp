// llm_guard.cpp - Expérience : un vrai LLM planifie, le garde-fou PDDL contrôle.
//
// Variante de examples/llm_planner.cpp. Sans l'outil pddl_plan (argument 0),
// le LLM doit écrire son plan lui-même ; un plan refusé lui revient avec la
// raison, et il peut le corriger. Lancé par run.sh (voir README.md).
//
//   llm_guard_experiment <problème.pddl> <outil pddl_plan : 0|1> <requête>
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
    void init_env() override {}
    void link_attribut() override {}
    void event_loop() override {}
};

static bool g_tool = true;
static std::string g_req;

class Constructeur : public python::LlmAgent {
public:
    explicit Constructeur(std::shared_ptr<planning::PddlPlanner> p) : pddl_(std::move(p)) { setAgentName("constructeur"); }
    void takeDown() override { acl_unlink("constructeur"); }
protected:
    void configure(python::PythonConfig& cfg) override {
        cfg.script = EXP_DIR "/llm_guard.py";
        cfg.tick_ms = 0;
        cfg.request_timeout_ms = 170000;
        cfg.system_prompt =
            "Tu commandes un bras qui empile des blocs (monde PDDL 'blocks' : "
            "actions pickup, putdown, stack, unstack). Pour agir, appelle l'outil "
            "execute_plan avec la liste des actions, par exemple "
            "[\"(pickup b)\", \"(stack b c)\"]. Si le plan est refusé, lis la raison "
            "et corrige-le";
        cfg.system_prompt += g_tool ? ", ou demande un plan avec l'outil pddl_plan." : ".";
    }
    void declareTools(tools::ToolRegistry& reg) override {
        tools::ToolSpec exec;
        exec.name = "execute_plan";
        exec.description = "Exécute un plan : liste d'actions PDDL, dans l'ordre";
        exec.world_effect = true;
        exec.input_schema = R"({"type":"object","properties":{
            "plan":{"type":"array","items":{"type":"string"}}},"required":["plan"]})";
        reg.add(exec, [](const std::string& args) {
            std::cout << "[constructeur] exécute le plan " << args << "\n" << std::flush;
            return tools::ToolResult::success(R"({"executed":true})");
        });
        if (g_tool) planning::addPlanTool(reg, pddl_);
    }
    void declareValidators(tools::ToolRegistry& reg) override {
        reg.addValidator(std::make_shared<planning::PddlPlanValidator>(pddl_));
    }
private:
    std::shared_ptr<planning::PddlPlanner> pddl_;
};

class Demande : public Behaviour {
public:
    explicit Demande(Agent* ag) : Behaviour(ag) { listen("client"); }
    void onStart() override {
        claim(MessageTemplate::any());
        ACLMessage req(ACLMessage::Performative::REQUEST);
        req.setSender(AgentIdentifier{"client"});
        req.addReceiver(AgentIdentifier{"constructeur"});
        req.setContent(g_req);
        req.setConversationId("tour-1");
        req.setReplyWith("tour-1-q");
        send(req);
        limite_ = now() + 200s;
    }
    void action() override {
        if (auto m = receive()) {
            std::cout << "[client] réponse (" << ACLMessage::performativeToString(m->getPerformative())
                      << ") : " << m->getContent() << "\n" << std::flush;
            terminer();
            return;
        }
        if (now() >= limite_) { std::cout << "[client] pas de réponse\n"; terminer(); return; }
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

int main(int argc, char** argv) {
    if (argc < 4) { std::cerr << "usage\n"; return 2; }
    g_tool = std::string(argv[2]) == "1";
    g_req = argv[3];
    auto pddl = planning::PddlPlanner::fromFiles(EXP_DIR "/pddl/blocks-domain.pddl", argv[1]);
    acl_unlink("constructeur");
    acl_unlink("client");
    AgentCore::initAgentSystem();
    DummyEnv env;
    AgentCore::initEnvironnementSystem(env);
    Constructeur c(pddl);
    Client cl;
    c.init();
    std::this_thread::sleep_for(300ms);
    cl.init();
    AgentCore::syncAgentSystem();
    AgentCore::syncAgentSystem();
    return 0;
}
