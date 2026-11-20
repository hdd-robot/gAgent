/*
 * sim_negotiation.cpp — Deux agents négocient en simulation, avec pertes
 *
 * « acheteuse » doit transférer 20 obligations à « vendeur ». Chaque
 * transfert est une négociation FIPA Propose : PROPOSE → ACCEPT-PROPOSAL
 * (ou REJECT-PROPOSAL quand le vendeur a atteint sa capacité de 15).
 * Le réseau perd 10 % des messages dans chaque sens et met 5 à 50 ms par
 * trajet. Une offre sans réponse expire au bout de 200 ms et est relancée,
 * trois tentatives au plus.
 *
 * Tout se passe en temps virtuel (SimExecutor) : l'exécution est
 * instantanée et reproductible — même graine, même trace JSON.
 *
 *   sim_negotiation [--seed N] [--loss P] [--trace fichier.jsonl]
 *
 * Seules des lois entières (uniforme) et la perte sont utilisées : la trace
 * est identique d'une plateforme à l'autre, ce qui permet de la versionner
 * comme référence (tests/data/sim_negotiation_seed42.jsonl).
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/Propose.hpp>
#include <gagent/utils/Logger.hpp>

#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <iostream>
#include <string>

using namespace gagent;
using namespace gagent::protocols;
using namespace std::chrono_literals;

// ── Vendeur : accepte tant qu'il lui reste de la capacité ───────────────────

class Vendeur : public ProposeResponder {
public:
    explicit Vendeur(Agent* ag) : ProposeResponder(ag, "vendeur") {}

    Decision evaluateProposal(const ACLMessage& offre) override {
        // Une offre relancée après une réponse perdue a déjà été traitée :
        // on renvoie la même décision (idempotence).
        const std::string& obligation = offre.getContent();
        auto it = decisions_.find(obligation);
        if (it == decisions_.end()) {
            const bool accepte = acceptees_ < CAPACITE;
            if (accepte) ++acceptees_;
            it = decisions_.emplace(obligation, accepte).first;
        }
        return it->second ? Decision::Accept : Decision::Reject;
    }

    int acceptees() const { return acceptees_; }

private:
    static constexpr int CAPACITE = 15;
    int acceptees_ = 0;
    std::map<std::string, bool> decisions_;
};

// ── Acheteuse : une négociation à la fois, relance sur échéance ─────────────

class Acheteuse;

/** Une tentative de transfert ; prévient l'acheteuse quand elle se termine. */
class Offre : public ProposeInitiator {
public:
    Offre(Agent* ag, Behaviour* parent, const std::string& obligation)
        : ProposeInitiator(ag, "acheteuse", "vendeur", obligation, "obligations", 200)
        , parent_(parent) {}
    void onEnd() override { parent_->restart(); }
private:
    Behaviour* parent_;
};

class Acheteuse : public Behaviour {
public:
    explicit Acheteuse(Agent* ag) : Behaviour(ag) {}

    void action() override {
        if (offre_ && !offre_->done()) { block(); return; }   // négociation en cours

        if (offre_) {   // la négociation précédente vient de se terminer
            switch (offre_->outcome()) {
            case ProposeInitiator::Outcome::Accepted: ++acceptees; suivante(); break;
            case ProposeInitiator::Outcome::Rejected: ++refusees;  suivante(); break;
            default:   // pas de réponse : relance, ou abandon après 3 tentatives
                if (tentative_ < 3) ++tentative_; else { ++abandonnees; suivante(); }
            }
            offre_ = nullptr;
        }
        if (numero_ >= 20) { fini_ = true; fin_ms = time::toMicros(now()) / 1000; return; }

        ++tentatives;
        offre_ = new Offre(this_agent, this, "obligation-" + std::to_string(numero_));
        this_agent->addBehaviour(offre_);
        block();
    }

    bool done() override { return fini_; }

    int acceptees = 0, refusees = 0, abandonnees = 0, tentatives = 0;
    std::int64_t fin_ms = -1;

private:
    void suivante() { ++numero_; tentative_ = 1; }

    Offre* offre_    = nullptr;
    int    numero_   = 0;
    int    tentative_ = 1;
    bool   fini_     = false;
};

class Agent_ : public Agent {
public:
    Agent_(const std::string& nom, std::function<void(Agent*)> s) : s_(std::move(s)) { setAgentName(nom); }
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

    Vendeur*   vendeur   = nullptr;
    Acheteuse* acheteuse = nullptr;
    Agent_ v("vendeur",   [&](Agent* a) { vendeur   = new Vendeur(a);   a->addBehaviour(vendeur); });
    Agent_ a("acheteuse", [&](Agent* x) { acheteuse = new Acheteuse(x); x->addBehaviour(acheteuse); });

    SimExecutor::Options o;
    o.seed               = seed;
    o.default_link.delay = laws::uniform(5ms, 50ms);
    o.default_link.loss  = loss;
    SimExecutor sim(o);
    sim.add(v);
    sim.add(a);
    sim.runUntil(time::fromMicros(60'000'000));   // 60 s virtuelles, largement assez

    Logger::getInstance().setJsonSink(nullptr);

    const auto st = sim.simTransport().stats();
    std::cout << "Négociation simulée (graine " << seed << ", perte " << loss * 100 << " %)\n"
              << "  obligations transférées : " << acheteuse->acceptees << "\n"
              << "  refusées (capacité)     : " << acheteuse->refusees << "\n"
              << "  abandonnées (3 échecs)  : " << acheteuse->abandonnees << "\n"
              << "  tentatives              : " << acheteuse->tentatives << "\n"
              << "  messages : " << st.sent << " envoyés, " << st.delivered << " livrés, "
              << st.dropped << " perdus\n"
              << "  fin de la négociation à " << acheteuse->fin_ms << " ms virtuelles\n"
              << "  divergence : " << vendeur->acceptees() - acheteuse->acceptees
              << " obligation(s) acceptée(s) par le vendeur mais crue(s) abandonnée(s)"
                 " par l'acheteuse (ACCEPT perdu trois fois)\n";

    // Une perte ne peut faire croire à l'acheteuse un transfert qui n'a pas
    // eu lieu : elle n'en connaît jamais plus que le vendeur.
    const bool coherent = acheteuse->done() && acheteuse->acceptees <= vendeur->acceptees();
    return coherent ? 0 : 1;
}
