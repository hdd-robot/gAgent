/*
 * test_fsm_timeout.cpp - Échéances des états d'un FSMBehaviour
 *
 * En temps virtuel : instants exacts. Puis en threads réels : un état qui a
 * son propre thread est arrêté sans bloquer l'agent.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

using namespace gagent;
using namespace std::chrono_literals;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}
static void same(const std::string& got, const std::string& want, const std::string& label)
{
    check(got == want, label);
    if (got != want) std::cout << "    attendu '" << want << "'\n    obtenu  '" << got << "'\n";
}

struct Node : Agent {
    std::function<void(Agent*)> s;
    Node(const std::string& name, std::function<void(Agent*)> f) : s(std::move(f)) { setAgentName(name); }
    void setup() override { s(this); }
};

struct Log {
    std::string text;
    void add(const std::string& e) {
        text += e + "@" + std::to_string(time::toMicros(time::currentClock().now()) / 1000) + " ";
    }
};

/** Finit après <work> ms (jamais si négatif) ; se réveille toutes les <poll> ms si > 0. */
struct Step : Behaviour {
    Log& log; std::string n; int work, poll; time::TimePoint end{}; bool over = false;
    Step(Agent* a, Log& l, std::string name, int w, int p = 0)
        : Behaviour(a), log(l), n(std::move(name)), work(w), poll(p) {}
    void onStart() override { over = false; end = now() + std::chrono::milliseconds(work); log.add("+" + n); }
    void action() override {
        if (work >= 0 && now() >= end) { over = true; return; }
        if (poll > 0)       block(std::chrono::milliseconds(poll));
        else if (work >= 0) blockUntil(end);
        else                block();
    }
    bool done() override { return over; }
    void onEnd() override { log.add("-" + n); }
};

