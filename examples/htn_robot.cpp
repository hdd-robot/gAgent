/*
 * htn_robot.cpp - Un agent qui suit un plan hiérarchique (HtnPlanBehaviour)
 *
 * Deux agents en simulation (temps virtuel) partagent un monde :
 *   - robot : un HtnPlanBehaviour réalise les tâches du problème
 *     ((deliver box1 office), (deliver box2 kitchen)) ; un déplacement dure
 *     2 s, un chargement 1 s, le calcul d'un plan 300 ms ;
 *   - collegue : à 9 s, il porte lui-même box2 dans la cuisine.
 *
 * Le robot constate l'écart après son action suivante et replanifie. Il
 * avait déjà commencé (deliver box2 kitchen) : la réparation hiérarchique
 * (aller au labo, charger box2...) n'a plus de plan, et restartIfStuck lui
 * fait replanifier les tâches de départ depuis le monde observé : tout est
 * livré, il s'arrête.
 *
 *   htn_robot [domaine.hddl probleme.hddl]
 *
 * Par défaut : examples/hddl/delivery-domain.hddl et delivery-problem.hddl.
 * Construit avec -DGAGENT_WITH_HPLANNER=ON.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/planning/HtnPlanBehaviour.hpp>

#include <cstdio>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace gagent;
using namespace gagent::planning;
using namespace std::chrono_literals;

// Le monde partagé par les deux agents (un seul thread en simulation).
static std::set<std::string> monde = {"(robot-at hall)", "(parcel-at box1 kitchen)",
                                      "(parcel-at box2 lab)"};

static void remplacer(const std::string& avant, const std::string& apres)
{
    monde.erase(avant);
    monde.insert(apres);
}

static std::string horloge(time::TimePoint t)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "%6.1f s", time::toMicros(t) / 1e6);
    return buf;
}

// -- Le robot -------------------------------------------------------------------

class Livreur : public HtnPlanBehaviour {
public:
    Livreur(Agent* a, std::shared_ptr<const HtnPlanner> htn, PlannerOptions o)
        : HtnPlanBehaviour(a, std::move(htn), {}, std::move(o)) {
        restartIfStuck(true);
    }

    // L'action en cours, terminée par le behaviour Moteurs (réveillé ici).
    std::optional<HtnPlan::Action> en_cours;
    Behaviour* moteurs = nullptr;

protected:
    std::vector<std::string> observe() override { return {monde.begin(), monde.end()}; }

    StepStatus execute(const HtnPlan::Action& a) override {
        std::cout << horloge(now()) << "  robot    : " << a.text() << "\n";
        en_cours = a;
        moteurs->restart();
        return StepStatus::Pending;
    }

    void planAdopted(const PlanAttempt& p) override {
        HtnPlanBehaviour::planAdopted(p);
        std::cout << horloge(now()) << "  robot    : plan de " << p.steps.size() << " actions";
        if (replans() > 0) std::cout << " (replanification " << replans() << ")";
        std::cout << "\n";
    }

    void onPlanEnd(PlanOutcome o, const std::string& raison) override {
        std::cout << horloge(now()) << "  robot    : fin : "
                  << (o == PlanOutcome::Succeeded ? "succès" : "échec") << (raison.empty() ? "" : " (" + raison + ")")
                  << ", " << replans() << " replanification(s)\n";
        moteurs->restart();
    }
};

/** Exécute l'action en cours : 2 s pour un déplacement, 1 s sinon. */
class Moteurs : public Behaviour {
public:
    Moteurs(Agent* a, Livreur* l) : Behaviour(a), livreur_(l) { l->moteurs = this; }
    void action() override {
        if (livreur_->done()) { fini_ = true; return; }
        if (!livreur_->en_cours) { block(); return; }
        const HtnPlan::Action a = *livreur_->en_cours;
        if (!echeance_) { echeance_ = now() + (a.name == "move" ? 2s : 1s); blockUntil(*echeance_); return; }
        if (now() < *echeance_) { blockUntil(*echeance_); return; }
        const auto& x = a.arguments;
        if (a.name == "move")   remplacer("(robot-at " + x[0] + ")", "(robot-at " + x[1] + ")");
        if (a.name == "load")   remplacer("(parcel-at " + x[0] + " " + x[1] + ")", "(carrying " + x[0] + ")");
        if (a.name == "unload") remplacer("(carrying " + x[0] + ")", "(parcel-at " + x[0] + " " + x[1] + ")");
        livreur_->en_cours.reset();
        echeance_.reset();
        livreur_->stepFinished(true);
    }
    bool done() override { return fini_; }
private:
    Livreur* livreur_;
    std::optional<time::TimePoint> echeance_;
    bool fini_ = false;
};

class Robot : public Agent {
public:
    Robot(std::shared_ptr<const HtnPlanner> htn) : htn_(std::move(htn)) {
        setAgentName("robot");
        setTransport(std::make_shared<messaging::MockTransport>(std::make_shared<messaging::MockBus>()));
    }
    void setup() override {
        PlannerOptions o;
        o.sim_plan_duration = laws::constant(300ms);
        o.label = "livraison";
        auto* livreur = new Livreur(this, htn_, o);
        addBehaviour(livreur);
        addBehaviour(new Moteurs(this, livreur));
    }
private:
    std::shared_ptr<const HtnPlanner> htn_;
};

// -- Le collègue ------------------------------------------------------------------

class Collegue : public Agent {
public:
    Collegue() {
        setAgentName("collegue");
        setTransport(std::make_shared<messaging::MockTransport>(std::make_shared<messaging::MockBus>()));
    }
    void setup() override {
        struct Porter : WakerBehaviour {
            Porter(Agent* a) : WakerBehaviour(a, 9000) {}
            void onWake() override {
                std::cout << horloge(now()) << "  collegue : porte box2 dans la cuisine\n";
                remplacer("(parcel-at box2 lab)", "(parcel-at box2 kitchen)");
            }
        };
        addBehaviour(new Porter(this));
    }
};

int main(int argc, char** argv)
{
    const std::string dir = std::string(GAGENT_EXAMPLES_DIR) + "/hddl/";
    const std::string domaine  = argc > 2 ? argv[1] : dir + "delivery-domain.hddl";
    const std::string probleme = argc > 2 ? argv[2] : dir + "delivery-problem.hddl";

    std::shared_ptr<const HtnPlanner> htn = HtnPlanner::fromFiles(domaine, probleme);
    Robot robot(htn);
    Collegue collegue;

    SimExecutor sim(SimExecutor::Options{1});
    sim.add(robot);
    sim.add(collegue);
    sim.runUntil(time::fromMicros(120'000'000));

    const bool livre = monde.count("(parcel-at box1 office)") && monde.count("(parcel-at box2 kitchen)");
    std::cout << "\nMonde final : box1 au bureau et box2 dans la cuisine : " << (livre ? "oui" : "non") << "\n";
    return livre ? 0 : 1;
}
