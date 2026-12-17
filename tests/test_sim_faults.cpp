/*
 * test_sim_faults.cpp - Pannes programmées dans SimExecutor
 *
 *   1. kill() : l'agent s'arrête net ; l'initiateur en attente a son échéance
 *   2. relance d'un agent du même nom
 *   3. suspend() / resume() : messages gardés, échéances reprises au réveil
 *   4. trace JSON identique d'un lancement à l'autre
 *   5. agent inconnu refusé ; un agent suspendu ne fait pas tourner
 *      RealExecutor à vide
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/utils/Logger.hpp>

#include <atomic>
#include <ctime>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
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
static void same(const std::string& got, const std::string& want, const std::string& label)
{
    check(got == want, label + (got == want ? "" : " : obtenu '" + got + "', attendu '" + want + "'"));
}
static std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }
static time::TimePoint at(std::int64_t t) { return time::fromMicros(t * 1000); }

struct Node : Agent {
    std::function<void(Agent*)> s;
    bool taken_down = false;
    Node(const std::string& name, std::function<void(Agent*)> f) : s(std::move(f)) { setAgentName(name); }
    void setup() override { s(this); }
    void takeDown() override { taken_down = true; }
};

struct Ask : RequestInitiator {
    std::string& log;
    Ask(Agent* a, std::string& l, int timeout_ms)
        : RequestInitiator(a, "client", "server", "x", "", timeout_ms), log(l) {}
    void handleInform(const ACLMessage&) override { log += "inform@" + std::to_string(ms(now())) + " "; }
    void handleTimeout() override { log += "timeout@" + std::to_string(ms(now())) + " "; }
};

/** Une demande toutes les 100 ms, de 0 à 900 ms. */
struct Client : TickerBehaviour {
    std::string& log; int n = 0;
    Client(Agent* a, std::string& l) : TickerBehaviour(a, 100), log(l) {}
    void onTick() override { if (++n <= 9) this_agent->addBehaviour(new Ask(this_agent, log, 250)); }
};

struct Ticks : TickerBehaviour {
    std::string& log;
    Ticks(Agent* a, std::string& l) : TickerBehaviour(a, 100), log(l) {}
    void onTick() override { log += std::to_string(ms(now())) + " "; }
};

static SimExecutor::Options options(LinkModel link = {laws::constant(10ms)})
{
    SimExecutor::Options o; o.seed = 5; o.default_link = link; return o;
}

static std::string one_request(std::function<void(SimExecutor&, Node&)> fault, bool* down = nullptr,
                               Node* replacement = nullptr)
{
    std::string log;
    Node server("server", [](Agent* a) { a->addBehaviour(new RequestParticipant(a, "server", 0)); });
    Node client("client", [&](Agent* a) { a->addBehaviour(new Ask(a, log, 1000)); });
    SimExecutor sim(options());
    sim.add(server);
    fault(sim, server);
    if (replacement) sim.schedule(at(8), [&] { sim.add(*replacement); });
    sim.add(client);
    sim.runUntil(at(5000));
    if (down) *down = server.taken_down;
    return log;
}

static std::string fault_trace()
{
    std::ostringstream out;
    Logger::getInstance().setJsonSink(&out);
    std::string log;
    {
        auto serve = [](Agent* a) { a->addBehaviour(new RequestParticipant(a, "server", 0)); };
        Node server("server", serve), again("server", serve);
        Node client("client", [&](Agent* a) { a->addBehaviour(new Client(a, log)); });
        SimExecutor sim(options({laws::uniform(1ms, 30ms), 0.1}));
        sim.add(server); sim.add(client);
        sim.suspend(client, at(150));
        sim.resume(client, at(320));
        sim.kill(server, at(400));
        sim.schedule(at(700), [&] { sim.add(again); });
        sim.runUntil(at(3000));
    }
    Logger::getInstance().setJsonSink(nullptr);
    return out.str();
}