static std::string run(const std::function<Behaviour*(Agent*, Log&)>& make, int until_ms = 10'000)
{
    Log log;
    Node n("n", [&](Agent* a) { a->addBehaviour(make(a, log)); });
    SimExecutor sim(SimExecutor::Options{});
    sim.add(n);
    sim.runUntil(time::fromMicros(std::int64_t(until_ms) * 1000));
    return log.text;
}

static std::string simple(int work, int poll = 0)
{
    return run([=](Agent* a, Log& l) -> Behaviour* {
        auto* f = new FSMBehaviour(a);
        f->registerFirstState(new Step(a, l, "A", work, poll), "A");
        f->registerLastState(new Step(a, l, "ok", 0), "ok");
        f->registerLastState(new Step(a, l, "repli", 0), "repli");
        f->registerDefaultTransition("A", "ok");
        f->registerTimeout("A", 500ms, "repli");
        return f;
    });
}

static void test_virtual()
{
    std::cout << "\n--- 1. Un état et son échéance (500 ms) ---\n";
    same(simple(-1),      "+A@0 -A@500 +repli@500 -repli@500 ", "ne finit pas : repli à l'instant prévu");
    same(simple(200),     "+A@0 -A@200 +ok@200 -ok@200 ", "finit avant : transition normale");
    same(simple(500),     "+A@0 -A@500 +ok@500 -ok@500 ", "finit à l'instant même : transition normale");
    same(simple(-1, 120), "+A@0 -A@500 +repli@500 -repli@500 ", "réveils réguliers : l'échéance ne glisse pas");

    std::cout << "\n--- 2. Retours et compositions ---\n";
    same(run([](Agent* a, Log& l) -> Behaviour* {
             auto* f = new FSMBehaviour(a);
             f->registerFirstState(new Step(a, l, "A", 300), "A");
             f->registerState(new Step(a, l, "B", -1), "B");
             f->registerDefaultTransition("A", "B");
             f->registerTimeout("A", 400ms, "B");
             f->registerTimeout("B", 100ms, "A");
             return f;
         }, 750),
         "+A@0 -A@300 +B@300 -B@400 +A@400 -A@700 +B@700 ", "l'échéance repart à chaque entrée");
    same(run([](Agent* a, Log& l) -> Behaviour* {
             auto* inner = new FSMBehaviour(a);
             inner->registerFirstState(new Step(a, l, "i", -1), "i");
             auto* seq = new SequentialBehaviour(a);
             seq->addSubBehaviour(new Step(a, l, "s1", 100));
             seq->addSubBehaviour(inner);
             auto* f = new FSMBehaviour(a);
             f->registerFirstState(seq, "A");
             f->registerLastState(new Step(a, l, "repli", 0), "repli");
             f->registerTimeout("A", 250ms, "repli");
             return f;
         }),
         "+s1@0 -s1@100 +i@100 -i@250 +repli@250 -repli@250 ",
         "état composé : ce qui tourne à l'intérieur est terminé aussi");
    same(run([](Agent* a, Log& l) -> Behaviour* {
             auto* f = new FSMBehaviour(a);
             f->registerFirstState(new Step(a, l, "A", -1), "A");
             f->registerTimeout("A", 250ms, "inconnu");
             auto* seq = new SequentialBehaviour(a);
             seq->addSubBehaviour(f);
             seq->addSubBehaviour(new Step(a, l, "suite", 0));
             return seq;
         }),
         "+A@0 -A@250 +suite@250 -suite@250 ", "état suivant inconnu : l'automate finit");

    same(run([](Agent* a, Log& l) -> Behaviour* {
             auto* seq = new SequentialBehaviour(a);
             seq->addSubBehaviour(new FSMBehaviour(a));
             seq->addSubBehaviour(new Step(a, l, "suite", 0));
             return seq;
         }),
         "+suite@0 -suite@0 ", "automate sans état : finit tout de suite");

    bool thrown = false;
    try { FSMBehaviour f; f.registerTimeout("A", 0ms, "B"); }
    catch (const std::invalid_argument&) { thrown = true; }
    check(thrown, "échéance nulle refusée");
}

static void test_thread()
{
    std::cout << "\n--- 3. État dans son propre thread ---\n";
    struct Endless : Behaviour {
        std::atomic<int>& ended;
        Endless(Agent* a, std::atomic<int>& e) : Behaviour(a), ended(e) {}
        void action() override { std::this_thread::sleep_for(5ms); }
        bool done() override { return false; }
        void onEnd() override { ++ended; }
    };
    struct Last : OneShotBehaviour {
        std::atomic<int>& r;
        Last(Agent* a, std::atomic<int>& x) : OneShotBehaviour(a), r(x) {}
        void action() override { ++r; }
    };
    std::atomic<int> ended{0}, reached{0};
    std::atomic<bool> stopped{false};
    Node n("t", [&](Agent* a) {
        auto* f = new FSMBehaviour(a);
        f->registerFirstState(new ThreadedBehaviour(new Endless(a, ended)), "A");
        f->registerLastState(new Last(a, reached), "repli");
        f->registerTimeout("A", 100ms, "repli");
        a->addBehaviour(f);
    });
    n.setTransport(std::make_shared<messaging::MockTransport>(std::make_shared<messaging::MockBus>()));
    RealExecutor ex;
    ex.add(n);
    n.setup();
    const auto t0 = std::chrono::steady_clock::now();
    std::thread loop([&] { ex.run(); stopped = true; });
    while (!stopped && std::chrono::steady_clock::now() - t0 < 10s) std::this_thread::sleep_for(5ms);
    check(stopped, "l'agent n'attend pas sans fin");
    if (!stopped) { std::cout << std::flush; std::_Exit(1); }
    loop.join();
    check(ended == 1 && reached == 1, "thread arrêté, état de repli atteint");

    // A (thread, 100 ms) -> B -> A -> B -> fin : la seconde entrée dans A travaille aussi.
    struct Work : Behaviour {
        std::atomic<int>& starts; std::atomic<int>& second;
        Work(Agent* a, std::atomic<int>& s, std::atomic<int>& w) : Behaviour(a), starts(s), second(w) {}
        void onStart() override { ++starts; }
        void action() override { if (starts >= 2) ++second; std::this_thread::sleep_for(5ms); }
        bool done() override { return false; }
    };
    struct Back : OneShotBehaviour {
        int n = 0;
        explicit Back(Agent* a) : OneShotBehaviour(a) {}
        void action() override { ++n; }
        int exitValue() override { return n; }
    };
    std::atomic<int> starts{0}, second{0}, end{0};
    std::atomic<bool> stopped2{false};
    Node n2("t2", [&](Agent* a) {
        auto* f = new FSMBehaviour(a);
        f->registerFirstState(new ThreadedBehaviour(new Work(a, starts, second)), "A");
        f->registerState(new Back(a), "B");
        f->registerLastState(new Last(a, end), "fin");
        f->registerTimeout("A", 100ms, "B");
        f->registerDefaultTransition("B", "A");
        f->registerTransition("B", "fin", 2);
        a->addBehaviour(f);
    });
    n2.setTransport(std::make_shared<messaging::MockTransport>(std::make_shared<messaging::MockBus>()));
    RealExecutor ex2;
    ex2.add(n2);
    n2.setup();
    const auto t1 = std::chrono::steady_clock::now();
    std::thread loop2([&] { ex2.run(); stopped2 = true; });
    while (!stopped2 && std::chrono::steady_clock::now() - t1 < 10s) std::this_thread::sleep_for(5ms);
    if (!stopped2) { check(false, "l'agent n'attend pas sans fin"); std::cout << std::flush; std::_Exit(1); }
    loop2.join();
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t1).count();
    check(starts == 2 && second > 0 && end == 1 && took >= 190,
          "état repris : son thread repart et travaille (" + std::to_string(second.load()) + " tours)");
}

int main()
{
    std::cout << "=== test_fsm_timeout ===\n";
    test_virtual();
    test_thread();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
