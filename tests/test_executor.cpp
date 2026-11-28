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
    test_real();
    test_process_threads();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
