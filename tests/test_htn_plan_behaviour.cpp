/*
 * test_htn_plan_behaviour.cpp - PlannerBehaviour / HtnPlanBehaviour
 *
 * Un robot livreur (domaine tests/data/hddl/delivery-*) dans un monde
 * simulé, en temps virtuel (SimExecutor) : le calcul d'un plan dure 100 ms.
 *    1. nominal (Offline) : plan calculé à 100 ms, exécuté, but atteint
 *    2. surprise (OnDeviation) : quelqu'un livre box2 à la place du robot ;
 *       replanification de ce qui reste, la tâche (deliver box2 kitchen)
 *       garde ses méthodes : plus rien à faire
 *    3. surprise avec ReplanPolicy::Never : échec
 *    4. action ratée (porte coincée une fois) : replanification, succès ;
 *       avec Never : échec
 *    5. actions qui durent (Pending, 50 ms chacune, terminées par un autre
 *       behaviour) : fin à 100 + n x 50 ms
 *    6. Online : un calcul avant chaque action, succès
 *    7. annulation pendant le calcul : Cancelled à l'instant de cancel()
 *    8. tâches déjà faites : plan vide, succès sans action
 *    9. but impossible (box1 a disparu) : échec "unsolvable"
 *   10. robot ramené dans le hall une fois, la méthode m-deliver déjà
 *       commencée : avec restartIfStuck, replanification des tâches de
 *       départ, succès
 *   11. perturbation à chaque pas : échec après max_replans
 *  Temps réel (RealExecutor) : calcul sur un worker, fin des actions et
 *  annulation depuis d'autres threads
 *   12. actions terminées par un thread (stepFinished), succès
 *   13. cancel() depuis un autre thread pendant une action : Cancelled
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/planning/HtnPlanBehaviour.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::planning;
using namespace std::chrono_literals;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}
static std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }

static std::string data(const std::string& f) { return std::string(GAGENT_TEST_DATA) + "/hddl/" + f; }

// -- Monde simulé -----------------------------------------------------------------

struct World {
    std::set<std::string> facts;

    static World start()
    {
        return World{{"(robot-at hall)", "(parcel-at box1 kitchen)", "(parcel-at box2 lab)"}};
    }
    bool has(const std::string& f) const { return facts.count(f) > 0; }
    void move(const std::string& from, const std::string& to) { facts.erase(from); facts.insert(to); }

    void apply(const HtnPlan::Action& a)
    {
        const auto& x = a.arguments;
        if (a.name == "move")   move("(robot-at " + x[0] + ")", "(robot-at " + x[1] + ")");
        if (a.name == "load")   move("(parcel-at " + x[0] + " " + x[1] + ")", "(carrying " + x[0] + ")");
        if (a.name == "unload") move("(carrying " + x[0] + ")", "(parcel-at " + x[0] + " " + x[1] + ")");
    }
    bool delivered() const { return has("(parcel-at box1 office)") && has("(parcel-at box2 kitchen)"); }
};

// -- Le robot ---------------------------------------------------------------------

class Robot : public HtnPlanBehaviour {
public:
    using Exec = std::function<StepStatus(Robot&, const HtnPlan::Action&)>;

    Robot(Agent* a, std::shared_ptr<const HtnPlanner> htn, World& w, PlannerOptions o, Exec exec = {},
          bool restart = false)
        : HtnPlanBehaviour(a, std::move(htn), {}, std::move(o)), world(w), exec_(std::move(exec)) {
        restartIfStuck(restart);
    }

    World&                   world;
    std::vector<std::string> done_actions;
    int                      plans = 0;
    std::int64_t             ended_at = -1;
    PlanOutcome              end = PlanOutcome::Running;
    std::string              reason;
    std::string              pending;      // action en cours (Pending)

    /** L'action réussit : effet sur le monde. */
    StepStatus perform(const HtnPlan::Action& a)
    {
        world.apply(a);
        done_actions.push_back(a.text());
        return StepStatus::Done;
    }

protected:
    std::vector<std::string> observe() override
    {
        return {world.facts.begin(), world.facts.end()};
    }
    StepStatus execute(const HtnPlan::Action& a) override
    {
        return exec_ ? exec_(*this, a) : perform(a);
    }
    std::function<PlanAttempt()> makePlanJob(bool replanning) override
    {
        ++plans;
        return HtnPlanBehaviour::makePlanJob(replanning);
    }
    void onPlanEnd(PlanOutcome o, const std::string& r) override
    {
        end = o; reason = r; ended_at = ms(now());
    }

