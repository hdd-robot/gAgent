/*
 * test_iterated_contract_net.cpp - Protocole FIPA Iterated Contract Net
 *
 * Simulation (10 ms par trajet, instants virtuels exacts) :
 *   1. accord dès la première ronde
 *   2. accord à la troisième ronde, avec les deux meilleurs seulement
 *   3. la ronde suivante vers une partie des offres : les autres sont rejetées
 *   4. nombre maximal de rondes atteint ; arrêt demandé ; relance sans personne
 *   5. refus à une ronde suivante ; silence à une ronde suivante (délai)
 *   6. annulation pendant la deuxième ronde
 *   7. le participant de Contract Net simple sert les deux protocoles
 *   8. deux négociations en même temps ; trace identique d'un lancement à l'autre
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/protocols/IteratedContractNet.hpp>
#include <gagent/utils/Logger.hpp>

#include <algorithm>
#include <chrono>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace gagent;
using namespace gagent::protocols;
using namespace std::chrono_literals;
using Perf = ACLMessage::Performative;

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

class Node : public Agent {
public:
    using Setup = std::function<void(Agent*)>;
    Node(std::string name, Setup s) : s_(std::move(s)) { setAgentName(name); }
    void setup() override { s_(this); }
private:
    Setup s_;
};

static SimExecutor::Options options()
{
    SimExecutor::Options o;
    o.seed = 7;
    o.default_link = messaging::LinkModel{laws::constant(10ms)};
    return o;
}

static int price(const ACLMessage& m) { return std::stoi(m.getContent().substr(5)); }   // "prix N"

// -- Vendeur : baisse son prix à chaque ronde, refuse sous son plancher --------

struct Seller : ContractNetParticipant {
    int start, step, floor;
    int cfps = 0, executed = 0;
    std::string* trace;
    Seller(Agent* a, const std::string& name, int s, int st, int f, std::string* t)
        : ContractNetParticipant(a, name, 60000), start(s), step(st), floor(f), trace(t) {}
    ACLMessage prepareProposal(const ACLMessage& cfp) override {
        ++cfps;
        const int p = start - step * (cfps - 1);
        if (trace) *trace += this_agent->getAgentId().getAgentName() + ":cfp" + std::to_string(cfps)
                           + "(" + cfp.getProtocol() + "," + cfp.getContent() + ") ";
        if (p < floor) { ACLMessage r(Perf::REFUSE); r.setContent("trop bas"); return r; }
        ACLMessage r(Perf::PROPOSE);
        r.setContent("prix " + std::to_string(p));
        return r;
    }
    ACLMessage executeTask(const ACLMessage&) override {
        ++executed;
        ACLMessage r(Perf::INFORM);
        r.setContent("livré par " + this_agent->getAgentId().getAgentName());
        return r;
    }
    bool handleCancel(const ACLMessage&) override { return true; }
};

/** Répond à la première ronde seulement, puis se tait. */
struct Mute : Behaviour {
    std::string me; int seen = 0;
    Mute(Agent* a, std::string n) : Behaviour(a), me(std::move(n)) { listen(me); }
    void onStart() override {
        claim(messaging::MessageTemplate::forPerformatives({Perf::CFP}));
    }
    void action() override {
        while (auto m = receive()) {
            if (m->getPerformative() != Perf::CFP) continue;
            if (++seen > 1) continue;
            claim(messaging::MessageTemplate::conversation(m->getConversationId()));
            ACLMessage r = m->createReply(Perf::PROPOSE);
            r.setSender(AgentIdentifier{me});
            r.setContent("prix 50");
            this_agent->transport().send(m->getSender().name, r);
        }
        block();
    }
    bool done() override { return false; }
};

// -- Acheteur ------------------------------------------------------------------

/** Règle : accepter la moins chère si <= budget ; sinon relancer les `keep`
 *  meilleures ; `rule` peut tout remplacer. */
struct Buyer : IteratedContractNetInitiator {
    int budget; std::size_t keep;
    std::string log;
    std::function<Round(int, const std::vector<ACLMessage>&)> rule;
    int no_agreement = -1;

