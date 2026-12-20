/*
 * test_executor.cpp - Behaviours coopératifs et exécuteurs (étape E1)
 *
 *  Temps virtuel (SimExecutor, MockTransport) :
 *    1. block(d) / blockUntil(t) : réveil à l'instant exact
 *    2. un message réveille un behaviour bloqué, au même instant
 *    3. WakerBehaviour : onWake() à t = délai, une seule fois
 *    4. TickerBehaviour : ticks à k x période, sans dérive
 *    5. runAsync : résultat livré à t + delta ; l'agent répond entre-temps
 *    6. ThreadedBehaviour refusé en simulation
 *  Temps réel (RealExecutor dans ce processus, MockTransport) :
 *    7. réactivité : une REQUEST est servie pendant un runAsync de 500 ms
 *    8. compatibilité : un ancien behaviour bloquant (transport().receive
 *       avec délai) dans un ThreadedBehaviour, à côté d'un Ticker
 *  Processus d'agent (fork, ZeroMQ) :
 *    9. 4 behaviours coopératifs -> 3 threads gAgent (agent, lecteur,
 *       signaux), hors threads internes de ZeroMQ
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/AgentCore.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/AclMQ.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/Request.hpp>

#include <atomic>
#include <chrono>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <thread>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::protocols;
using namespace std::chrono_literals;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}
static std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }

class FnAgent : public Agent {
public:
    using Factory = std::function<Behaviour*(Agent*)>;
    FnAgent(std::string name, std::shared_ptr<ITransport> t, std::vector<Factory> f)
        : factories_(std::move(f)) {
        setAgentName(name);
        if (t) setTransport(std::move(t));
    }
    void setup() override { for (auto& f : factories_) addBehaviour(f(this)); }
private:
    std::vector<Factory> factories_;
};

/** Behaviour écrit par une lambda : action(self) ; done() piloté par self.finish(). */
class Lambda : public Behaviour {
public:
    using Fn = std::function<void(Lambda&)>;
    Lambda(Agent* ag, Fn fn, std::string queue = "") : Behaviour(ag), fn_(std::move(fn)) {
        if (!queue.empty()) listen(queue);
    }
    void action() override { fn_(*this); }
    bool done() override { return done_; }
    void finish() { done_ = true; }
    using Behaviour::block;
    using Behaviour::blockUntil;
    using Behaviour::receive;
    using Behaviour::claim;
    using Behaviour::now;
    using Behaviour::runAsync;
    using Behaviour::send;
    int step = 0;
private:
    Fn   fn_;
    bool done_ = false;
};

// -- 1-6 : temps virtuel ------------------------------------------------------