private:
    Exec exec_;
};

class FnAgent : public Agent {
public:
    using Factory = std::function<Behaviour*(Agent*)>;
    FnAgent(std::string name, std::vector<Factory> f) : factories_(std::move(f)) {
        setAgentName(name);
        setTransport(std::make_shared<MockTransport>(std::make_shared<MockBus>()));
    }
    void setup() override { for (auto& f : factories_) addBehaviour(f(this)); }
private:
    std::vector<Factory> factories_;
};

/** Behaviour écrit par une lambda (actionneur, perturbateur). */
class Lambda : public Behaviour {
public:
    using Fn = std::function<void(Lambda&)>;
    Lambda(Agent* a, Fn fn) : Behaviour(a), fn_(std::move(fn)) {}
    void action() override { fn_(*this); }
    bool done() override { return done_; }
    void finish() { done_ = true; }
    using Behaviour::block;
private:
    Fn fn_;
    bool done_ = false;
};

static PlannerOptions opts(PlanningMode mode = PlanningMode::Offline,
                           ReplanPolicy replan = ReplanPolicy::OnDeviation)
{
    PlannerOptions o;
    o.mode = mode;
    o.replan = replan;
    o.sim_plan_duration = laws::constant(100ms);
    o.label = "delivery";
    return o;
}