    Buyer(Agent* a, std::vector<std::string> sellers, int b, std::size_t k, int max_rounds = 10,
          const std::string& me = "acheteur")
        : IteratedContractNetInitiator(a, me, cfp("livrer 10 caisses"), ids(sellers), 1000, 5000, max_rounds),
          budget(b), keep(k) {}

    static ACLMessage cfp(const std::string& content) {
        ACLMessage c(Perf::CFP); c.setContent(content); return c;
    }
    static std::vector<AgentIdentifier> ids(const std::vector<std::string>& v) {
        std::vector<AgentIdentifier> r;
        for (const auto& n : v) r.emplace_back(n);
        return r;
    }
    void note(const std::string& s) { log += s + "@" + std::to_string(ms(now())) + " "; }

    Round decideRound(int round, const std::vector<ACLMessage>& offers) override {
        std::vector<ACLMessage> v = offers;
        std::sort(v.begin(), v.end(), [](const ACLMessage& x, const ACLMessage& y) {
            return price(x) != price(y) ? price(x) < price(y) : x.getSender().name < y.getSender().name;
        });
        std::string s = "r" + std::to_string(round) + ":";
        for (const auto& o : v) s += o.getSender().name + "=" + std::to_string(price(o)) + ",";
        note(s);
        if (rule) return rule(round, v);
        if (!v.empty() && price(v[0]) <= budget) return Round::accept({v[0].getSender().name});
        std::vector<std::string> best;
        for (std::size_t i = 0; i < v.size() && i < keep; ++i) best.push_back(v[i].getSender().name);
        return Round::iterate(best, cfp("budget " + std::to_string(budget)));
    }
    void handleInform (const ACLMessage& m) override { note("inform:" + m.getContent()); }
    void handleFailure(const ACLMessage& m) override { note("failure:" + m.getContent()); }
    void handleRefuse (const ACLMessage& m) override { note("refuse:" + m.getSender().name); }
    void handleNoAgreement(int r) override { no_agreement = r; note("sans-accord" + std::to_string(r)); }
    void handleCancelConfirmed(const ACLMessage& m) override { note("annulé:" + m.getSender().name); }
};

struct SellerSpec { std::string name; int start, step, floor; };

struct Run {
    std::string log, trace;
    std::map<std::string, int> cfps, executed;
    std::map<std::string, bool> finished;
    int no_agreement = -1;
    bool done = false;
};

