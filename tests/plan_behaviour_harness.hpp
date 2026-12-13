/*
 * plan_behaviour_harness.hpp - Outils communs aux tests des PlannerBehaviour
 * (test_htn_plan_behaviour, test_classical_plan_behaviour,
 * test_epistemic_plan_behaviour) : vérifications, agent écrit par des
 * fabriques de behaviours, behaviour écrit par une lambda, exécution en
 * temps virtuel.
 */

#ifndef GAGENT_TESTS_PLAN_BEHAVIOUR_HARNESS_HPP_
#define GAGENT_TESTS_PLAN_BEHAVIOUR_HARNESS_HPP_

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/core/PlannerBehaviour.hpp>
#include <gagent/messaging/MockTransport.hpp>

#include <cstdint>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace harness {

using namespace gagent;
using namespace std::chrono_literals;

inline int g_ok = 0, g_fail = 0;

inline void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}

inline int summary()
{
    std::cout << "\n" << g_ok << " OK, " << g_fail << " FAIL\n";
    return g_fail == 0 ? 0 : 1;
}

inline std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }

inline bool contains(const std::string& s, const std::string& part)
{
    return s.find(part) != std::string::npos;
}

/** Un agent dont les behaviours sont créés par des fabriques, dans setup(). */
class FnAgent : public Agent {
public:
    using Factory = std::function<Behaviour*(Agent*)>;
    FnAgent(std::string name, std::vector<Factory> f) : factories_(std::move(f)) {
        setAgentName(name);
        setTransport(std::make_shared<messaging::MockTransport>(std::make_shared<messaging::MockBus>()));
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

/** Options de test : calcul d'un plan simulé en 100 ms. */
inline PlannerOptions opts(PlanningMode mode = PlanningMode::Offline,
                           ReplanPolicy replan = ReplanPolicy::OnDeviation)
{
    PlannerOptions o;
    o.mode = mode;
    o.replan = replan;
    o.sim_plan_duration = laws::constant(100ms);
    o.label = "test";
    return o;
}

/** Crée le behaviour testé (et d'autres) dans un agent, en temps virtuel. */
template <class B>
void simulate(B*& behaviour, std::function<B*(Agent*)> make,
              std::vector<FnAgent::Factory> others = {}, std::int64_t until_ms = 10'000)
{
    std::vector<FnAgent::Factory> f{[&](Agent* a) { behaviour = make(a); return behaviour; }};
    for (auto& o : others) f.push_back(o);
    FnAgent agent("agent", f);
    SimExecutor sim(SimExecutor::Options{3});
    sim.add(agent);
    sim.runUntil(time::fromMicros(until_ms * 1000));
}

/** Annule 'b' à 100 ms (behaviour à ajouter à côté). */
template <class B>
FnAgent::Factory cancelAt100ms(B*& b)
{
    return [&b](Agent* ag) {
        return new Lambda(ag, [&b](Lambda& self) {
            if (ms(self.now()) < 100) { self.block(100ms); return; }
            b->cancel();
            self.finish();
        });
    };
}

} // namespace harness

#endif /* GAGENT_TESTS_PLAN_BEHAVIOUR_HARNESS_HPP_ */
