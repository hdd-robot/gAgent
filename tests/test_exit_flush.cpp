/*
 * test_exit_flush.cpp — Les derniers messages d'un agent qui se termine
 *                       doivent être livrés
 *
 * Cause de l'échec intermittent de test_contract_net (« 2 REFUSE reçus ») :
 * un participant envoie son REFUSE puis appelle doDelete() dans onEnd(), qui
 * fait transport().flush() puis _exit(0). Si flush() se contente de
 * zmq_close(), le linger ZMQ n'est pas respecté (seul zmq_ctx_term l'attend)
 * et _exit tue les threads d'E/S de ZMQ avant l'envoi.
 *
 * Scénario, répété ROUNDS fois : un agent (processus fils) envoie BURST
 * messages au processus principal puis se termine immédiatement par
 * doDelete(). Le principal doit recevoir les BURST messages de chaque tour.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/AgentCore.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/messaging/AclMQ.hpp>

#include <iostream>
#include <set>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

using namespace gagent;
using namespace gagent::messaging;

static constexpr int ROUNDS = 20;
static constexpr int BURST  = 20;

class BurstThenExit : public Behaviour {
public:
    BurstThenExit(Agent* ag, std::string me, std::string sink, int round)
        : Behaviour(ag), me_(std::move(me)), sink_(std::move(sink)), round_(round) {}

    void action() override {
        for (int i = 0; i < BURST; ++i) {
            ACLMessage m(ACLMessage::Performative::INFORM);
            m.setSender(AgentIdentifier{me_});
            m.addReceiver(AgentIdentifier{sink_});
            m.setConversationId("r" + std::to_string(round_));
            m.setContent(std::to_string(round_) + ":" + std::to_string(i));
            acl_send(sink_, m);
        }
    }
    bool done() override { return true; }
    // Comme les participants de test_contract_net : sortie immédiate.
    void onEnd() override { this_agent->doDelete(); }

private:
    std::string me_, sink_;
    int round_;
};

class SenderAgent : public Agent {
public:
    SenderAgent(std::string me, std::string sink, int round)
        : me_(std::move(me)), sink_(std::move(sink)), round_(round) {}
    void setup() override { addBehaviour(new BurstThenExit(this, me_, sink_, round_)); }
private:
    std::string me_, sink_;
    int round_;
};

int main()
{
    const std::string P    = std::to_string(::getpid()) + "-";
    const std::string sink = P + "sink";
    acl_unlink(sink);
    acl_bind(sink);   // le principal reçoit

    AgentCore::initAgentSystem();

    int complete_rounds = 0;
    int lost_total      = 0;

    for (int r = 0; r < ROUNDS; ++r) {
        SenderAgent sender(P + "sender" + std::to_string(r), sink, r);
        sender.init();

        std::set<std::string> got;
        while ((int)got.size() < BURST) {
            auto m = acl_receive(sink, 3000);
            if (!m) break;                                   // plus rien : perte
            if (m->getConversationId() == "r" + std::to_string(r))
                got.insert(m->getContent());
        }
        ::waitpid(sender.chldpid, nullptr, 0);

        int lost = BURST - (int)got.size();
        lost_total += lost;
        if (lost == 0) ++complete_rounds;
        else std::cout << "  tour " << r << " : " << lost << " message(s) perdu(s)\n";
    }

    acl_unlink(sink);

    std::cout << "Tours complets : " << complete_rounds << "/" << ROUNDS
              << ", messages perdus : " << lost_total << "/" << ROUNDS * BURST << "\n";
    bool ok = (lost_total == 0);
    std::cout << "  [" << (ok ? "OK  " : "FAIL") << "] aucun message perdu à la sortie d'un agent\n";
    return ok ? 0 : 1;
}
