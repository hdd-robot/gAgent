/*
 * test_sim_transport.cpp - SimTransport : délais, pertes, ordre (étape E3)
 *
 * Un agent "tx" envoie à un agent "rx", tous deux dans un SimExecutor
 * (temps virtuel). "rx" note l'instant virtuel de chaque réception.
 *
 *   1. délai constant 5 ms : chaque message arrive exactement 5 ms après
 *      son envoi
 *   2. délai uniforme [1 ms, 9 ms], sans FIFO, 10 000 messages : tous dans
 *      l'intervalle, moyenne conforme (|écart| < 4 sigma), désordre observé
 *   3. même loi avec FIFO : ordre d'envoi respecté, instants croissants
 *   4. perte p = 0,1 sur 100 000 messages : taux observé à moins de 4 sigma
 *      (sigma = sqrt(p(1-p)/n) ~ 0,00095)
 *   5. destinataire inconnu : message compté perdu (no_such_agent)
 *   6. lien particulier (setLink) prioritaire sur le modèle par défaut
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/SimTransport.hpp>

#include <cmath>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace gagent;
using namespace gagent::messaging;
using namespace std::chrono_literals;

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}

struct Arrival { int seq; std::int64_t sent_us; std::int64_t at_us; };

/** Reçoit tout ce qui arrive sur sa file et note l'instant virtuel. */
class Sink : public Behaviour {
public:
    Sink(Agent* ag, std::vector<Arrival>& out) : Behaviour(ag), out_(out) { listen("rx"); }
    void onStart() override { claim(MessageTemplate::any()); }
    void action() override {
        while (auto m = receive()) {
            auto c   = m->getContent();
            auto sep = c.find(':');
            out_.push_back({std::stoi(c.substr(0, sep)), std::stoll(c.substr(sep + 1)),
                            time::toMicros(now())});
        }
        block();
    }
    bool done() override { return false; }
private:
    std::vector<Arrival>& out_;
};

/** Envoie <n> messages à <to>, <burst> par instant, un instant toutes les <gap>. */
class Source : public Behaviour {
public:
    Source(Agent* ag, std::string to, int n, int burst, time::Duration gap)
        : Behaviour(ag), to_(std::move(to)), n_(n), burst_(burst), gap_(gap) {}
    void action() override {
        for (int k = 0; k < burst_ && sent_ < n_; ++k, ++sent_) {
            ACLMessage m(ACLMessage::Performative::INFORM);
            m.setSender(AgentIdentifier{"tx"});
            m.addReceiver(AgentIdentifier{to_});
            m.setContent(std::to_string(sent_) + ":" + std::to_string(time::toMicros(now())));
            send(m);
        }
        if (sent_ < n_) block(gap_);
    }
    bool done() override { return sent_ >= n_; }
private:
    std::string to_;
    int n_, burst_, sent_ = 0;
    time::Duration gap_;
};

class Node : public Agent {
public:
    using Factory = std::function<Behaviour*(Agent*)>;
    Node(std::string name, Factory f) : f_(std::move(f)) { setAgentName(name); }
    void setup() override { addBehaviour(f_(this)); }
private:
    Factory f_;
};

struct Run {
    std::vector<Arrival>   arrivals;
    SimTransport::Stats    stats;
};

