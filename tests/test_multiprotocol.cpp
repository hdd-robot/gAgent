/*
 * test_multiprotocol.cpp - Un agent, trois protocoles, un seul nom : aucun
 *                          message perdu ni mal aiguillé
 *
 * Avant la boîte aux lettres, un agent qui hébergeait plusieurs protocoles
 * sous le même nom perdait des messages : le behaviour Request pouvait lire
 * un CFP, constater qu'il ne le concernait pas et l'écarter.
 *
 * Ici, l'agent 'hub' héberge sous le nom "hub" :
 *   - un RequestParticipant (REQUEST -> INFORM 'double de x') ;
 *   - un ContractNetParticipant (CFP -> PROPOSE, ACCEPT -> INFORM) ;
 *   - un SubscribeParticipant, alimenté par un TickerBehaviour (notify()
 *     appelé depuis un autre behaviour du même agent).
 * Autour de lui, démarrant tous au même instant : 5 demandeurs Request,
 * 1 initiateur Contract Net, 2 abonnés (désabonnement après 3 avis), et un
 * agent qui envoie 3 messages que personne ne réclame.
 *
 * MockTransport (livraison synchrone) + SimExecutor (temps virtuel, un
 * thread) : les messages arrivent entrelacés dans la boîte de "hub".
 * Le scénario est joué deux fois pour vérifier qu'il est reproductible.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/ContractNet.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/protocols/SubscribeNotify.hpp>

#include <functional>
#include <iostream>
#include <memory>
#include <string>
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

// -- Compteurs d'un scénario --------------------------------------------------

struct Counts {
    int requests_handled = 0;     // REQUEST vus par le RequestParticipant
    int foreign_in_request = 0;   // autre chose vu par lui (mal aiguillé)
    int request_ok = 0;           // INFORM corrects reçus par les demandeurs
    int request_timeouts = 0;
    int cfp_seen = 0;
    int cnp_executed = 0;
    int cnp_inform = 0;
    int subscribes = 0;
    int cancels = 0;
    int notifications = 0;        // INFORM reçus par les abonnés
    int sub_refused = 0;
    std::string trace;            // ordre des événements (reproductibilité)
};

// -- Agent générique : setup() = liste de fabriques de behaviours -------------

class FnAgent : public Agent {
public:
    using Factory = std::function<Behaviour*(Agent*)>;
    FnAgent(std::string name, std::shared_ptr<ITransport> t, std::vector<Factory> f)
        : factories_(std::move(f)) {
        setAgentName(name);
        setTransport(std::move(t));
    }
    void setup() override { for (auto& f : factories_) addBehaviour(f(this)); }
private:
    std::vector<Factory> factories_;
};

// -- Behaviours du hub --------------------------------------------------------

class HubRequest : public RequestParticipant {
public:
    HubRequest(Agent* ag, Counts& c) : RequestParticipant(ag, "hub"), c_(c) {}
    ACLMessage handleRequest(const ACLMessage& req) override {
        if (req.getPerformative() != ACLMessage::Performative::REQUEST) c_.foreign_in_request++;
        c_.requests_handled++;
        c_.trace += "R" + req.getContent() + ";";
        auto r = req.createReply(ACLMessage::Performative::INFORM);
        r.setSender(AgentIdentifier{"hub"});
        r.setContent(std::to_string(2 * std::stoi(req.getContent())));
        return r;
    }
private:
    Counts& c_;
};

class HubCnp : public ContractNetParticipant {
public:
    HubCnp(Agent* ag, Counts& c) : ContractNetParticipant(ag, "hub", 60000), c_(c) {}
    ACLMessage prepareProposal(const ACLMessage&) override {
        c_.cfp_seen++;
        c_.trace += "CFP;";
        ACLMessage p(ACLMessage::Performative::PROPOSE);
        p.setContent("prix:10");
        return p;
    }
    ACLMessage executeTask(const ACLMessage&) override {
        c_.cnp_executed++;
        c_.trace += "EXEC;";
        ACLMessage r(ACLMessage::Performative::INFORM);
        r.setContent("fait");
        return r;
    }
private:
    Counts& c_;
};

class HubPublisher : public SubscribeParticipant {
public:
    HubPublisher(Agent* ag, Counts& c) : SubscribeParticipant(ag, "hub"), c_(c) {}
    bool handleSubscribe(const ACLMessage& m) override {
        c_.subscribes++;
        c_.trace += "SUB:" + m.getSender().name + ";";
        return true;
    }
    std::string handleCancel(const std::string& who) override {
        c_.cancels++;
        c_.trace += "CANCEL:" + who + ";";
        return "";
    }
private:
    Counts& c_;
};

/** Publie toutes les 100 ms (virtuelles) par l'autre behaviour du hub. */
class HubTicker : public TickerBehaviour {
public:
    HubTicker(Agent* ag, HubPublisher* pub) : TickerBehaviour(ag, 100), pub_(pub) {}
    void onTick() override { pub_->notify("v" + std::to_string(++n_)); }
private:
    HubPublisher* pub_;
    int n_ = 0;
};

// -- Behaviours des autres agents ---------------------------------------------

class Asker : public RequestInitiator {
public:
    Asker(Agent* ag, const std::string& me, int x, Counts& c)
        : RequestInitiator(ag, me, "hub", std::to_string(x), "", 5000), x_(x), c_(c) {}
    void handleInform(const ACLMessage& m) override {
        if (m.getContent() == std::to_string(2 * x_)) c_.request_ok++;
    }
    void handleTimeout() override { c_.request_timeouts++; }
private:
    int x_;
    Counts& c_;
};