static void test_virtual()
{
    std::cout << "\n--- Temps virtuel (SimExecutor) ---\n";
    auto bus = std::make_shared<MockBus>();
    auto T   = [&] { return std::make_shared<MockTransport>(bus); };

    std::vector<std::int64_t> wakes;        // 1
    std::int64_t msg_wake_at = -1;          // 2
    std::vector<std::int64_t> waker_at;     // 3
    std::vector<std::int64_t> ticks;        // 4
    std::int64_t async_done_at = -1;        // 5
    int async_value = 0;
    std::int64_t replied_at = -1;

    struct Waker250 : WakerBehaviour {
        std::vector<std::int64_t>& out;
        Waker250(Agent* a, std::vector<std::int64_t>& o) : WakerBehaviour(a, 250), out(o) {}
        void onWake() override { out.push_back(ms(now())); }
    };
    struct Ticker100 : TickerBehaviour {
        std::vector<std::int64_t>& out;
        Ticker100(Agent* a, std::vector<std::int64_t>& o) : TickerBehaviour(a, 100), out(o) {}
        void onTick() override { if (out.size() < 10) out.push_back(ms(now())); }
    };
    struct Echo : RequestParticipant {
        std::int64_t& at;
        Echo(Agent* a, std::int64_t& t) : RequestParticipant(a, "worker", 0), at(t) {}
        ACLMessage handleRequest(const ACLMessage& r) override {
            at = ms(now());
            auto rep = r.createReply(ACLMessage::Performative::INFORM);
            rep.setSender(AgentIdentifier{"worker"});
            rep.setContent("pong");
            return rep;
        }
    };

    std::shared_ptr<AsyncResult<int>> job;
    FnAgent worker("worker", T(), {
        // 1. block(d) puis blockUntil(t)
        [&](Agent* a) { return new Lambda(a, [&](Lambda& b) {
            if (b.step == 0) { b.step = 1; b.block(300ms); return; }
            if (b.step == 1) { wakes.push_back(ms(b.now())); b.step = 2;
                               b.blockUntil(time::fromMicros(1'000'000)); return; }
            wakes.push_back(ms(b.now())); b.finish();
        }); },
        // 2. réveil par message (file "worker-msg")
        [&](Agent* a) { return new Lambda(a, [&](Lambda& b) {
            if (b.step == 0) { b.step = 1; b.claim(MessageTemplate::conversation("ping")); }
            if (b.receive()) { msg_wake_at = ms(b.now()); b.finish(); return; }
            b.block();
        }, "worker-msg"); },
        [&](Agent* a) { return new Waker250(a, waker_at); },
        [&](Agent* a) { return new Ticker100(a, ticks); },
        // 5. calcul long simulé : 250 ms
        [&](Agent* a) { return new Lambda(a, [&](Lambda& b) {
            if (!job) {
                AsyncOptions o; o.sim_duration = laws::constant(250ms); o.label = "plan";
                job = b.runAsync([] { return 42; }, o);
                b.block();
                return;
            }
            if (!job->ready()) { b.block(); return; }
            async_done_at = ms(b.now()); async_value = job->get(); b.finish();
        }); },
        [&](Agent* a) { return new Echo(a, replied_at); },
    });

    FnAgent client("client", T(), {
        [&](Agent* a) { return new Lambda(a, [&](Lambda& b) {
            // à t = 120 ms : un message pour (2), une REQUEST pour (5)
            if (b.step == 0) { b.step = 1; b.blockUntil(time::fromMicros(120'000)); return; }
            ACLMessage ping(ACLMessage::Performative::INFORM);
            ping.setSender(AgentIdentifier{"client"});
            ping.addReceiver(AgentIdentifier{"worker-msg"});
            ping.setConversationId("ping");
            b.send(ping);
            ACLMessage req(ACLMessage::Performative::REQUEST);
            req.setSender(AgentIdentifier{"client"});
            req.addReceiver(AgentIdentifier{"worker"});
            req.setProtocol("fipa-request");
            req.setConversationId("q1");
            b.send(req);
            b.finish();
        }, "client"); },
    });

    SimExecutor sim(SimExecutor::Options{7});
    sim.add(worker);
    sim.add(client);
    sim.runUntil(time::fromMicros(1'200'000));

    check(wakes.size() == 2 && wakes[0] == 300 && wakes[1] == 1000,
          "block(300 ms) -> réveil à 300 ms ; blockUntil(1 s) -> réveil à 1000 ms");
    check(msg_wake_at == 120, "un message réveille le behaviour bloqué à son instant d'arrivée (120 ms)");
    check(waker_at.size() == 1 && waker_at[0] == 250, "WakerBehaviour(250 ms) : onWake() une fois, à 250 ms");
    bool regular = ticks.size() == 10;
    for (std::size_t i = 0; regular && i < ticks.size(); ++i) regular = ticks[i] == 100 * (std::int64_t)(i + 1);
    check(regular, "TickerBehaviour(100 ms) : 10 ticks à 100, 200, ..., 1000 ms (sans dérive)");
    check(async_done_at == 250 && async_value == 42, "runAsync(delta = 250 ms) : résultat 42 livré à 250 ms");
    check(replied_at == 120, "pendant le calcul, la REQUEST est servie à 120 ms");

    // 6. ThreadedBehaviour refusé
    bool refused = false;
    try {
        FnAgent bad("bad", T(), {[](Agent* a) {
            return new ThreadedBehaviour(new OneShotBehaviour(a)); }});
        SimExecutor sim2(SimExecutor::Options{1});
        sim2.add(bad);
        sim2.run();
    } catch (const std::logic_error&) { refused = true; }
    check(refused, "ThreadedBehaviour refusé par SimExecutor");
}

// -- Behaviours finis : retirés, et libérés s'ils sont à l'agent ---------------

static void test_ownership()
{
    std::cout << "\n--- Behaviours finis (SimExecutor) ---\n";
    auto net = std::make_shared<MockBus>();

    {
        // addBehaviour(nullptr) se compile toujours (une seule forme convient) et n'ajoute rien.
        struct Nobody : Agent {
            void setup() override { addBehaviour(nullptr); }
        } nobody;
        nobody.setAgentName("personne");
        nobody.setTransport(std::make_shared<MockTransport>(net));
        SimExecutor sim(SimExecutor::Options{});
        sim.add(nobody);
        sim.runUntil(time::fromMicros(10'000));
        check(nobody.finished(), "addBehaviour(nullptr) : rien n'est ajouté, l'agent n'a rien à faire");
    }

    static int destroyed = 0;
    destroyed = 0;
    struct Counted : Lambda {
        using Lambda::Lambda;
        ~Counted() override { ++destroyed; }
    };
    auto until = [](std::int64_t end_ms) {
        return [end_ms](Lambda& b) {
            if (ms(b.now()) >= end_ms) { b.step = 1; b.finish(); return; }
            b.blockUntil(time::fromMicros(end_ms * 1000));
        };
    };

    struct Owner : Agent {
        std::function<void(Owner&)> fill;
        Owner(std::shared_ptr<ITransport> t, std::function<void(Owner&)> f) : fill(std::move(f)) {
            setAgentName("owner");
            setTransport(std::move(t));
        }
        void setup() override { fill(*this); }
        using Agent::addBehaviour;
    };

    Lambda* raw = nullptr;                       // à l'appelant, par new
    std::unique_ptr<Lambda> kept;                // à l'appelant, par unique_ptr
    int destroyed_at_end = -1;
    std::size_t active_at_end = 99;
    std::shared_ptr<AsyncResult<int>> job;
    {
        Owner owner(std::make_shared<MockTransport>(net), [&](Owner& a) {
            raw  = new Lambda(&a, until(100));
            kept = std::make_unique<Lambda>(&a, until(100));
            a.addBehaviour(raw);
            a.addBehaviour(kept.get());
            a.addBehaviour(std::make_unique<Counted>(&a, until(100)));
            // Lance un calcul de 250 ms puis finit aussitôt : détruit avant la fin du calcul.
            a.addBehaviour(std::make_unique<Counted>(&a, [&](Lambda& b) {
                AsyncOptions o; o.sim_duration = laws::constant(250ms);
                job = b.runAsync([] { return 7; }, o);
                b.finish();
            }));
            // Pas encore fini quand la simulation s'arrête : libéré avec l'agent.
            a.addBehaviour(std::make_unique<Counted>(&a, until(5000)));
        });
        SimExecutor sim(SimExecutor::Options{3});
        sim.add(owner);
        sim.runUntil(time::fromMicros(600'000));
        destroyed_at_end = destroyed;
        active_at_end    = owner.activeBehaviourCount();
    }
    check(destroyed_at_end == 2, "behaviours confiés à l'agent : libérés dès leur fin ("
                                     + std::to_string(destroyed_at_end) + ")");
    check(job && job->ready(), "calcul fini après la destruction de son behaviour : aucun réveil perdu, aucun accès");
    check(active_at_end == 1, "les behaviours finis ne sont plus dans la liste de l'agent");
    check(raw && raw->step == 1 && kept && kept->step == 1,
          "behaviours de l'appelant (new, unique_ptr) : jamais libérés par l'agent, lisibles après leur fin");
    check(destroyed == 3, "behaviour confié et pas fini : libéré avec l'agent");
    delete raw;
}

// -- Exception dans un behaviour : l'agent s'arrête proprement -----------------

static void test_exception()
{
    std::cout << "\n--- Exception dans action() (SimExecutor) ---\n";
    auto bus = std::make_shared<MockBus>();

    struct Fragile : Agent {
        bool down = false;
        int  after = 0;
        Fragile(std::shared_ptr<ITransport> t) { setAgentName("fragile"); setTransport(std::move(t)); }
        void setup() override {
            addBehaviour(new Lambda(this, [](Lambda& b) {
                if (ms(b.now()) < 100) { b.blockUntil(time::fromMicros(100'000)); return; }
                throw std::runtime_error("panne");
            }));
            addBehaviour(new Lambda(this, [this](Lambda& b) {
                if (ms(b.now()) >= 200) { ++after; b.finish(); return; }
                b.blockUntil(time::fromMicros(200'000));
            }));
        }
        void takeDown() override { down = true; }
    };
    std::int64_t other_end = -1;
    Fragile fragile(std::make_shared<MockTransport>(bus));
    FnAgent other("autre", std::make_shared<MockTransport>(bus), {
        [&](Agent* a) { return new Lambda(a, [&](Lambda& b) {
            if (ms(b.now()) >= 300) { other_end = ms(b.now()); b.finish(); return; }
            b.blockUntil(time::fromMicros(300'000));
        }); },
    });

    bool thrown = false;
    try {
        SimExecutor sim(SimExecutor::Options{5});
        sim.add(fragile);
        sim.add(other);
        sim.run();
    } catch (...) { thrown = true; }
    check(!thrown, "l'exception ne sort pas de l'exécuteur");
    check(fragile.down && fragile.after == 0,
          "l'agent fautif s'arrête : takeDown() appelé, ses autres behaviours ne tournent plus");
    check(other_end == 300, "les autres agents continuent (fin à 300 ms)");
}

// -- Behaviour confié qui finit pendant qu'un autre thread lui remet un message --

static void test_ownership_delivery()
{
    std::cout << "\n--- Behaviour confié, messages d'autres threads (RealExecutor) ---\n";
    static std::atomic<long> made, got;
    made = 0; got = 0;
    /** Une conversation : finit au premier message, et l'agent le libère aussitôt. */
    struct OneConv : Behaviour {
        bool fin = false;
        OneConv(Agent* a) : Behaviour(a) { listen("a"); }
        void onStart() override { claim(MessageTemplate::conversation("c")); }
        void action() override {
            if (auto m = receive()) { ++got; fin = true; return; }
            block(1ms);
        }
        bool done() override { return fin; }
    };
    struct Spawner : Behaviour {
        using Behaviour::Behaviour;
        void action() override {
            if (this_agent->activeBehaviourCount() < 3) {
                this_agent->addBehaviour(std::make_unique<OneConv>(this_agent));
                ++made;
            }
            block(std::chrono::microseconds(50));
        }
        bool done() override { return false; }
    };
    struct A : Agent {
        A(std::shared_ptr<ITransport> t) { setAgentName("a"); setTransport(std::move(t)); }
        void setup() override { addBehaviour(new Spawner(this)); }
    };

    auto bus = std::make_shared<MockBus>();
    A a(std::make_shared<MockTransport>(bus));
    RealExecutor ex;
    ex.add(a);
    a.setup();
    std::thread th([&] { ex.run(); });
    std::atomic<bool> stop{false};
    std::vector<std::thread> pushers;
    for (int i = 0; i < 2; ++i) pushers.emplace_back([&] {
        MockTransport out(bus);
        ACLMessage m(ACLMessage::Performative::INFORM);
        m.setSender(AgentIdentifier{"x"});
        m.addReceiver(AgentIdentifier{"a"});
        m.setConversationId("c");
        while (!stop) out.send("a", m);
    });
    std::this_thread::sleep_for(1500ms);
    stop = true;
    for (auto& p : pushers) p.join();
    a.doDelete();
    ex.stop();
    th.join();
    // Sous ASan, un réveil adressé à un behaviour déjà libéré arrêterait le test ici.
    check(made > 20 && got > 20,
          "behaviours libérés pendant la remise de messages : aucun accès après libération ("
              + std::to_string(made.load()) + " créés, " + std::to_string(got.load()) + " messages lus)");
}

// -- Rappel des messages jetés : sur le fil des behaviours ----------------------

static void test_dropped_handler_thread()
{
    std::cout << "\n--- Messages jetés : rappel sur le fil des behaviours (RealExecutor) ---\n";
    // État de l'agent sans verrou, écrit par le behaviour et par le rappel :
    // s'ils tournaient sur deux fils, ThreadSanitizer le signalerait.
    struct State {
        long                         ticks = 0, calls = 0;
        std::vector<std::string>     boxes;
        std::thread::id              behaviour_thread;
        std::set<std::thread::id>    handler_threads;
    };
    struct Tick : Behaviour {
        State& st;
        Tick(Agent* a, State& s) : Behaviour(a), st(s) { a->mailbox("d"); }   // boîte que personne ne lit
        void action() override {
            st.behaviour_thread = std::this_thread::get_id();
            ++st.ticks;
            st.boxes.clear();
            block(std::chrono::microseconds(200));
        }
        bool done() override { return false; }
    };
    struct A : Agent {
        State& st;
        A(std::shared_ptr<ITransport> t, State& s) : st(s) { setAgentName("d"); setTransport(std::move(t)); }
        void setup() override { addBehaviour(new Tick(this, st)); }
    };

    State st;
    std::atomic<long> seen{0};
    auto bus = std::make_shared<MockBus>();
    A a(std::make_shared<MockTransport>(bus), st);
    a.setUnclaimedLimit(2);
    a.setDroppedHandler([&](const std::string& box, const ACLMessage&) {
        st.handler_threads.insert(std::this_thread::get_id());
        ++st.calls;
        st.boxes.push_back(box);
        ++seen;
    });
    RealExecutor ex;
    ex.add(a);
    a.setup();
    std::thread th([&] { ex.run(); });
    std::atomic<bool> stop{false};
    std::mutex ids_m;
    std::set<std::thread::id> pusher_ids;
    std::vector<std::thread> pushers;
    for (int i = 0; i < 2; ++i) pushers.emplace_back([&] {
        { std::lock_guard<std::mutex> lk(ids_m); pusher_ids.insert(std::this_thread::get_id()); }
        MockTransport out(bus);
        ACLMessage m(ACLMessage::Performative::INFORM);
        m.setSender(AgentIdentifier{"x"});
        m.addReceiver(AgentIdentifier{"d"});
        while (!stop) { out.send("d", m); std::this_thread::sleep_for(std::chrono::microseconds(100)); }
    });
    std::this_thread::sleep_for(500ms);
    stop = true;
    for (auto& p : pushers) p.join();
    // Plus aucun rejet : l'agent finit de rappeler ceux qui sont notés.
    const long dropped = static_cast<long>(a.droppedMessages());
    for (int i = 0; i < 500 && seen < dropped; ++i) std::this_thread::sleep_for(10ms);
    a.doDelete();
    ex.stop();
    th.join();

    bool from_pusher = false;
    for (const auto& id : st.handler_threads) from_pusher = from_pusher || pusher_ids.count(id) > 0;
    check(dropped > 100 && st.calls == dropped,
          "un rappel par message jeté (" + std::to_string(st.calls) + " rappels, "
              + std::to_string(dropped) + " messages jetés)");
    check(st.handler_threads.size() == 1 && *st.handler_threads.begin() == st.behaviour_thread && !from_pusher,
          "le rappel s'exécute sur le fil des behaviours, jamais sur un fil qui livre");
    check(st.ticks > 10, "le behaviour a tourné pendant ce temps");
}

// -- 7-8 : temps réel, dans ce processus --------------------------------------

static void test_real()
{
    std::cout << "\n--- Temps réel (RealExecutor, MockTransport) ---\n";
    auto bus = std::make_shared<MockBus>();
    auto T   = [&] { return std::make_shared<MockTransport>(bus); };

    // 7. Réactivité pendant un runAsync de 500 ms.
    std::atomic<bool> async_done{false};
    std::atomic<long> reply_ms{-1};
    auto t0 = std::chrono::steady_clock::now();

    struct Pong : RequestParticipant {
        Pong(Agent* a) : RequestParticipant(a, "server", 0) {}
        int served = 0;
        ACLMessage handleRequest(const ACLMessage& r) override {
            ++served;
            auto rep = r.createReply(ACLMessage::Performative::INFORM);
            rep.setSender(AgentIdentifier{"server"});
            return rep;
        }
        bool done() override { return served >= 1; }
    };
    std::atomic<bool> async_done_at_reply{true};
    struct Ask : RequestInitiator {
        std::atomic<long>& out; std::chrono::steady_clock::time_point t0;
        std::atomic<bool>& done_flag; std::atomic<bool>& snapshot;
        Ask(Agent* a, std::atomic<long>& o, std::chrono::steady_clock::time_point t,
            std::atomic<bool>& d, std::atomic<bool>& snap)
            : RequestInitiator(a, "asker", "server", "x", "", 3000), out(o), t0(t),
              done_flag(d), snapshot(snap) {}
        void handleInform(const ACLMessage&) override {
            snapshot = done_flag.load();
            out = (long)std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0).count();
        }
    };

    std::shared_ptr<AsyncResult<int>> job;
    FnAgent server("server", T(), {
        [&](Agent* a) { return new Lambda(a, [&](Lambda& b) {
            if (!job) { job = b.runAsync([] { std::this_thread::sleep_for(500ms); return 1; }); b.block(); return; }
            if (!job->ready()) { b.block(); return; }
            async_done = true; b.finish();
        }); },
        [&](Agent* a) { return new Pong(a); },
    });
    FnAgent asker("asker", T(), {
        [&](Agent* a) { return new Lambda(a, [&](Lambda& b) {
            if (b.step == 0) { b.step = 1; b.block(50ms); return; }   // laisser démarrer le calcul
            b.this_agent->addBehaviour(new Ask(b.this_agent, reply_ms, t0, async_done, async_done_at_reply));
            b.finish();
        }); },
    });

    RealExecutor ex_server;
    ex_server.add(server);
    server.setup();
    std::thread th_server([&] { ex_server.run(); });

    RealExecutor ex_asker;
    ex_asker.add(asker);
    asker.setup();
    std::thread th_asker([&] { ex_asker.run(); });

    th_asker.join();
    th_server.join();
    check(reply_ms >= 50 && reply_ms < 300 && !async_done_at_reply,
          "REQUEST envoyée à 50 ms, servie à " + std::to_string(reply_ms.load()) +
          " ms, calcul de 500 ms encore en cours");
    check(async_done, "le calcul runAsync se termine et réveille son behaviour");

    // 8. Ancien behaviour bloquant dans un ThreadedBehaviour, à côté d'un Ticker.
    struct Legacy : Behaviour {
        std::atomic<int>& got;
        Legacy(Agent* a, std::atomic<int>& g) : Behaviour(a), got(g) {}
        void action() override {
            // ancien style : attente bloquante de 2 s dans action()
            auto m = this_agent->transport().receive("legacy", 2000);
            if (m) ++got;
        }
        bool done() override { return got >= 1; }
    };
    struct Count : TickerBehaviour {
        std::atomic<int>& n; std::atomic<int>& got;
        Count(Agent* a, std::atomic<int>& c, std::atomic<int>& g) : TickerBehaviour(a, 20), n(c), got(g) {}
        void onTick() override { ++n; if (got >= 1) this_agent->doDelete(); }
    };
    std::atomic<int> got{0}, ticks{0};
    FnAgent legacy("legacy", T(), {
        [&](Agent* a) { return new ThreadedBehaviour(new Legacy(a, got)); },
        [&](Agent* a) { return new Count(a, ticks, got); },
    });
    RealExecutor ex_legacy;
    legacy.setup();
    ex_legacy.add(legacy);
    std::thread th_legacy([&] { ex_legacy.run(); });

    std::this_thread::sleep_for(300ms);
    int ticks_while_blocked = ticks.load();
    ACLMessage m(ACLMessage::Performative::INFORM);
    m.setSender(AgentIdentifier{"test"});
    m.addReceiver(AgentIdentifier{"legacy"});
    MockTransport(bus).send("legacy", m);
    th_legacy.join();

    check(got == 1, "l'ancien behaviour bloquant reçoit son message (transport().receive redirigé)");
    check(ticks_while_blocked >= 5, "le Ticker coopératif a tourné pendant l'attente bloquante (" +
                                    std::to_string(ticks_while_blocked) + " ticks en 300 ms)");
}

// -- 9 : threads d'un processus d'agent ---------------------------------------

struct Shared { int gagent_threads; int zmq_threads; int total; char names[512]; };
static Shared* g_shared = nullptr;

static void count_threads(Shared* sh)
{
    int gagent = 0, zmq = 0, total = 0;
    std::string names;
    if (DIR* d = opendir("/proc/self/task")) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            std::ifstream f(std::string("/proc/self/task/") + e->d_name + "/comm");
            std::string comm; std::getline(f, comm);
            ++total;
            if (comm.rfind("ZMQbg", 0) == 0) ++zmq; else { ++gagent; names += comm + " "; }
        }
        closedir(d);
    }
    sh->gagent_threads = gagent; sh->zmq_threads = zmq; sh->total = total;
    std::strncpy(sh->names, names.c_str(), sizeof(sh->names) - 1);
}

class ThreadCountAgent : public Agent {
public:
    explicit ThreadCountAgent(std::string q) : q_(std::move(q)) {}
    void setup() override {
        addBehaviour(new RequestParticipant(this, q_, 0));       // lie la file : lecteur ZMQ
        addBehaviour(new TickerBehaviour(this, 10));
        addBehaviour(new CyclicBehaviour(this));
        addBehaviour(new WakerBehaviour(this, 200) );
        // 5e behaviour, le témoin : compte après 150 ms puis termine l'agent
        struct Probe : Behaviour {
            int s = 0;
            explicit Probe(Agent* a) : Behaviour(a) {}
            void action() override {
                if (s++ == 0) { block(std::chrono::milliseconds(150)); return; }
                count_threads(g_shared);
                this_agent->doDelete();
            }
            bool done() override { return false; }
        };
        addBehaviour(new Probe(this));
    }
private:
    std::string q_;
};

static void test_process_threads()
{
    std::cout << "\n--- Processus d'agent (fork) ---\n";
    g_shared = static_cast<Shared*>(mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE,
                                         MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    std::memset(g_shared, 0, sizeof(Shared));

    ThreadCountAgent ag("tc-" + std::to_string(::getpid()));
    std::cout << std::flush;   // sinon le tampon est dupliqué par fork()
    ag.init();
    ::waitpid(ag.chldpid, nullptr, 0);

    std::cout << "    threads gAgent : " << g_shared->names << "| ZeroMQ : "
              << g_shared->zmq_threads << "\n";
#if defined(__SANITIZE_THREAD__)
    const int tsan_threads = 1;   // thread d'arrière-plan de ThreadSanitizer
#else
    const int tsan_threads = 0;
#endif
    check(g_shared->gagent_threads == 3 + tsan_threads,
          "5 behaviours coopératifs -> 3 threads gAgent (agent, lecteur, signaux) ; obtenu : " +
          std::to_string(g_shared->gagent_threads - tsan_threads));
}

int main()
{
    std::cout << "=== test_executor ===\n";
    test_virtual();
    test_ownership();
    test_exception();
    test_ownership_delivery();
    test_dropped_handler_thread();
    test_real();
    test_process_threads();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
