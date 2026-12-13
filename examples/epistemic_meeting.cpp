/*
 * epistemic_meeting.cpp - Un agent qui planifie ce que les autres doivent
 * savoir, et le leur dit par messages ACL (EpistemicPlanBehaviour)
 *
 * Quatre agents gAgent en simulation (temps virtuel) : alice sait que la
 * réunion a lieu en salle A. Son EpistemicPlanBehaviour calcule qui informer
 * pour que bob et carol le sachent sans que dave puisse le savoir
 * (examples/epddl/meeting-*), puis exécute le plan : chaque action
 * 'tell_alice_x' devient un INFORM privé à x, et l'étape n'est finie que
 * lorsque x en accuse réception (CONFIRM). Le calcul dure 200 ms, un
 * message met 50 ms à arriver.
 *
 *   epistemic_meeting
 *
 * Construit avec -DGAGENT_WITH_EPLANNER=ON.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/planning/EpistemicPlanBehaviour.hpp>

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::planning;
using namespace std::chrono_literals;

static std::string horloge(time::TimePoint t)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "%5.2f s", time::toMicros(t) / 1e6);
    return buf;
}

/** 'tell_alice_bob' -> "bob" ; 'announce_alice' -> "" (tout le monde). */
static std::string destinataire(const std::string& action)
{
    if (action.rfind("tell_", 0) != 0) return "";
    return action.substr(action.rfind('_') + 1);
}

// -- alice --------------------------------------------------------------------------

class Organisatrice : public EpistemicPlanBehaviour {
public:
    Organisatrice(Agent* a, std::shared_ptr<const EpistemicPlanner> ep, PlannerOptions o)
        : EpistemicPlanBehaviour(a, std::move(ep), "alice", {}, std::move(o)) {}

protected:
    void planAdopted(const PlanAttempt& p) override {
        EpistemicPlanBehaviour::planAdopted(p);
        std::cout << horloge(now()) << "  alice : plan";
        for (const auto& s : p.steps) std::cout << " " << s;
        std::cout << "\n";
    }

    StepStatus execute(const std::string& action) override {
        std::vector<std::string> vers;
        if (const std::string d = destinataire(action); !d.empty()) vers = {d};
        else vers = {"bob", "carol", "dave"};
        for (const auto& d : vers) {
            ACLMessage m(ACLMessage::Performative::INFORM);
            m.setSender(AgentIdentifier{"alice"});
            m.addReceiver(AgentIdentifier{d});
            m.setContent("(room-a)");
            m.setConversationId(action);
            send(m);
        }
        attendus_ = vers.size();
        std::cout << horloge(now()) << "  alice : " << action << " -> INFORM (room-a)\n";
        return StepStatus::Pending;     // fini quand les destinataires ont confirmé
    }

    void onPlanEnd(PlanOutcome o, const std::string& raison) override {
        const auto& ep = planner();
        std::cout << horloge(now()) << "  alice : " << (o == PlanOutcome::Succeeded ? "but atteint" : "échec")
                  << (raison.empty() ? "" : " (" + raison + ")") << "\n"
                  << "          selon alice : bob sait "
                  << (ep.holds(belief(), "([bob] (room-a))") ? "oui" : "non")
                  << ", carol sait " << (ep.holds(belief(), "([carol] (room-a))") ? "oui" : "non")
                  << ", dave sait si " << (ep.holds(belief(), "([Kw. dave] (room-a))") ? "oui" : "non") << "\n";
    }

public:
    /** Un accusé de réception ; l'étape est finie au dernier. */
    void confirme() { if (attendus_ > 0 && --attendus_ == 0) stepFinished(true); }

private:
    std::size_t attendus_ = 0;
};

/** Reçoit les CONFIRM des destinataires. */
class Accuses : public Behaviour {
public:
    Accuses(Agent* a, Organisatrice* o) : Behaviour(a), orga_(o) {}
    void action() override {
        while (auto m = receiveUnclaimed())
            if (m->getPerformative() == ACLMessage::Performative::CONFIRM) {
                std::cout << horloge(now()) << "  alice : CONFIRM de " << m->getSender().name << "\n";
                orga_->confirme();
            }
        if (orga_->done()) { fini_ = true; return; }
        block();
    }
    bool done() override { return fini_; }
private:
    Organisatrice* orga_;
    bool fini_ = false;
};

// -- bob, carol, dave -------------------------------------------------------------------

/** Lit les INFORM, retient ce qu'il apprend, confirme. */
class Ecoute : public CyclicBehaviour {
public:
    Ecoute(Agent* a, std::string nom) : CyclicBehaviour(a), nom_(std::move(nom)) {}
    void action() override {
        while (auto m = receiveUnclaimed()) {
            if (m->getPerformative() != ACLMessage::Performative::INFORM) continue;
            std::cout << horloge(now()) << "  " << nom_ << " : apprend " << m->getContent()
                      << " de " << m->getSender().name << "\n";
            ACLMessage r = m->createReply(ACLMessage::Performative::CONFIRM);
            r.setSender(AgentIdentifier{nom_});
            send(r);
        }
        block();
    }
private:
    std::string nom_;
};

class Participant : public Agent {
public:
    using Init = std::function<void(Participant&)>;
    // Sans transport : le SimExecutor lui donne le sien (SimTransport).
    Participant(std::string nom, Init init) : init_(std::move(init)) { setAgentName(nom); }
    void setup() override { init_(*this); }
    using Agent::addBehaviour;
private:
    Init init_;
};

int main()
{
    const std::string dir = std::string(GAGENT_EXAMPLES_DIR) + "/epddl/";
    EpistemicLoadOptions lo;
    lo.library_dirs = {dir};
    std::shared_ptr<const EpistemicPlanner> ep =
        EpistemicPlanner::fromFiles({dir + "meeting-domain.epddl", dir + "meeting-problem.epddl"}, lo);

    Organisatrice* orga = nullptr;
    Participant alice("alice", [&](Participant& a) {
        PlannerOptions o;
        o.sim_plan_duration = laws::constant(200ms);
        o.label = "reunion";
        orga = new Organisatrice(&a, ep, o);
        a.addBehaviour(orga);
        a.addBehaviour(new Accuses(&a, orga));
    });
    std::vector<std::unique_ptr<Participant>> autres;
    for (const char* nom : {"bob", "carol", "dave"})
        autres.push_back(std::make_unique<Participant>(nom, [nom](Participant& a) {
            a.addBehaviour(new Ecoute(&a, nom));
        }));

    SimExecutor::Options so;
    so.seed = 1;
    so.default_link.delay = laws::constant(50ms);
    SimExecutor sim(so);
    sim.add(alice);
    for (auto& p : autres) sim.add(*p);
    sim.runUntil(time::fromMicros(5'000'000));

    const bool ok = orga && orga->outcome() == PlanOutcome::Succeeded;
    std::cout << "\nRéunion organisée : " << (ok ? "oui" : "non") << "\n";
    return ok ? 0 : 1;
}