/** Lance le robot (et d'éventuels behaviours de plus) en simulation. */
static void run(Robot*& robot, std::function<Robot*(Agent*)> make,
                std::vector<FnAgent::Factory> others = {}, std::int64_t until_ms = 10'000)
{
    std::vector<FnAgent::Factory> f{[&](Agent* a) { robot = make(a); return robot; }};
    for (auto& o : others) f.push_back(o);
    FnAgent agent("robot", f);
    SimExecutor sim(SimExecutor::Options{3});
    sim.add(agent);
    sim.runUntil(time::fromMicros(until_ms * 1000));
}

static bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

int main()
{
    auto htn = std::shared_ptr<const HtnPlanner>(
        HtnPlanner::fromFiles(data("delivery-domain.hddl"), data("delivery-problem.hddl")));

    std::cout << "\n--- 1. Nominal (Offline) ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        run(r, [&](Agent* a) { return new Robot(a, htn, w, opts()); });
        check(r->end == PlanOutcome::Succeeded && r->outcome() == PlanOutcome::Succeeded,
              "plan exécuté : succès");
        check(w.delivered(), "le monde : box1 au bureau, box2 dans la cuisine");
        check(r->plans == 1 && r->replans() == 0, "un seul calcul, aucune replanification");
        check(r->done_actions.size() == r->plan().actions.size() && r->executed() == r->done_actions.size(),
              "toutes les actions du plan exécutées (" + std::to_string(r->done_actions.size()) + ")");
        check(r->ended_at == 100, "plan calculé en 100 ms (temps virtuel), actions instantanées : fin à 100 ms");
        check(r->exitValue() == 0, "exitValue() = 0 (succès)");
    }

    std::cout << "\n--- 2. Surprise : box2 livrée par quelqu'un d'autre ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        auto exec = [](Robot& self, const HtnPlan::Action& a) {
            StepStatus s = self.perform(a);
            if (a.text() == "(unload box1 office)")
                self.world.move("(parcel-at box2 lab)", "(parcel-at box2 kitchen)");
            return s;
        };
        run(r, [&](Agent* a) { return new Robot(a, htn, w, opts(), exec); });
        check(r->end == PlanOutcome::Succeeded && w.delivered(), "succès malgré la surprise");
        check(r->replans() == 1 && r->plans == 2, "une replanification");
        check(!r->done_actions.empty() && r->done_actions.back() == "(unload box1 office)",
              "le robot s'arrête après box1 : plus rien à faire pour box2");
        check(r->plan().actions.empty() && r->plan().roots.size() == 1 &&
                  r->plan().decompositions.size() == 1 &&
                  r->plan().decompositions[0].method == "m-delivered",
              "nouveau plan : (deliver box2 kitchen) décomposée par m-delivered (hiérarchie gardée)");
        check(r->ended_at == 200, "fin à 200 ms (deux calculs de 100 ms)");
    }

    std::cout << "\n--- 3. Surprise avec ReplanPolicy::Never ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        auto exec = [](Robot& self, const HtnPlan::Action& a) {
            StepStatus s = self.perform(a);
            if (a.text() == "(unload box1 office)")
                self.world.move("(parcel-at box2 lab)", "(parcel-at box2 kitchen)");
            return s;
        };
        run(r, [&](Agent* a) {
            return new Robot(a, htn, w, opts(PlanningMode::Offline, ReplanPolicy::Never), exec); });
        check(r->end == PlanOutcome::Failed && contains(r->reason, "diffère"),
              "échec : le monde diffère de l'état attendu (" + r->reason + ")");
        check(r->replans() == 0 && r->exitValue() == 1, "aucune replanification ; exitValue() = 1");
    }

    std::cout << "\n--- 4. Action ratée (porte coincée une fois) ---\n";
    {
        for (ReplanPolicy pol : {ReplanPolicy::OnFailure, ReplanPolicy::Never}) {
            World w = World::start();
            Robot* r = nullptr;
            int jams = 0;
            auto exec = [&jams](Robot& self, const HtnPlan::Action& a) {
                if (a.text() == "(move hall kitchen)" && jams++ == 0) return StepStatus::Failed;
                return self.perform(a);
            };
            run(r, [&](Agent* a) { return new Robot(a, htn, w, opts(PlanningMode::Offline, pol), exec); });
            if (pol == ReplanPolicy::OnFailure) {
                check(r->end == PlanOutcome::Succeeded && w.delivered() && r->replans() == 1,
                      "OnFailure : replanification, puis succès");
                check(!r->done_actions.empty() && r->done_actions.front() == "(move hall kitchen)",
                      "le nouveau plan retente (move hall kitchen)");
            } else {
                check(r->end == PlanOutcome::Failed && contains(r->reason, "(move hall kitchen)"),
                      "Never : échec (" + r->reason + ")");
            }
        }
    }

    std::cout << "\n--- 5. Actions qui durent (Pending, 50 ms) ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        std::vector<std::int64_t> finished_at;
        HtnPlan::Action current;
        bool busy = false;
        auto exec = [&](Robot&, const HtnPlan::Action& a) {
            current = a;
            busy = true;
            return StepStatus::Pending;
        };
        // L'actionneur : termine l'action en cours 50 ms après son début.
        auto actuator = [&](Agent* ag) {
            return new Lambda(ag, [&](Lambda& b) {
                if (r && r->done()) { b.finish(); return; }
                if (busy) {
                    busy = false;
                    r->perform(current);
                    finished_at.push_back(ms(b.now()));
                    r->stepFinished(true);
                }
                b.block(50ms);
            });
        };
        run(r, [&](Agent* a) { return new Robot(a, htn, w, opts(), exec); }, {actuator});
        const std::int64_t n = static_cast<std::int64_t>(r->done_actions.size());
        check(r->end == PlanOutcome::Succeeded && w.delivered(), "succès avec des actions Pending");
        check(n > 0 && r->ended_at == 100 + n * 50,
              "fin à 100 + " + std::to_string(n) + " x 50 ms = " + std::to_string(r->ended_at) + " ms");
    }

    std::cout << "\n--- 6. Online : un calcul avant chaque action ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        run(r, [&](Agent* a) { return new Robot(a, htn, w, opts(PlanningMode::Online)); });
        const int n = static_cast<int>(r->done_actions.size());
        check(r->end == PlanOutcome::Succeeded && w.delivered(), "Online : succès");
        check(r->plans == n && r->replans() == 0,
              "Online : " + std::to_string(r->plans) + " calculs pour " + std::to_string(n) +
                  " actions, sans compter comme replanifications");
        check(r->ended_at == 100 * n, "Online : fin à n x 100 ms");
    }

    std::cout << "\n--- 7. Annulation pendant le calcul ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        PlannerOptions o = opts();
        o.sim_plan_duration = laws::constant(500ms);
        auto canceller = [&](Agent* ag) {
            return new Lambda(ag, [&](Lambda& b) {
                if (ms(b.now()) < 100) { b.block(100ms); return; }
                r->cancel();
                b.finish();
            });
        };
        run(r, [&](Agent* a) { return new Robot(a, htn, w, o); }, {canceller});
        check(r->end == PlanOutcome::Cancelled && r->ended_at == 100,
              "Cancelled à 100 ms, sans attendre la fin du calcul (500 ms)");
        check(r->done_actions.empty() && r->exitValue() == 2, "aucune action ; exitValue() = 2");
    }

    std::cout << "\n--- 8. Tâches déjà faites ---\n";
    {
        World w{{"(robot-at hall)", "(parcel-at box1 office)", "(parcel-at box2 kitchen)"}};
        Robot* r = nullptr;
        run(r, [&](Agent* a) { return new Robot(a, htn, w, opts()); });
        check(r->end == PlanOutcome::Succeeded && r->done_actions.empty() && r->plan().actions.empty(),
              "plan vide (m-delivered deux fois), succès sans action");
    }

    std::cout << "\n--- 9. But impossible ---\n";
    {
        World w{{"(robot-at hall)", "(parcel-at box2 lab)"}};   // box1 a disparu
        Robot* r = nullptr;
        run(r, [&](Agent* a) { return new Robot(a, htn, w, opts()); });
        check(r->end == PlanOutcome::Failed && contains(r->reason, "unsolvable"),
              "échec : " + r->reason);
    }

    std::cout << "\n--- 10. Robot ramené dans le hall une fois (restartIfStuck) ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        bool pushed = false;
        auto exec = [&pushed](Robot& self, const HtnPlan::Action& a) {
            StepStatus s = self.perform(a);
            if (a.text() == "(move hall kitchen)" && !pushed) {
                pushed = true;
                self.world.move("(robot-at kitchen)", "(robot-at hall)");
            }
            return s;
        };
        run(r, [&](Agent* a) { return new Robot(a, htn, w, opts(), exec, true); });
        check(r->end == PlanOutcome::Succeeded && w.delivered() && r->replans() == 1,
              "réparation impossible (m-deliver commencée), tâches de départ replanifiées : succès");
    }

    std::cout << "\n--- 11. Perturbation à chaque pas ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        PlannerOptions o = opts();
        o.max_replans = 3;
        // Le robot est ramené dans le hall chaque fois qu'il entre dans la cuisine.
        auto exec = [](Robot& self, const HtnPlan::Action& a) {
            StepStatus s = self.perform(a);
            if (a.text() == "(move hall kitchen)") self.world.move("(robot-at kitchen)", "(robot-at hall)");
            return s;
        };
        run(r, [&](Agent* a) { return new Robot(a, htn, w, o, exec, true); });
        check(r->end == PlanOutcome::Failed && r->replans() == 3 && contains(r->reason, "replanifications"),
              "échec après 3 replanifications (" + r->reason + ")");
    }

    std::cout << "\n--- 12. Temps réel : actions terminées par un thread ---\n";
    {
        World w = World::start();
        std::vector<std::thread> workers;
        Robot* r = nullptr;
        auto exec = [&workers](Robot& self, const HtnPlan::Action& a) {
            workers.emplace_back([&self, a] {
                std::this_thread::sleep_for(2ms);
                self.perform(a);          // l'agent n'observe qu'après stepFinished
                self.stepFinished(true);
            });
            return StepStatus::Pending;
        };
        PlannerOptions o = opts();
        o.sim_plan_duration.reset();
        FnAgent agent("robot-rt", {[&](Agent* a) { r = new Robot(a, htn, w, o, exec); return r; }});
        RealExecutor ex;
        ex.add(agent);
        agent.setup();
        std::thread th([&] { ex.run(); });
        th.join();
        for (auto& t : workers) t.join();
        check(r->end == PlanOutcome::Succeeded && w.delivered(),
              "succès en temps réel (" + std::to_string(r->done_actions.size()) + " actions par des threads)");
    }

    std::cout << "\n--- 13. Temps réel : cancel() depuis un autre thread ---\n";
    {
        World w = World::start();
        Robot* r = nullptr;
        std::atomic<int> started{0};
        auto exec = [&started](Robot&, const HtnPlan::Action&) {
            ++started;
            return StepStatus::Pending;        // l'action ne finit jamais
        };
        PlannerOptions o = opts();
        o.sim_plan_duration.reset();
        FnAgent agent("robot-rt2", {[&](Agent* a) { r = new Robot(a, htn, w, o, exec); return r; }});
        RealExecutor ex;
        ex.add(agent);
        agent.setup();
        std::thread th([&] { ex.run(); });
        while (started.load() == 0) std::this_thread::sleep_for(1ms);
        std::thread canceller([&] { r->cancel(); });
        canceller.join();
        th.join();
        check(r->end == PlanOutcome::Cancelled && started.load() == 1,
              "Cancelled pendant la première action ; l'exécuteur s'arrête");
    }

    std::cout << "\n" << g_ok << " OK, " << g_fail << " FAIL\n";
    return g_fail == 0 ? 0 : 1;
}
