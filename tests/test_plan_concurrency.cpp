/*
 * test_plan_concurrency.cpp - PlannerBehaviour : étapes simultanées et
 * observation qui dure (sans planificateur externe)
 *
 * Plan en losange : a ; b et c ; d. Chaque étape dure un temps donné et rend
 * vrai le fait de même nom ; but : les quatre faits. Temps virtuel.
 *   1. une à la fois (défaut), puis b et c ensemble
 *   2. ressource commune, limite d'étapes en cours
 *   3. c échoue : b finit, d ne part pas, replanification ; CancelAll ; Never
 *   4. annulation, erreurs d'emploi
 *   5. observation qui dure : attente, annulation, réponse non demandée
 *   6. avec de vrais threads
 */

#include "plan_behaviour_harness.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <thread>

using namespace harness;
using Names = std::vector<std::string>;

/** Termine une étape plus tard. */
struct Later : WakerBehaviour {
    std::function<void()> f;
    Later(Agent* a, unsigned ms_, std::function<void()> g) : WakerBehaviour(a, ms_), f(std::move(g)) {}
    void onWake() override { f(); }
};

struct Diamond : PlannerBehaviour {
    std::map<std::string, unsigned> lasts{{"a", 10}, {"b", 30}, {"c", 20}, {"d", 10}};
    std::set<std::string> world, seen;
    std::map<std::string, int> fails;             // échecs restants, par action
    std::map<std::string, Names> needs;
    std::map<std::string, std::vector<std::string>> order{{"b", {"a"}}, {"c", {"a"}}, {"d", {"b", "c"}}};
    bool with_index = true, capable = true, cancellable = false, threads = false;
    unsigned observe_ms = 0;                      // 0 : tout de suite
    bool never_answer = false;
    std::string log;                              // "a+0 a-10 ..." : départs et fins
    std::string end;
    int observations = 0, ends = 0;
    std::int64_t ended = -1;
    std::vector<std::thread> workers;

    Diamond(Agent* a, PlannerOptions o) : PlannerBehaviour(a, std::move(o)) {}

    void note(const std::string& s) { log += s + std::to_string(ms(now())) + " "; }

    PlannerCapabilities capabilities() const override {
        PlannerCapabilities c; c.concurrent_steps = capable; return c;
    }
    std::function<PlanAttempt()> makePlanJob(bool) override {
        auto w = seen;
        return [w] {
            PlanAttempt p; p.ok = true;
            for (std::string s : {"a", "b", "c", "d"}) if (!w.count(s)) p.steps.push_back(s);
            return p;
        };
    }
    void observeWorld(std::size_t) override {
        ++observations;
        if (auto* f = observedFacts()) { seen = {f->begin(), f->end()}; return; }
        if (never_answer) { observationPending(); return; }
        if (observe_ms == 0) { seen = world; return; }
        observationPending();
        this_agent->addBehaviour(new Later(this_agent, observe_ms, [this] {
            note("vu");
            worldObserved({world.begin(), world.end()});
        }));
    }
    bool deviates(std::size_t n) override { return n != executedSteps().size() || seen != expected(); }
    std::set<std::string> start_;
    void planAdopted(const PlanAttempt&) override { start_ = seen; }
    std::set<std::string> expected() const {
        auto e = start_;
        for (auto i : executedSteps()) e.insert(currentPlan()[i]);
        return e;
    }
    bool goalReached() override { return seen.size() == 4; }
    std::vector<std::size_t> predecessors(std::size_t i) const override {
        std::vector<std::size_t> v;
        auto it = order.find(currentPlan()[i]);
        if (it != order.end())
            for (std::size_t k = 0; k < currentPlan().size(); ++k)
                if (std::count(it->second.begin(), it->second.end(), currentPlan()[k])) v.push_back(k);
        return v;
    }
    Names resources(const std::string& a) const override {
        auto it = needs.find(a); return it == needs.end() ? Names{} : it->second;
    }
    StepStatus executeStep(const std::string& a) override {
        const std::size_t i = currentStep();
        if (threads) {
            workers.emplace_back([this, i] { std::this_thread::sleep_for(5ms); stepFinished(i, true); });
            world.insert(a);
            return StepStatus::Pending;
        }
        note(a + "+");
        this_agent->addBehaviour(new Later(this_agent, lasts[a], [this, a, i] { finish(a, i); }));
        return StepStatus::Pending;
    }
    void finish(const std::string& a, std::size_t i) {
        const auto run = runningSteps();
        if (outcome() != PlanOutcome::Running || !std::count(run.begin(), run.end(), i) ||
            currentPlan()[i] != a) return;   // déjà arrêtée
        const bool ok = fails[a]-- <= 0;
        note(a + (ok ? "-" : "!"));
        if (ok) world.insert(a);
        with_index ? stepFinished(i, ok) : stepFinished(ok);
    }
    void cancelStep(std::size_t i) override {
        note("stop:" + currentPlan()[i] + "@");
        if (cancellable) stepFinished(i, false);
    }
    void onPlanEnd(PlanOutcome, const std::string& r) override {
        ended = ms(now());
        ++ends;
        end = std::to_string(exitValue()) + (r.empty() ? "" : " " + r);
    }
};

