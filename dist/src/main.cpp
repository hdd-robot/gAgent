#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/AgentCore.hpp>
#include <chrono>
#include <iostream>

using namespace gagent;

// Un behaviour est une tâche de l'agent : action() est rappelée tant que
// done() retourne false. Les behaviours d'un agent s'exécutent à tour de
// rôle sur un même thread : action() ne doit pas bloquer. Pour attendre,
// block(durée) rend la main et l'agent rappelle action() à l'échéance.
class HelloBehaviour : public Behaviour {
    int count_ = 0;
public:
    HelloBehaviour(Agent* ag) : Behaviour(ag) {}

    void action() override {
        std::cout << "[HelloAgent] Hello ! (" << ++count_ << "/5)" << std::endl;
        block(std::chrono::seconds(1));
    }

    bool done() override { return count_ >= 5; }
};

// L'agent déclare ses behaviours dans setup().
class HelloAgent : public Agent {
public:
    void setup() override {
        addBehaviour(new HelloBehaviour(this));
    }
};

int main() {
    // Initialise le système (gestionnaires de signaux, etc.)
    AgentCore::initAgentSystem();

    // Crée et lance l'agent dans un processus enfant (fork)
    HelloAgent agent;
    agent.init();

    // Attend que l'agent ait terminé
    AgentCore::syncAgentSystem();
    return 0;
}