class Buyer : public ContractNetInitiator {
public:
    Buyer(Agent* ag, Counts& c)
        : ContractNetInitiator(ag, "buyer", [] {
              ACLMessage cfp(ACLMessage::Performative::CFP);
              cfp.setContent("tâche");
              return cfp;
          }(), {AgentIdentifier{"hub"}}, 5000, 5000), c_(c) {}
    std::vector<std::string> selectProposals(const std::vector<ACLMessage>& p) override {
        return p.empty() ? std::vector<std::string>{}
                         : std::vector<std::string>{p[0].getSender().name};
    }
    void handleInform(const ACLMessage& m) override {
        if (m.getContent() == "fait") c_.cnp_inform++;
    }
private:
    Counts& c_;
};

class Watcher : public SubscribeInitiator {
public:
    Watcher(Agent* ag, const std::string& me, Counts& c)
        : SubscribeInitiator(ag, me, "hub", "temp", "", 5000), c_(c) {}
    void handleNotify(const ACLMessage&) override { c_.notifications++; ++mine_; }
    void handleRefuse(const ACLMessage&) override { c_.sub_refused++; }
    bool shouldCancel() override { return mine_ >= 3; }
private:
    Counts& c_;
    int mine_ = 0;
};

class Stray : public OneShotBehaviour {
public:
    explicit Stray(Agent* ag) : OneShotBehaviour(ag) {}
    void action() override {
        for (int i = 0; i < 3; ++i) {
            ACLMessage m(ACLMessage::Performative::INFORM);   // ni protocole ni conversation connue
            m.setSender(AgentIdentifier{"stray"});
            m.addReceiver(AgentIdentifier{"hub"});
            m.setConversationId("personne-" + std::to_string(i));
            m.setContent("parasite");
            send(m);
        }
    }
};

// -- Scénario -----------------------------------------------------------------

struct Result {
    Counts      c;
    std::size_t hub_unclaimed = 0;
    std::size_t hub_pending_total = 0;
};

static Result play(std::uint64_t seed)
{
    Result res;
    Counts& c = res.c;
    auto bus = std::make_shared<MockBus>();
    auto T   = [&] { return std::make_shared<MockTransport>(bus); };

    HubPublisher* pub = nullptr;
    FnAgent hub("hub", T(), {
        [&](Agent* a) { return new HubRequest(a, c); },
        [&](Agent* a) { return new HubCnp(a, c); },
        [&](Agent* a) { pub = new HubPublisher(a, c); return pub; },
        [&](Agent* a) { return new HubTicker(a, pub); },
    });

    std::vector<std::unique_ptr<FnAgent>> others;
    for (int i = 0; i < 5; ++i) {
        std::string me = "asker" + std::to_string(i);
        others.push_back(std::make_unique<FnAgent>(me, T(), std::vector<FnAgent::Factory>{
            [&, me, i](Agent* a) { return new Asker(a, me, 10 + i, c); }}));
    }
    others.push_back(std::make_unique<FnAgent>("buyer", T(), std::vector<FnAgent::Factory>{
        [&](Agent* a) { return new Buyer(a, c); }}));
    for (const char* w : {"watcher1", "watcher2"}) {
        std::string me = w;
        others.push_back(std::make_unique<FnAgent>(me, T(), std::vector<FnAgent::Factory>{
            [&, me](Agent* a) { return new Watcher(a, me, c); }}));
    }
    others.push_back(std::make_unique<FnAgent>("stray", T(), std::vector<FnAgent::Factory>{
        [](Agent* a) { return new Stray(a); }}));

    SimExecutor sim(SimExecutor::Options{seed});
    // Les clients d'abord : leurs messages sont déjà entrelacés dans la
    // boîte de "hub" quand ses behaviours démarrent.
    for (auto& o : others) sim.add(*o);
    sim.add(hub);
    sim.runUntil(time::fromMicros(10'000'000));   // 10 s virtuelles

    auto mb = hub.mailbox("hub");
    res.hub_unclaimed     = mb->pending(Mailbox::UNCLAIMED);
    res.hub_pending_total = mb->pendingTotal();
    return res;
}

int main()
{
    std::cout << "=== test_multiprotocol ===\n";
    Result r = play(1);
    const Counts& c = r.c;

    std::cout << "\n--- Request (5 demandeurs) ---\n";
    check(c.requests_handled == 5, "5 REQUEST traitées par le RequestParticipant (" +
                                   std::to_string(c.requests_handled) + ")");
    check(c.foreign_in_request == 0, "aucun autre message vu par le RequestParticipant");
    check(c.request_ok == 5, "5 INFORM corrects reçus par les demandeurs");
    check(c.request_timeouts == 0, "aucun timeout");

    std::cout << "\n--- Contract Net ---\n";
    check(c.cfp_seen == 1, "le CFP atteint le ContractNetParticipant");
    check(c.cnp_executed == 1, "ACCEPT reçu, tâche exécutée");
    check(c.cnp_inform == 1, "l'initiateur reçoit le résultat");

    std::cout << "\n--- Subscribe-Notify ---\n";
    check(c.subscribes == 2, "2 SUBSCRIBE reçus par le SubscribeParticipant");
    check(c.sub_refused == 0, "aucun refus");
    check(c.notifications >= 6, "au moins 3 avis par abonné (" +
                                std::to_string(c.notifications) + ")");
    check(c.cancels == 2, "2 CANCEL reçus (aiguillés par conversation)");

    std::cout << "\n--- Rien n'est perdu ---\n";
    check(r.hub_unclaimed == 3, "les 3 messages parasites attendent en file par défaut");
    check(r.hub_pending_total == 3, "aucun autre message en souffrance dans la boîte de hub");

    std::cout << "\n--- Reproductibilité ---\n";
    Result r2 = play(1);
    check(r2.c.trace == c.trace && !c.trace.empty(),
          "même scénario -> même ordre de traitement");

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
