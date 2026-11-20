/*
 * sim_delegation.cpp — Délégation de tâches en simulation, avec pertes
 *
 * Un « coordinateur » doit confier 20 tâches à un « executant ». Chaque
 * délégation est une négociation FIPA Propose : PROPOSE → ACCEPT-PROPOSAL
 * (ou REJECT-PROPOSAL quand l'exécutant a atteint sa capacité de 15).
 * Le réseau perd 10 % des messages dans chaque sens et met 5 à 50 ms par
 * trajet. Une proposition sans réponse expire au bout de 200 ms et est
 * relancée, trois tentatives au plus.
 *
 * Tout se passe en temps virtuel (SimExecutor) : l'exécution est
 * instantanée et reproductible — même graine, même trace JSON.
 *
 *   sim_delegation [--seed N] [--loss P] [--trace fichier.jsonl]
 *
 * Seules des lois entières (uniforme) et la perte sont utilisées : la trace
 * est identique d'une plateforme à l'autre, ce qui permet de la versionner
 * comme référence (tests/data/sim_delegation_seed42.jsonl).
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/Propose.hpp>
#include <gagent/utils/Logger.hpp>

#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <string>

using namespace gagent;
using namespace gagent::protocols;
using namespace std::chrono_literals;

// ── Exécutant : accepte tant qu'il lui reste de la capacité ─────────────────

class Executant : public ProposeResponder {
public:
    explicit Executant(Agent* ag) : ProposeResponder(ag, "executant") {}

    Decision evaluateProposal(const ACLMessage& proposition) override {
        // Une proposition relancée après une réponse perdue a déjà été
        // traitée : on renvoie la même décision (idempotence).
        const std::string& tache = proposition.getContent();
        auto it = decisions_.find(tache);
        if (it == decisions_.end()) {
            const bool accepte = acceptees_ < CAPACITE;
            if (accepte) ++acceptees_;
            it = decisions_.emplace(tache, accepte).first;
        }
        return it->second ? Decision::Accept : Decision::Reject;
    }

    int acceptees() const { return acceptees_; }

private:
    static constexpr int CAPACITE = 15;
    int acceptees_ = 0;
    std::map<std::string, bool> decisions_;
};

// ── Coordinateur : une délégation à la fois, relance sur échéance ───────────

/** Une tentative de délégation ; prévient le coordinateur quand elle se termine. */
class Proposition : public ProposeInitiator {
public:
    Proposition(Agent* ag, Behaviour* parent, const std::string& tache)
        : ProposeInitiator(ag, "coordinateur", "executant", tache, "taches", 200)
        , parent_(parent) {}
    void onEnd() override { parent_->restart(); }
private:
    Behaviour* parent_;
};

class Coordinateur : public Behaviour {
public:
    explicit Coordinateur(Agent* ag) : Behaviour(ag) {}

    void action() override {
        if (prop_ && !prop_->done()) { block(); return; }   // délégation en cours

        if (prop_) {   // la délégation précédente vient de se terminer
            switch (prop_->outcome()) {
            case ProposeInitiator::Outcome::Accepted: ++acceptees; suivante(); break;
            case ProposeInitiator::Outcome::Rejected: ++refusees;  suivante(); break;
            default:   // pas de réponse : relance, ou abandon après 3 tentatives
                if (tentative_ < 3) ++tentative_; else { ++abandonnees; suivante(); }
            }
            prop_ = nullptr;
        }
        if (numero_ >= 20) { fini_ = true; fin_ms = time::toMicros(now()) / 1000; return; }

        ++tentatives;
        prop_ = new Proposition(this_agent, this, "tache-" + std::to_string(numero_));
        this_agent->addBehaviour(prop_);
        block();
    }

    bool done() override { return fini_; }

    int acceptees = 0, refusees = 0, abandonnees = 0, tentatives = 0;
    std::int64_t fin_ms = -1;

private:
    void suivante() { ++numero_; tentative_ = 1; }

    Proposition* prop_     = nullptr;
    int          numero_   = 0;
    int          tentative_ = 1;
    bool         fini_     = false;
};

class Noeud : public Agent {
public:
    Noeud(const std::string& nom, std::function<void(Agent*)> s) : s_(std::move(s)) { setAgentName(nom); }
    void setup() override { s_(this); }
private:
    std::function<void(Agent*)> s_;
};

int main(int argc, char** argv)
{
    std::uint64_t seed  = 42;
    double        loss  = 0.10;
    std::string   trace;
    for (int i = 1; i + 1 < argc; i += 2) {
        if      (!std::strcmp(argv[i], "--seed"))  seed  = std::stoull(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--loss"))  loss  = std::stod(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--trace")) trace = argv[i + 1];
    }

    std::ofstream out;
    if (!trace.empty()) {
        out.open(trace);
        Logger::getInstance().setJsonSink(&out);
    }

    Executant*    executant    = nullptr;
    Coordinateur* coordinateur = nullptr;
    Noeud e("executant",    [&](Agent* a) { executant    = new Executant(a);    a->addBehaviour(executant); });
    Noeud c("coordinateur", [&](Agent* a) { coordinateur = new Coordinateur(a); a->addBehaviour(coordinateur); });

    SimExecutor::Options o;
    o.seed               = seed;
    o.default_link.delay = laws::uniform(5ms, 50ms);
    o.default_link.loss  = loss;
    SimExecutor sim(o);
    sim.add(e);
    sim.add(c);
    sim.runUntil(time::fromMicros(60'000'000));   // 60 s virtuelles, largement assez

    Logger::getInstance().setJsonSink(nullptr);

    const auto st = sim.simTransport().stats();
    std::cout << "Délégation simulée (graine " << seed << ", perte " << loss * 100 << " %)\n"
              << "  tâches acceptées       : " << coordinateur->acceptees << "\n"
              << "  refusées (capacité)    : " << coordinateur->refusees << "\n"
              << "  abandonnées (3 échecs) : " << coordinateur->abandonnees << "\n"
              << "  tentatives             : " << coordinateur->tentatives << "\n"
              << "  messages : " << st.sent << " envoyés, " << st.delivered << " livrés, "
              << st.dropped << " perdus\n"
              << "  fin des délégations à " << coordinateur->fin_ms << " ms virtuelles\n"
              << "  divergence : " << executant->acceptees() - coordinateur->acceptees
              << " tâche(s) acceptée(s) par l'exécutant mais crue(s) abandonnée(s)"
                 " par le coordinateur (ACCEPT perdu trois fois)\n";

    // Une perte ne peut faire croire au coordinateur une délégation qui n'a
    // pas eu lieu : il n'en connaît jamais plus que l'exécutant.
    const bool coherent = coordinateur->done() && coordinateur->acceptees <= executant->acceptees();
    return coherent ? 0 : 1;
}