static PlannerOptions conc(unsigned n, ReplanPolicy r = ReplanPolicy::OnDeviation)
{
    PlannerOptions o;
    o.max_concurrent = n;
    o.replan = r;
    return o;
}

static void same(const std::string& got, const std::string& want, const std::string& label)
{
    check(got == want, label + (got == want ? "" : " : obtenu '" + got + "', attendu '" + want + "'"));
}

/** Lance un losange réglé par 'set' ; rend "journal| issue". */
static std::string run(PlannerOptions o, std::function<void(Diamond&)> set = {},
                       std::function<void(Diamond&)> after = {}, std::vector<FnAgent::Factory> others = {})
{
    Diamond* d = nullptr;
    std::string out;
    FnAgent agent("agent", [&] {
        std::vector<FnAgent::Factory> f{[&](Agent* a) {
            d = new Diamond(a, o);
            if (set) set(*d);
            return d;
        }};
        f.insert(f.end(), others.begin(), others.end());
        if (after) f.push_back([&](Agent* a) { return new Later(a, 15, [&] { after(*d); }); });
        return f;
    }());
    SimExecutor sim(SimExecutor::Options{3});
    sim.add(agent);
    sim.runUntil(time::fromMicros(2'000'000));
    out = d->log + "| " + d->end;
    return out;
}

