/*
 * trace_scenario.cpp - Simulation dont la trace sert aux tests de gagent-trace
 *
 * Lancé par tests/python/test_trace_tool.py avec GAGENT_LOG_DIR : le journal
 * JSON de la simulation est écrit dans ce dossier. Ce qui s'y passe, en deux
 * secondes virtuelles :
 *
 *   alice -> bob    REQUEST, bob répond INFORM            (conversation saine)
 *   alice -> carol  REQUEST "sans-reponse" : carol ne répond jamais
 *   alice -> dave   REQUEST "perdue" : le lien perd tout  (acl_drop sim_loss)
 *   alice -> ghost  INFORM  "fantome" : personne          (acl_drop no_such_agent)
 *   alice -> erin   INFORM  "lente" : dix secondes de trajet, jamais livré
 *   frank           un behaviour lève une exception       (behaviour_exception)
 *   alice -> bob    INFORM "grosse" : 70 000 caractères   (contenu écrit à part)
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/utils/Logger.hpp>

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::protocols;
using namespace std::chrono_literals;

struct Node : Agent {
    std::function<void(Agent*)> s;
    Node(const std::string& name, std::function<void(Agent*)> f) : s(std::move(f)) { setAgentName(name); }
    void setup() override { s(this); }
};

/** Les envois d'alice qui tournent mal. */
struct Troubles : OneShotBehaviour {
    explicit Troubles(Agent* a) : OneShotBehaviour(a) {}

    void send(ACLMessage::Performative p, const std::string& to, const std::string& conv,
              const std::string& content = "x") {
        ACLMessage m(p);
        m.setSender(AgentIdentifier{"alice"});
        m.addReceiver(AgentIdentifier{to});
        m.setConversationId(conv);
        m.setContent(content);
        this_agent->transport().send(to, m);
    }

    void action() override {
        send(ACLMessage::Performative::REQUEST, "carol", "sans-reponse");
        send(ACLMessage::Performative::REQUEST, "dave",  "perdue");
        send(ACLMessage::Performative::INFORM,  "ghost", "fantome");
        send(ACLMessage::Performative::INFORM,  "erin",  "lente");
        send(ACLMessage::Performative::INFORM,  "bob",   "grosse", std::string(70000, 'g'));
    }
};

/** Reçoit les messages de l'agent, et n'en fait rien. */
struct Idle : CyclicBehaviour {
    explicit Idle(Agent* a) : CyclicBehaviour(a) {}
    void onStart() override { this_agent->mailbox(this_agent->getAgentId().getAgentName()); }
    void action() override { block(); }
};

struct Faulty : OneShotBehaviour {
    explicit Faulty(Agent* a) : OneShotBehaviour(a) {}
    void action() override { throw std::runtime_error("panne de frank"); }
};

int main()
{
    if (!Logger::jsonActive()) {
        std::cerr << "trace_scenario : définir GAGENT_LOG_DIR\n";
        return 2;
    }
    Logger::setContext({{"run", "scenario"}});

    SimExecutor::Options o;
    o.seed         = 7;
    o.default_link = LinkModel{laws::constant(10ms)};
    SimExecutor sim(o);
    LinkModel lossy; lossy.delay = laws::constant(10ms); lossy.loss = 1.0;
    LinkModel slow;  slow.delay  = laws::constant(10s);
    sim.simTransport().setLink("alice", "dave", lossy);
    sim.simTransport().setLink("alice", "erin", slow);

    Node bob("bob",     [](Agent* a) { a->addBehaviour(new RequestParticipant(a, "bob", 0)); });
    Node carol("carol", [](Agent* a) { a->addBehaviour(new Idle(a)); });
    Node dave("dave", [](Agent* a) { a->addBehaviour(new Idle(a)); });
    Node erin("erin", [](Agent* a) { a->addBehaviour(new Idle(a)); });
    Node frank("frank", [](Agent* a) { a->addBehaviour(new Faulty(a)); });
    Node alice("alice", [](Agent* a) {
        a->addBehaviour(new RequestInitiator(a, "alice", "bob", "calcul", "", 1000));
        a->addBehaviour(new Troubles(a));
    });
    for (Agent* a : {static_cast<Agent*>(&bob), static_cast<Agent*>(&carol),
                     static_cast<Agent*>(&dave), static_cast<Agent*>(&erin),
                     static_cast<Agent*>(&frank), static_cast<Agent*>(&alice)})
        sim.add(*a);
    sim.runUntil(time::fromMicros(2'000'000));
    return 0;
}