static Run play(LinkModel link, int n, int burst, time::Duration gap,
                const std::string& to = "rx",
                std::function<void(SimTransport&)> tune = nullptr)
{
    Run r;
    SimExecutor::Options o;
    o.seed = 2026;
    o.default_link = std::move(link);
    SimExecutor sim(o);
    if (tune) tune(sim.simTransport());
    Node rx("rx", [&](Agent* a) { return new Sink(a, r.arrivals); });
    Node tx("tx", [&](Agent* a) { return new Source(a, to, n, burst, gap); });
    sim.add(rx);
    sim.add(tx);
    sim.runUntil(time::fromMicros(3'600'000'000LL));   // 1 h virtuelle
    r.stats = sim.simTransport().stats();
    return r;
}

int main()
{
    std::cout << "=== test_sim_transport ===\n";

    std::cout << "\n--- 1. Délai constant ---\n";
    {
        LinkModel l; l.delay = laws::constant(5ms);
        auto r = play(l, 100, 1, 10ms);
        bool exact = r.arrivals.size() == 100;
        for (auto& a : r.arrivals) exact = exact && (a.at_us - a.sent_us == 5000);
        check(exact, "100 messages, chacun reçu exactement 5 ms après son envoi");
    }

    std::cout << "\n--- 2. Délai uniforme [1, 9] ms, sans FIFO ---\n";
    {
        LinkModel l; l.delay = laws::uniform(1ms, 9ms); l.fifo = false;
        const int N = 10000;
        auto r = play(l, N, N, 1ms);   // tous envoyés à t = 0
        bool bounds = (int)r.arrivals.size() == N;
        long double sum = 0;
        int inversions = 0;
        for (std::size_t i = 0; i < r.arrivals.size(); ++i) {
            auto d = r.arrivals[i].at_us - r.arrivals[i].sent_us;
            bounds = bounds && d >= 1000 && d <= 9000;
            sum += d;
            if (i && r.arrivals[i].seq < r.arrivals[i - 1].seq) ++inversions;
        }
        double mean = double(sum / N);
        double sd   = std::sqrt((std::pow(8001.0, 2) - 1) / 12.0);
        check(bounds, "10 000 délais tous dans [1 ms, 9 ms]");
        check(std::fabs(mean - 5000) < 4 * sd / std::sqrt(double(N)),
              "délai moyen " + std::to_string(mean) + " µs (attendu 5 000, à moins de 4 sigma)");
        check(inversions > 0, "sans FIFO, des messages se doublent (" + std::to_string(inversions) + " inversions)");
    }

    std::cout << "\n--- 3. Même loi, FIFO ---\n";
    {
        LinkModel l; l.delay = laws::uniform(1ms, 9ms); l.fifo = true;
        auto r = play(l, 2000, 1, 100us);
        bool ordered = r.arrivals.size() == 2000;
        for (std::size_t i = 1; ordered && i < r.arrivals.size(); ++i)
            ordered = r.arrivals[i].seq == r.arrivals[i - 1].seq + 1
                   && r.arrivals[i].at_us >= r.arrivals[i - 1].at_us;
        bool at_least = true;
        for (auto& a : r.arrivals) at_least = at_least && a.at_us - a.sent_us >= 1000;
        check(ordered, "2 000 messages reçus dans l'ordre d'envoi, instants croissants");
        check(at_least, "aucun message reçu avant son délai minimal");
    }

    std::cout << "\n--- 4. Perte p = 0,1 ---\n";
    {
        LinkModel l; l.loss = 0.1;
        const int N = 100000;
        auto r = play(l, N, 1000, 1ms);
        double p_hat = double(r.stats.dropped) / double(r.stats.sent);
        double sigma = std::sqrt(0.1 * 0.9 / N);
        check(r.stats.sent == (std::uint64_t)N, "100 000 messages envoyés");
        check(r.stats.delivered + r.stats.dropped == r.stats.sent, "chaque message est livré ou compté perdu");
        check(r.arrivals.size() == r.stats.delivered, "tous les messages livrés sont reçus par l'agent");
        check(std::fabs(p_hat - 0.1) < 4 * sigma,
              "taux de perte observé " + std::to_string(p_hat) + " (|p_hat - 0,1| < 4sigma = " +
              std::to_string(4 * sigma) + ")");
    }

    std::cout << "\n--- 5. Destinataire inconnu ---\n";
    {
        auto r = play(LinkModel{}, 3, 3, 1ms, "ghost");
        check(r.stats.dropped == 3 && r.stats.delivered == 0 && r.arrivals.empty(),
              "3 messages vers 'ghost' : comptés perdus (no_such_agent)");
    }

    std::cout << "\n--- 6. Lien particulier ---\n";
    {
        LinkModel def; def.delay = laws::constant(1ms);
        auto r = play(def, 10, 1, 10ms, "rx", [](SimTransport& t) {
            LinkModel slow; slow.delay = laws::constant(40ms);
            t.setLink("tx", "rx", slow);
        });
        bool all40 = r.arrivals.size() == 10;
        for (auto& a : r.arrivals) all40 = all40 && a.at_us - a.sent_us == 40000;
        check(all40, "setLink(tx->rx, 40 ms) l'emporte sur le modèle par défaut (1 ms)");
    }

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