int main()
{
    std::cout << "\n--- 1. Losange ---\n";
    same(run(conc(1)), "a+0 a-10 b+10 b-40 c+40 c-60 d+60 d-70 | 0", "une étape à la fois (défaut)");
    same(run(conc(4)), "a+0 a-10 b+10 c+10 c-30 b-40 d+40 d-50 | 0", "b et c ensemble, d après les deux");
    {
        int obs = 0;
        auto o = conc(4);
        o.label = "x";
        Diamond* d = nullptr;
        simulate<Diamond>(d, [&](Agent* a) { return new Diamond(a, o); });
        obs = d->observations;
        check(obs == 4 && d->executed() == 4 && d->runningSteps().empty(),
              "monde observé au repos seulement : départ, a, b et c, d");
    }
    auto online = conc(4);
    online.mode = PlanningMode::Online;
    same(run(online), "a+0 a-10 b+10 b-40 c+40 c-60 d+60 d-70 | 0", "Online : une étape par plan");

    std::cout << "\n--- 2. Ressources, limite ---\n";
    same(run(conc(4), [](Diamond& d) { d.needs = {{"b", {"bras"}}, {"c", {"bras", "pince"}}}; }),
         "a+0 a-10 b+10 b-40 c+40 c-60 d+60 d-70 | 0", "ressource commune : b et c ne se chevauchent plus");
    auto free_order = [](Diamond& d) { d.order.clear(); d.lasts["c"] = 50; };
    same(run(conc(2), free_order), "a+0 b+0 a-10 c+10 b-30 d+30 d-40 c-60 | 0",
         "sans ordre, deux à la fois");

    std::cout << "\n--- 3. Échec d'une étape ---\n";
    auto c_fails = [](Diamond& d) { d.fails["c"] = 1; };
    same(run(conc(4), c_fails), "a+0 a-10 b+10 c+10 c!30 b-40 c+40 c-60 d+60 d-70 | 0",
         "c échoue : b finit, d ne part pas, seul le reste est replanifié");
    auto all = conc(4);
    all.sibling = PlannerOptions::OnSiblingFailure::CancelAll;
    same(run(all, [](Diamond& d) { d.fails["c"] = 1; d.cancellable = true; }),
         "a+0 a-10 b+10 c+10 c!30 stop:b@30 b+30 c+30 c-50 b-60 d+60 d-70 | 0", "CancelAll : b arrêtée, puis refaite");
    same(run(all, c_fails), "a+0 a-10 b+10 c+10 c!30 stop:b@30 b-40 c+40 c-60 d+60 d-70 | 0",
         "CancelAll sans effet : b finit quand même, et compte");
    same(run(conc(4, ReplanPolicy::Never), c_fails), "a+0 a-10 b+10 c+10 c!30 b-40 | 1 étape 2 (c) échouée",
         "Never : échec, après la fin de b");

    std::cout << "\n--- 4. Annulation, erreurs d'emploi ---\n";
    same(run(conc(4), {}, [](Diamond& d) { d.cancel(); }),
         "a+0 a-10 b+10 c+10 stop:b@15 stop:c@15 | 2 cancel", "cancel() : arrêt demandé aux étapes en cours");
    same(run(conc(4), [](Diamond& d) { d.with_index = false; }),
         "a+0 a-10 b+10 c+10 c-30 stop:b@30 stop:c@30 | 1 stepFinished(ok) sans indice alors que plusieurs "
         "étapes sont en cours", "stepFinished(ok) ambigu : refusé, pas deviné");
    same(run(conc(1), [](Diamond& d) { d.with_index = false; }),
         "a+0 a-10 b+10 b-40 c+40 c-60 d+60 d-70 | 0", "stepFinished(ok) : toujours valable pour une seule étape");
    same(run(conc(2), [](Diamond& d) { d.capable = false; }),
         "| 1 étapes simultanées non prises en charge par ce planificateur", "planificateur qui ne sait pas faire");
    same(run(conc(2), [](Diamond& d) { d.order["a"] = {"d"}; }),
         "| 1 aucune étape ne peut partir : ordre du plan impossible", "ordre circulaire");
    same(run(conc(4), {}, [](Diamond& d) { d.stepFinished(0, false); d.stepFinished(3, true); d.stepFinished(99, true); }),
         "a+0 a-10 b+10 c+10 c-30 b-40 d+40 d-50 | 0", "fin d'une étape qui n'est pas en cours : ignorée");

    {
        // État d'un FSMBehaviour arrêté par son échéance, pendant b et c.
        Diamond* d = nullptr;
        bool fallback = false;
        FnAgent agent("agent", {[&](Agent* a) {
            auto* f = new FSMBehaviour(a);
            d = new Diamond(a, conc(4));
            f->registerFirstState(d, "plan");
            f->registerLastState(new Lambda(a, [&](Lambda& l) { fallback = true; l.finish(); }), "repli");
            f->registerTimeout("plan", 15ms, "repli");
            return f;
        }});
        SimExecutor sim(SimExecutor::Options{3});
        sim.add(agent);
        sim.runUntil(time::fromMicros(2'000'000));
        same(d->log + "| " + d->end, "a+0 a-10 b+10 c+10 stop:b@15 stop:c@15 | 2 arrêté avant la fin",
             "arrêté par un composite : arrêt demandé aux étapes en cours, plan annulé");
        check(fallback && d->ends == 1 && d->ended == 15, "onPlanEnd() appelé une seule fois, à l'arrêt");
    }
    {
        // Le même, fini avant l'échéance : rien de plus à sa sortie de l'état.
        Diamond* d = nullptr;
        FnAgent agent("agent", {[&](Agent* a) {
            auto* f = new FSMBehaviour(a);
            d = new Diamond(a, conc(4));
            f->registerFirstState(d, "plan");
            f->registerTimeout("plan", 500ms, "repli");
            return f;
        }});
        SimExecutor sim(SimExecutor::Options{3});
        sim.add(agent);
        sim.runUntil(time::fromMicros(2'000'000));
        check(d->end == "0" && d->ends == 1, "plan fini avant l'arrêt : onPlanEnd() une seule fois");
    }

    std::cout << "\n--- 5. Observation qui dure ---\n";
    auto slow = [](Diamond& d) { d.observe_ms = 5; };
    same(run(conc(4), slow), "vu5 a+5 a-15 vu20 b+20 c+20 c-40 b-50 vu55 d+55 d-65 vu70 | 0",
         "le plan attend chaque réponse, puis continue");
    auto mute = [](Diamond& d) { d.never_answer = true; };
    same(run(conc(1), mute, [](Diamond& d) { d.cancel(); }), "| 2 cancel", "annulation pendant l'attente");
    same(run(conc(1), [](Diamond& d) { d.observe_ms = 5; d.fails["a"] = 1; }),
         "vu5 a+5 a!15 vu20 a+20 a-30 vu35 b+35 b-65 vu70 c+70 c-90 vu95 d+95 d-105 vu110 | 0",
         "après une étape ratée aussi");
    same(run(conc(1), {}, [](Diamond& d) { d.worldObserved({"faux"}); }),
         "a+0 a-10 b+10 b-40 c+40 c-60 d+60 d-70 | 0", "réponse que personne n'attend : ignorée");

    std::cout << "\n--- 6. Vrais threads ---\n";
    {
        int good = 0;
        for (int k = 0; k < 20; ++k) {
            Diamond* d = nullptr;
            FnAgent agent("agent", {[&](Agent* a) { d = new Diamond(a, conc(4)); d->threads = true; return d; },
                                    [&](Agent* a) { return new Lambda(a, [&](Lambda& l) {
                                        if (d->done()) { l.finish(); l.this_agent->doDelete(); } else l.block(1ms); }); }});
            RealExecutor ex;
            ex.add(agent);
            agent.setup();
            ex.run();
            for (auto& t : d->workers) t.join();
            good += d->end == "0" && d->executed() == 4;
        }
        check(good == 20, "étapes finies depuis d'autres threads : " + std::to_string(good) + "/20 plans réussis");
    }
    return summary();
}