int main()
{
    std::cout << "=== test_sim_faults ===\n";

    std::cout << "\n--- 1. kill ---\n";
    bool down = true;
    same(one_request([](SimExecutor&, Node&) {}), "inform@20 ", "sans panne, réponse à 20 ms");
    same(one_request([](SimExecutor& s, Node& n) { s.kill(n, at(5)); }, &down), "timeout@1000 ",
         "serveur tué à 5 ms : échéance à 1 s");
    check(!down, "takeDown() n'est pas appelé");
    same(one_request([](SimExecutor& s, Node& n) { s.kill(n, at(15)); }), "inform@20 ",
         "tué après sa réponse : elle arrive quand même");

    std::cout << "\n--- 2. Relance ---\n";
    {
        Node again("server", [](Agent* a) { a->addBehaviour(new RequestParticipant(a, "server", 0)); });
        same(one_request([](SimExecutor& s, Node& n) { s.kill(n, at(5)); }, nullptr, &again), "inform@20 ",
             "relancé à 8 ms, avant l'arrivée de la demande : réponse à 20 ms");
    }

    std::cout << "\n--- 3. suspend / resume ---\n";
    same(one_request([](SimExecutor& s, Node& n) { s.suspend(n, at(5)); s.resume(n, at(300)); }),
         "inform@310 ", "demande reçue pendant la suspension, traitée au réveil");
    same(one_request([](SimExecutor& s, Node& n) { s.suspend(n, at(5)); }), "timeout@1000 ",
         "jamais réveillé : échéance chez le client, la simulation se termine");
    {
        std::string log;
        Node t("t", [&](Agent* a) { a->addBehaviour(new Ticks(a, log)); });
        SimExecutor sim(options());
        sim.add(t);
        sim.suspend(t, at(250));
        sim.resume(t, at(350));
        sim.runUntil(at(450));
        same(log, "100 200 350 400 ", "le tick de 300 ms attend le réveil, les suivants gardent leur cadence");
        check(!sim.livelockDetected(), "aucune boucle à instant constant");
    }

    std::cout << "\n--- 4. Reproductibilité ---\n";
    const std::string a = fault_trace(), b = fault_trace();
    check(a == b && a.find("\"killed\"") != std::string::npos &&
          a.find("no_such_agent") != std::string::npos,
          "trace du scénario de panne identique (" + std::to_string(a.size()) + " octets)");

    std::cout << "\n--- 5. Divers ---\n";
    {
        Node n("n", [](Agent*) {});
        SimExecutor sim(options());
        bool thrown = false;
        try { sim.kill(n, at(1)); } catch (const std::invalid_argument&) { thrown = true; }
        check(thrown, "agent jamais ajouté : std::invalid_argument");
    }
    {
        // Suspendu avec une échéance proche : le temps processeur reste faible
        // jusqu'au réveil. Le réveil suit 300 ms de temps réel.
        std::atomic<bool> finished{false};
        struct Late : WakerBehaviour {
            std::atomic<bool>& f;
            Late(Agent* a, std::atomic<bool>& x) : WakerBehaviour(a, 50), f(x) {}
            void onWake() override { f = true; }
        };
        Node n("n", [&](Agent* ag) { ag->addBehaviour(new Late(ag, finished)); });
        n.setTransport(std::make_shared<MockTransport>(std::make_shared<MockBus>()));
        RealExecutor ex;
        ex.add(n); n.setup();
        n.doSuspend();
        std::thread th([&] { ex.run(); });
        const std::clock_t c0 = std::clock();
        std::this_thread::sleep_for(300ms);
        const double cpu_ms = 1000.0 * double(std::clock() - c0) / CLOCKS_PER_SEC;
        const bool early = finished;
        n.doWake();
        th.join();
        check(!early && finished, "suspendu : l'échéance de 50 ms attend le réveil");
        check(cpu_ms < 100, "suspendu : " + std::to_string(int(cpu_ms)) + " ms de processeur sur 300");
    }

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