static Run negotiate(const std::vector<SellerSpec>& specs, int budget, std::size_t keep, int max_rounds = 10,
                     std::function<IteratedContractNetInitiator::Round(int, const std::vector<ACLMessage>&)> rule = nullptr,
                     int cancel_at = -1, bool mute_c = false)
{
    Run out;
    std::vector<std::unique_ptr<Seller>> sellers;
    std::vector<std::unique_ptr<Node>> nodes;
    std::vector<std::string> names;
    std::unique_ptr<Mute> mute;
    for (const auto& sp : specs) {
        names.push_back(sp.name);
        if (mute_c && sp.name == "c") {
            nodes.push_back(std::make_unique<Node>(sp.name, [&](Agent* a) {
                mute = std::make_unique<Mute>(a, "c"); a->addBehaviour(mute.get());
            }));
            continue;
        }
        nodes.push_back(std::make_unique<Node>(sp.name, [&, sp](Agent* a) {
            sellers.push_back(std::make_unique<Seller>(a, sp.name, sp.start, sp.step, sp.floor, &out.trace));
            a->addBehaviour(sellers.back().get());
        }));
    }
    std::unique_ptr<Buyer> buyer;
    nodes.push_back(std::make_unique<Node>("acheteur", [&](Agent* a) {
        buyer = std::make_unique<Buyer>(a, names, budget, keep, max_rounds);
        buyer->rule = rule;
        a->addBehaviour(buyer.get());
    }));
    SimExecutor sim(options());
    for (auto& n : nodes) sim.add(*n);
    if (cancel_at >= 0) sim.schedule(at(cancel_at), [&] { buyer->cancel(); });
    sim.runUntil(at(200'000));
    out.log = buyer->log;
    out.no_agreement = buyer->no_agreement;
    out.done = buyer->done();
    for (auto& s : sellers) {
        const std::string n = s->this_agent->getAgentId().getAgentName();
        out.cfps[n] = s->cfps; out.executed[n] = s->executed; out.finished[n] = s->done();
    }
    return out;
}

static void test_rounds()
{
    std::cout << "\n--- 1. Accord dès la première ronde ---\n";
    auto r = negotiate({{"a", 90, 10, 0}, {"b", 80, 10, 0}}, 85, 2);
    same(r.log, "r1:b=80,a=90,@20 inform:livré par b@40 ", "la moins chère dans le budget est acceptée");
    check(r.done && r.cfps["a"] == 1 && r.executed["b"] == 1 && r.executed["a"] == 0,
          "une seule ronde, b exécute, a est rejeté");

    std::cout << "\n--- 2. Accord à la troisième ronde ---\n";
    r = negotiate({{"a", 100, 10, 0}, {"b", 95, 10, 0}, {"c", 120, 5, 0}}, 76, 2);
    same(r.log, "r1:b=95,a=100,c=120,@20 r2:b=85,a=90,@40 r3:b=75,a=80,@60 inform:livré par b@80 ",
         "trois rondes de 20 ms, puis le résultat");
    check(r.cfps["a"] == 3 && r.cfps["b"] == 3 && r.cfps["c"] == 1,
          "c n'est relancé qu'une fois : il n'est pas parmi les deux meilleurs");
    check(r.trace.find("a:cfp2(fipa-iterated-contract-net,budget 76)") != std::string::npos,
          "le CFP révisé porte son contenu et le protocole fipa-iterated-contract-net");
    check(r.finished["a"] && r.finished["b"] && r.finished["c"], "les trois vendeurs ont fini (rejet ou exécution)");

    std::cout << "\n--- 3. Ronde suivante vers une partie des offres ---\n";
    r = negotiate({{"a", 100, 10, 0}, {"b", 95, 10, 0}, {"c", 120, 5, 0}}, 0, 1, 2);
    same(r.log, "r1:b=95,a=100,c=120,@20 r2:b=85,@40 sans-accord2@40 ",
         "seul b est relancé ; à la ronde maximale, pas d'accord");
    check(r.cfps["a"] == 1 && r.cfps["c"] == 1 && r.finished["a"] && r.finished["c"],
          "a et c reçoivent REJECT_PROPOSAL dès la fin de la ronde 1");
    check(r.no_agreement == 2 && r.executed["b"] == 0 && r.finished["b"], "b est rejeté à la fin");
}

static void test_stops()
{
    std::cout << "\n--- 4. Arrêts ---\n";
    auto r = negotiate({{"a", 100, 10, 0}, {"b", 95, 10, 0}}, 0, 2, 3);
    same(r.log, "r1:b=95,a=100,@20 r2:b=85,a=90,@40 r3:b=75,a=80,@60 sans-accord3@60 ",
         "max_rounds = 3 : la relance demandée à la ronde 3 n'a pas lieu");
    check(r.cfps["a"] == 3 && r.finished["a"] && r.finished["b"], "tous rejetés, tous finis");

    r = negotiate({{"a", 100, 10, 0}}, 0, 1, 10,
                  [](int, const std::vector<ACLMessage>&) { return IteratedContractNetInitiator::Round::stop(); });
    same(r.log, "r1:a=100,@20 sans-accord1@20 ", "stop() : arrêt sans accord");
    check(r.finished["a"], "le vendeur reçoit REJECT_PROPOSAL");

    r = negotiate({{"a", 100, 10, 0}}, 0, 1, 10, [](int, const std::vector<ACLMessage>&) {
        ACLMessage c(Perf::CFP); c.setContent("x");
        return IteratedContractNetInitiator::Round::iterate({"inconnu"}, c);
    });
    same(r.log, "r1:a=100,@20 sans-accord1@20 ", "relance vers personne qui a proposé : arrêt");
}

static void test_partial()
{
    std::cout << "\n--- 5. Refus et silence à une ronde suivante ---\n";
    auto r = negotiate({{"a", 100, 10, 0}, {"b", 95, 30, 80}}, 50, 2, 3);
    same(r.log, "r1:b=95,a=100,@20 refuse:b@40 r2:a=90,@40 r3:a=80,@60 sans-accord3@60 ",
         "b refuse le CFP révisé (sous son plancher) ; la négociation continue avec a");
    check(r.cfps["b"] == 2 && r.finished["b"], "b a fini après son refus");

    r = negotiate({{"a", 100, 10, 0}, {"c", 0, 0, 0}}, 0, 2, 2, nullptr, -1, true);
    same(r.log, "r1:c=50,a=100,@20 r2:a=90,@1020 sans-accord2@1020 ",
         "c se tait à la ronde 2 : elle se ferme au délai des offres (1 s)");
}

static void test_cancel()
{
    std::cout << "\n--- 6. Annulation pendant la deuxième ronde ---\n";
    auto r = negotiate({{"a", 100, 10, 0}, {"c", 0, 0, 0}}, 0, 2, 5, nullptr, 500, true);
    same(r.log, "r1:c=50,a=100,@20 annulé:a@520 ",
         "CANCEL vers les invités de la ronde 2 ; a confirme, c se tait");
    check(r.done && r.finished["a"], "la négociation et le vendeur a ont fini");
}

static void test_plain()
{
    std::cout << "\n--- 7. Contract Net simple inchangé ---\n";
    struct Plain : ContractNetInitiator {
        std::string log;
        Plain(Agent* a) : ContractNetInitiator(a, "acheteur", Buyer::cfp("x"), Buyer::ids({"a", "b"}), 1000, 5000) {}
        std::vector<std::string> selectProposals(const std::vector<ACLMessage>& v) override {
            std::string best; int bp = 1 << 30;
            for (const auto& m : v) if (price(m) < bp) { bp = price(m); best = m.getSender().name; }
            return {best};
        }
        void handleInform(const ACLMessage& m) override { log += m.getContent() + "@" + std::to_string(ms(now())); }
    };
    std::string trace;
    std::unique_ptr<Seller> sa, sb; std::unique_ptr<Plain> pl;
    Node na("a", [&](Agent* a) { sa = std::make_unique<Seller>(a, "a", 90, 0, 0, &trace); a->addBehaviour(sa.get()); });
    Node nb("b", [&](Agent* a) { sb = std::make_unique<Seller>(a, "b", 80, 0, 0, &trace); a->addBehaviour(sb.get()); });
    Node nc("acheteur", [&](Agent* a) { pl = std::make_unique<Plain>(a); a->addBehaviour(pl.get()); });
    SimExecutor sim(options());
    sim.add(na); sim.add(nb); sim.add(nc);
    sim.runUntil(at(100'000));
    same(pl->log, "livré par b@40", "même déroulement qu'avant");
    check(trace.find("(fipa-contract-net,x)") != std::string::npos, "le CFP garde le protocole fipa-contract-net");
}

// -- 9. Champs du CFP révisé, retenu muet, CFP révisé incompris -------------------

/** Vendeur qui note les champs de chaque CFP reçu. */
struct Curious : Seller {
    std::string fields;
    using Seller::Seller;
    ACLMessage prepareProposal(const ACLMessage& cfp) override {
        fields += cfp.getContent() + "[" + cfp.getLanguage() + "," + cfp.getOntology() + "," +
                  cfp.getEncoding() + "," + cfp.getReplyBy() + "," +
                  cfp.getUserParameter("X-lot").value_or("-") + "," +
                  cfp.getUserParameter("X-ronde").value_or("-") + "] ";
        return Seller::prepareProposal(cfp);
    }
};

/** Acheteur dont le premier CFP porte tous les champs ; `second` est le CFP révisé. */
struct Fielded : IteratedContractNetInitiator {
    ACLMessage  second;
    std::string log;
    static ACLMessage first() {
        ACLMessage c(Perf::CFP);
        c.setContent("livrer 10 caisses");
        c.setLanguage("offres");
        c.setOntology("commerce");
        c.setEncoding("utf-8");
        c.setReplyBy("20270101T000000000Z");
        c.setUserParameter("X-lot", "7");
        return c;
    }
    Fielded(Agent* a, std::vector<std::string> sellers, ACLMessage second_)
        : IteratedContractNetInitiator(a, "acheteur", first(), Buyer::ids(sellers), 1000, 5000, 2)
        , second(std::move(second_)) {}
    Round decideRound(int round, const std::vector<ACLMessage>& offers) override {
        log += "r" + std::to_string(round) + ":" + std::to_string(offers.size()) + "@" + std::to_string(ms(now())) + " ";
        std::vector<std::string> names;
        for (const auto& o : offers) names.push_back(o.getSender().name);
        if (round == 1) return Round::iterate(names, second);
        return Round::accept({});
    }
    void handleRefuse(const ACLMessage& m) override {
        log += ACLMessage::performativeToString(m.getPerformative()) + ":" + m.getSender().name + "@" +
               std::to_string(ms(now())) + " ";
    }
};

/**
 * Vendeur écrit à la main : offre à la ronde 1, puis rejoue cette offre à
 * 100 ms (en retard d'une ronde), et ne répond à la ronde 2 qu'à 1025 ms,
 * après le délai des offres. Note ce qu'il reçoit.
 */
struct Late : Behaviour {
    std::string me, log;
    ACLMessage  first_offer, second_cfp;
    Late(Agent* a, std::string n) : Behaviour(a), me(std::move(n)) { listen(me); }
    void onStart() override { claim(messaging::MessageTemplate::forPerformatives({Perf::CFP})); }
    void offer(const ACLMessage& cfp, const std::string& content) {
        ACLMessage r = cfp.createReply(Perf::PROPOSE);
        r.setSender(AgentIdentifier{me});
        r.setContent(content);
        this_agent->transport().send(cfp.getSender().name, r);
    }
    void action() override {
        while (auto m = receive()) {
            log += ACLMessage::performativeToString(m->getPerformative()) + "@" + std::to_string(ms(now())) + " ";
            if (m->getPerformative() != Perf::CFP) continue;
            if (first_offer.getContent().empty()) {
                claim(messaging::MessageTemplate::conversation(m->getConversationId()));
                first_offer = *m;
                offer(*m, "prix 50");
            } else {
                second_cfp = *m;
            }
        }
        const auto t = ms(now());
        if (t < 100)       blockUntil(at(100));
        else if (t == 100) { offer(first_offer, "prix 50"); blockUntil(at(1025)); }   // ronde passée
        else if (t == 1025) { offer(second_cfp, "prix 1"); block(); }                 // trop tard
        else block();
    }
    bool done() override { return false; }
};

static void test_revised_cfp()
{
    std::cout << "\n--- 9. CFP révisé : champs repris, retenu muet, CFP incompris ---\n";
    auto languages = [](Agent* a) {
        a->languages().add("offres", [](const std::string& text, const std::string&) {
            return text.find("???") == std::string::npos ? std::string() : std::string("illisible");
        });
    };
    {
        // Le CFP révisé ne donne qu'un contenu, une ontologie et un X- de plus.
        ACLMessage second(Perf::CFP);
        second.setContent("budget 80");
        second.setOntology("commerce-2");
        second.setUserParameter("X-ronde", "2");
        std::unique_ptr<Curious> seller; std::unique_ptr<Fielded> buyer;
        Node na("a", [&](Agent* a) {
            languages(a);
            seller = std::make_unique<Curious>(a, "a", 100, 10, 0, nullptr);
            a->addBehaviour(seller.get());
        });
        Node nb("acheteur", [&](Agent* a) {
            buyer = std::make_unique<Fielded>(a, std::vector<std::string>{"a"}, second);
            a->addBehaviour(buyer.get());
        });
        SimExecutor sim(options());
        sim.add(na); sim.add(nb);
        sim.runUntil(at(10'000));
        same(seller->fields,
             "livrer 10 caisses[offres,commerce,utf-8,20270101T000000000Z,7,-] "
             "budget 80[offres,commerce-2,utf-8,20270101T000000000Z,7,2] ",
             "le CFP révisé reprend langue, encodage, :reply-by et X- du premier ; ce qu'il donne est gardé");
        same(buyer->log, "r1:1@20 r2:1@40 ", "deux rondes");
    }
    {
        // b ne comprend pas le CFP révisé : NOT_UNDERSTOOD, et il finit.
        ACLMessage second(Perf::CFP);
        second.setContent("budget ???");
        std::unique_ptr<Curious> sa, sb; std::unique_ptr<Fielded> buyer;
        Node na("a", [&](Agent* a) {
            sa = std::make_unique<Curious>(a, "a", 100, 10, 0, nullptr); a->addBehaviour(sa.get());
        });
        Node nbb("b", [&](Agent* a) {
            languages(a);
            sb = std::make_unique<Curious>(a, "b", 90, 10, 0, nullptr); a->addBehaviour(sb.get());
        });
        Node nb("acheteur", [&](Agent* a) {
            buyer = std::make_unique<Fielded>(a, std::vector<std::string>{"a", "b"}, second);
            a->addBehaviour(buyer.get());
        });
        SimExecutor sim(options());
        sim.add(na); sim.add(nbb); sim.add(nb);
        sim.runUntil(at(10'000));
        same(buyer->log, "r1:2@20 not-understood:b@40 r2:1@40 ",
             "CFP révisé incompris : NOT_UNDERSTOOD, comme au premier CFP");
        check(sb->cfps == 1 && sb->done(), "b n'a pas vu le CFP incompris, et il a fini");
        check(sa->cfps == 2 && sa->done(), "a, sans langue enregistrée, a répondu aux deux rondes et fini");
    }
    {
        // c est retenu pour la ronde 2 et n'y répond pas à temps.
        std::unique_ptr<Seller> sa; std::unique_ptr<Late> late; std::unique_ptr<Buyer> buyer;
        Node na("a", [&](Agent* a) {
            sa = std::make_unique<Seller>(a, "a", 100, 10, 0, nullptr); a->addBehaviour(sa.get());
        });
        Node nc("c", [&](Agent* a) { late = std::make_unique<Late>(a, "c"); a->addBehaviour(late.get()); });
        Node nb("acheteur", [&](Agent* a) {
            buyer = std::make_unique<Buyer>(a, std::vector<std::string>{"a", "c"}, 0, 2, 2);
            buyer->rule = [](int round, const std::vector<ACLMessage>& v) {
                using Round = IteratedContractNetInitiator::Round;
                if (round == 1) return Round::iterate({"a", "c"}, Buyer::cfp("budget 0"));
                return Round::accept({v.front().getSender().name});
            };
            a->addBehaviour(buyer.get());
        });
        SimExecutor sim(options());
        sim.add(na); sim.add(nc); sim.add(nb);
        sim.runUntil(at(10'000));
        same(buyer->log, "r1:c=50,a=100,@20 r2:a=90,@1020 inform:livré par a@1040 ",
             "l'offre rejouée de la ronde 1 n'est pas comptée à la ronde 2 ; l'offre trop tardive est ignorée");
        same(late->log, "cfp@10 cfp@30 reject-proposal@1030 ",
             "c, retenu puis muet, reçoit REJECT_PROPOSAL à la fin de la ronde");
        check(buyer->done() && sa->executed == 1, "la négociation finit, a exécute la tâche une fois");
    }
}

static std::string two_at_once()
{
    std::string trace;
    std::vector<std::unique_ptr<Seller>> sellers;
    std::unique_ptr<Buyer> b1, b2;
    auto seller = [&](const std::string& n, int p) {
        return std::make_unique<Node>(n, [&, n, p](Agent* a) {
            sellers.push_back(std::make_unique<Seller>(a, n, p, 10, 0, &trace));
            a->addBehaviour(sellers.back().get());
        });
    };
    auto s1 = seller("a", 100), s2 = seller("b", 90), s3 = seller("c", 70), s4 = seller("d", 60);
    Node n1("acheteur1", [&](Agent* a) {
        b1 = std::make_unique<Buyer>(a, std::vector<std::string>{"a", "b"}, 75, 2, 10, "acheteur1");
        a->addBehaviour(b1.get());
    });
    Node n2("acheteur2", [&](Agent* a) {
        b2 = std::make_unique<Buyer>(a, std::vector<std::string>{"c", "d"}, 45, 2, 10, "acheteur2");
        a->addBehaviour(b2.get());
    });
    SimExecutor sim(options());
    sim.add(*s1); sim.add(*s2); sim.add(*s3); sim.add(*s4); sim.add(n1); sim.add(n2);
    sim.runUntil(at(100'000));
    return b1->log + "| " + b2->log;
}

// -- :reply-by absolu du premier CFP, déjà passé à la ronde suivante --------------

static void test_past_reply_by()
{
    std::cout << "\n--- 10. :reply-by absolu : pas repris par une ronde une fois passé ---\n";
    struct Shop : ContractNetParticipant {
        int cfps = 0; std::string log;
        Shop(Agent* a) : ContractNetParticipant(a, "a", 60000) {}
        ACLMessage prepareProposal(const ACLMessage& cfp) override {
            ++cfps;
            log += "cfp@" + std::to_string(ms(now())) + "[" + cfp.getReplyBy() + "] ";
            ACLMessage r(Perf::PROPOSE);
            r.setContent("prix " + std::to_string(100 - 10 * cfps));
            return r;
        }
        ACLMessage executeTask(const ACLMessage&) override { ACLMessage r(Perf::INFORM); r.setContent("ok"); return r; }
    };
    struct Client : IteratedContractNetInitiator {
        std::string log;
        static ACLMessage first(const std::string& by) {
            ACLMessage c(Perf::CFP); c.setContent("x"); c.setReplyBy(by); return c;
        }
        Client(Agent* a, const std::string& by)
            : IteratedContractNetInitiator(a, "acheteur", first(by),
                  {AgentIdentifier{"a"}, AgentIdentifier{"fantome"}}, 1000, 5000, 3) {}
        Round decideRound(int round, const std::vector<ACLMessage>& offers) override {
            log += "r" + std::to_string(round) + ":" + std::to_string(offers.size()) + "@" + std::to_string(ms(now())) + " ";
            std::vector<std::string> names;
            for (const auto& o : offers) names.push_back(o.getSender().name);
            if (round < 2) { ACLMessage c(Perf::CFP); c.setContent("moins cher"); return Round::iterate(names, c); }
            return Round::accept(names);
        }
        void handleInform(const ACLMessage&) override { log += "inform@" + std::to_string(ms(now())) + " "; }
        void handleNoAgreement(int r) override { log += "sans-accord" + std::to_string(r) + "@" + std::to_string(ms(now())) + " "; }
    };
    auto run = [](const std::string& by, std::string& shop_log) {
        Shop* shop = nullptr; Client* client = nullptr;
        Node na("a", [&](Agent* a) { a->addBehaviour(shop = new Shop(a)); });
        Node nb("acheteur", [&](Agent* a) { a->addBehaviour(client = new Client(a, by)); });
        SimExecutor sim(options());
        sim.add(na); sim.add(nb);
        sim.runUntil(at(100000));
        shop_log = shop->log;
        return client->log;
    };
    std::string shop;
    // Date absolue (500 ms de l'époque de la simulation) : "fantome" ne répond
    // pas, la première ronde finit à 500 ms. La date est alors passée : la
    // deuxième ronde ne la reprend pas et a le délai des offres.
    same(run("19700101T000000500Z", shop), "r1:1@500 r2:1@520 inform@540 ",
         "date absolue passée : la ronde suivante se tient quand même");
    same(shop, "cfp@10[19700101T000000500Z] cfp@510[] ", "le CFP révisé ne porte plus la date passée");
    // Date relative : elle se compte de nouveau à chaque ronde, elle reste reprise.
    same(run("+00000000T000000500", shop), "r1:1@500 r2:1@520 inform@540 ",
         "date relative : reprise, comptée de nouveau");
    same(shop, "cfp@10[+00000000T000000500] cfp@510[+00000000T000000500] ", "le CFP révisé la porte encore");
}

static void test_concurrent()
{
    std::cout << "\n--- 8. Deux négociations en même temps ---\n";
    const std::string a = two_at_once();
    same(a, "r1:b=90,a=100,@20 r2:b=80,a=90,@40 r3:b=70,a=80,@60 inform:livré par b@80 "
            "| r1:d=60,c=70,@20 r2:d=50,c=60,@40 r3:d=40,c=50,@60 inform:livré par d@80 ",
         "chaque négociation suit ses propres rondes");
    check(two_at_once() == a, "trace identique d'un lancement à l'autre");
}

int main()
{
    std::cout << "=== test_iterated_contract_net ===\n";
    test_rounds();
    test_stops();
    test_partial();
    test_cancel();
    test_plain();
    test_concurrent();
    test_revised_cfp();
    test_past_reply_by();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
