/*
 * test_fipa_management.cpp - DF et AMS par messages FIPA (SC00023K)
 *
 * Tout en simulation (SimExecutor, 1 ms par trajet), avec les annuaires en
 * mémoire :
 *   - ontologie : écriture, lecture, comparaison à un modèle, dates ;
 *   - correspondance avec les lignes du protocole texte ;
 *   - DF : register, search, modify, deregister, durée de vie, agent mort,
 *     abonnement ;
 *   - AMS : search, changement d'état qui suspend vraiment l'agent, refus
 *     d'un agent non autorisé, register, deregister, get-description ;
 *   - le fichier tests/data/fipa-agent-management/examples.txt, joué en
 *     entier : contenus de demandes et réponses attendues.
 *
 * GAGENT_FIPA_PRINT=1 : affiche les réponses obtenues au format du fichier.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/fipa/Agents.hpp>
#include <gagent/fipa/Client.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <csignal>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

using namespace gagent;
using namespace std::chrono_literals;
using P = ACLMessage::Performative;

#ifndef GAGENT_SOURCE_DIR
#error "GAGENT_SOURCE_DIR doit être défini par CMake"
#endif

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
static std::int64_t ms(time::TimePoint t) { return time::toMicros(t) / 1000; }
static time::TimePoint at(std::int64_t t_ms) { return time::fromMicros(t_ms * 1000); }

// -- Agents de test ---------------------------------------------------------------

/** Exécute chaque étape à son instant virtuel, sur le thread de l'agent. */
struct Script : Behaviour {
    std::vector<std::pair<std::int64_t, std::function<void()>>> steps;
    std::size_t next = 0;
    using Behaviour::Behaviour;
    void action() override {
        while (next < steps.size() && ms(now()) >= steps[next].first) steps[next++].second();
        if (next < steps.size()) blockUntil(at(steps[next].first));
    }
    bool done() override { return next >= steps.size(); }
};

/** Compte ses réveils : un toutes les 10 ms tant que l'agent n'est pas suspendu. */
struct Heart : Behaviour {
    int& beats;
    Heart(Agent* a, int& n) : Behaviour(a), beats(n) {}
    void action() override { ++beats; block(10ms); }
    bool done() override { return false; }
};

class Node : public Agent {
public:
    using Setup = std::function<void(Agent*)>;
    explicit Node(std::string name, Setup s = nullptr) : s_(std::move(s)) { setAgentName(name); }
    void setup() override { if (s_) s_(this); }
    /** Étape à jouer à t_ms ; avant sim.add(). */
    void at_ms(std::int64_t t_ms, std::function<void()> fn) { pending_.emplace_back(t_ms, std::move(fn)); }
    void install() {
        auto* s = new Script(this);
        s->steps = pending_;
        addBehaviour(s);
    }
private:
    Setup s_;
    std::vector<std::pair<std::int64_t, std::function<void()>>> pending_;
};

static SimExecutor::Options options()
{
    SimExecutor::Options o;
    o.seed = 7;
    o.default_link.delay = laws::constant(1ms);
    return o;
}

static std::string names(const std::vector<fipa::DfAgentDescription>& agents)
{
    std::string out;
    for (const auto& a : agents) out += (out.empty() ? "" : ",") + fipa::localName(a.name.name);
    return out;
}
static std::string outcome(const fipa::Error& e) { return e ? e.toString() : "ok"; }
/** Le terme SL écrit dans `text` (lu comme l'argument d'un prédicat). */
static sl::Node term(const std::string& text) { return sl::single("((v " + text + "))")->children.at(0); }

// -- Ontologie ----------------------------------------------------------------------

static void test_ontology()
{
    std::cout << "\n--- Ontologie ---\n";
    auto d = fipa::DfAgentDescription::of("alice")
                 .skill("aller-vers", {{"effet", "(pres ?x)"}, {"vitesse", "3"}})
                 .language("fipa-sl").language("kif").language("fipa-sl")
                 .ontology("logistique").protocol("fipa-request");
    fipa::ServiceDescription s;
    s.name = "mon service"; s.type = "transport"; s.languages = {"fipa-sl"};
    s.properties.push_back(fipa::Property{"charge", sl::integer(40)});
    d.service(s);
    const std::string text = sl::print(fipa::toSl(d));
    same(text,
         "(df-agent-description :name (agent-identifier :name alice) :services (set "
         "(service-description :name aller-vers :type skill :properties (set "
         "(property :name effet :value \"(pres ?x)\") (property :name vitesse :value \"3\"))) "
         "(service-description :name \"mon service\" :type transport :languages (set fipa-sl) "
         ":properties (set (property :name charge :value 40)))) "
         ":protocols (set fipa-request) :ontologies (set logistique) :languages (set fipa-sl kif))",
         "description écrite en SL, listes sans doublon");

    fipa::DfAgentDescription back;
    fipa::Error why;
    check(fipa::read(term(text), back, &why) && sl::print(fipa::toSl(back)) == text,
          "relue puis réécrite : même texte");
    check(back.services.size() == 2 && back.find("aller-vers") &&
          back.find("aller-vers")->property("vitesse") == std::string("3") &&
          back.find("mon service")->property("charge") == std::string("40"),
          "compétences et propriétés relues");

    auto bad = [&](const std::string& t) {
        fipa::DfAgentDescription x;
        fipa::Error e;
        return fipa::read(term(t), x, &e) ? std::string("accepté") : e.toString();
    };
    same(bad("(df-agent-description :couleur rouge)"),
         "(unexpected-parameter df-agent-description couleur)", "paramètre inconnu");
    same(bad("(df-agent-description :languages fipa-sl)"),
         "(unrecognised-parameter-value df-agent-description languages)", "liste attendue");
    same(bad("(df-agent-description :services (set (service-description :properties (set (property :name k)))))"),
         "(missing-parameter property value)", "propriété sans valeur");
    same(bad("(ams-agent-description :name (agent-identifier :name a))"),
         "(unexpected-argument ams-agent-description)", "autre objet");

    // Modèles
    fipa::DfAgentDescription m;
    check(fipa::matches(m, d), "modèle vide : tout agent correspond");
    m.skill("aller-vers");
    m.services[0].set("vitesse", "3");
    m.languages = {"kif", "fipa-sl"};
    check(fipa::matches(m, d), "service, propriété et langues contenus");
    m.languages.push_back("pddl");
    check(!fipa::matches(m, d), "une langue de trop : ne correspond pas");
    m.languages.clear();
    m.services[0].set("vitesse", "4");
    check(!fipa::matches(m, d), "propriété de valeur différente : ne correspond pas");
    m.services[0].properties.clear();
    m.services[0].properties.push_back(fipa::Property{"vitesse", sl::integer(3)});
    check(fipa::matches(m, d), "3 et \"3\" : même valeur de propriété");

    // Dates
    same(fipa::leaseIn(10s), "+00000000T000010000", "durée de 10 s");
    same(fipa::leaseIn(std::chrono::hours(24 * 40) + 1500ms), "+00000110T000001500", "durée de 40 jours");
    same(fipa::leaseAt(1797675300123LL), "20261219T101500123Z", "date absolue");
    check(fipa::leaseDeadlineMs("20261219T101500123Z") == 1797675300123LL, "date absolue relue");
    check(!fipa::leaseDeadlineMs("demain") && !fipa::leaseDeadlineMs("20261319T101500123Z"),
          "date mal formée refusée");

    // Réponses
    const sl::Node act = fipa::action("df", "register", {fipa::toSl(fipa::DfAgentDescription::of("a"))});
    same(fipa::agreeContent(act),
         "((action (agent-identifier :name df) (register (df-agent-description :name (agent-identifier :name a)))) true)",
         "contenu d'un AGREE");
    same(fipa::errorContent(&act, fipa::Error::failure("already-registered")),
         "((action (agent-identifier :name df) (register (df-agent-description :name (agent-identifier :name a)))) already-registered)",
         "contenu d'un FAILURE");
    ACLMessage refuse(P::REFUSE);
    refuse.setContent(fipa::errorContent(&act, fipa::Error::refuse("missing-parameter", {"df-agent-description", "name"})));
    const auto r = fipa::readReply(refuse);
    check(r.error.kind == fipa::Error::Kind::Refuse && r.error.name == "missing-parameter" &&
          r.error.arguments == std::vector<std::string>{"df-agent-description", "name"}, "REFUSE relu");
}

// -- Lignes du protocole texte ---------------------------------------------------------

static void test_rows()
{
    std::cout << "\n--- Correspondance avec le protocole texte ---\n";
    auto d = fipa::DfAgentDescription::of("alice")
                 .skill("aller-vers", {{"effet", "(pres ?x)"}})
                 .language("fipa-sl").language("kif").ontology("logistique");
    d.services[0].languages = {"fipa-sl", "pddl"};
    fipa::ServiceDescription odd;
    odd.name = "mon service"; odd.type = ""; odd.ownership = "labo 3";
    odd.properties.push_back(fipa::Property{"charge", sl::integer(40)});
    d.service(odd);

    const auto rows = fipa::toRows(d);
    check(rows.size() == 3 && rows[0].type == "skill" && rows[0].serviceName == "aller-vers" &&
          rows[0].language == "fipa-sl" && rows[0].properties.at("effet") == "(pres ?x)",
          "un service : une ligne, première langue, propriétés");
    check(rows[0].properties.at("fipa:languages") == "(set fipa-sl pddl)", "liste entière dans fipa:languages");
    check(rows[1].serviceName == "mon%20service" && rows[1].type == "-" &&
          rows[1].properties.at("fipa:name") == "mon service" && rows[1].properties.at("fipa:ownership") == "labo 3",
          "nom avec espace : un mot sur la ligne, le vrai nom en propriété");
    check(rows[2].type == std::string(fipa::ENTRY_TYPE) && rows[2].properties.at("languages") == "(set fipa-sl kif)",
          "listes de l'agent : ligne fipa-agent-description");

    // Avec des lignes venues du protocole texte.
    auto all = rows;
    platform::ServiceInfo text{"bob", "planning", "planificateur", "pddl", "logistique", "fipa-request", "-", {{"v", "2"}}};
    all.push_back(text);
    all.push_back(platform::ServiceInfo{"bob", "content-language", "kif", "kif", "-", "-", "-", {}});
    const auto entries = fipa::fromRows(all);
    const auto& a = entries.at("alice");
    same(sl::print(fipa::toSl(a.description)), sl::print(fipa::toSl(d)), "aller et retour par les lignes");
    check(a.registered && a.own_rows.size() == 3, "inscrit par FIPA, trois lignes à lui");
    const auto& b = entries.at("bob");
    check(!b.registered && b.own_rows.empty() && b.description.languages == std::vector<std::string>{"kif"},
          "ligne content-language : une langue de l'agent");
    check(b.description.services.size() == 1 && b.description.services[0].languages == std::vector<std::string>{"pddl"} &&
          b.description.services[0].ontologies == std::vector<std::string>{"logistique"} &&
          b.description.services[0].property("v") == std::string("2") && b.description.services[0].ownership.empty(),
          "ligne du protocole texte : un service à une langue, une ontologie");
}

// -- DF ------------------------------------------------------------------------------

static void test_df()
{
    std::cout << "\n--- DF : inscrire, chercher, modifier, durée de vie, agent mort ---\n";
    // Sans instance : la plateforme porte le nom de la machine.
    ::unsetenv("GAGENT_INSTANCE");
    char host[256] = {0};
    ::gethostname(host, sizeof(host) - 1);
    const std::string here = host[0] ? host : "localhost";
    same(fipa::platformName(), here, "sans GAGENT_INSTANCE : la plateforme porte le nom de la machine");

    auto dir = std::make_shared<fipa::MemoryDfDirectory>();
    bool alice_dead = false;
    dir->setAlive([&](const std::string& n) { return !(alice_dead && n == "alice"); });

    fipa::DfAgent df(dir);
    Node alice("alice"), bob("bob"), carol("carol"), erin("erin"), stranger("alice@ailleurs");
    std::map<std::string, std::string> got;        // étape -> issue
    std::vector<std::string> news;                 // notifications reçues par carol
    fipa::DfAgentDescription found_alice;
    protocols::SubscribeInitiator* subscription = nullptr;

    auto note = [&](const std::string& step) {
        return [&got, step](const fipa::DfResult& r) {
            got[step] = r.ok() ? "ok " + names(r.agents) : outcome(r.error);
        };
    };
    fipa::DfAgentDescription go_near;
    go_near.skill("aller-vers");

    // carol : abonnée aux agents qui savent "aller-vers", puis cherche.
    carol.at_ms(5, [&] {
        subscription = fipa::FipaDF(&carol, "carol").subscribe(go_near,
            [&](const std::vector<fipa::DfAgentDescription>& agents) {
                for (const auto& a : agents)
                    news.push_back(std::to_string(ms(time::currentClock().now())) + " " + fipa::localName(a.name.name) +
                                   " " + std::to_string(a.services.size()));
            });
    });
    alice.at_ms(10, [&] {
        fipa::FipaDF(&alice, "alice").registerAgent(
            fipa::DfAgentDescription::of("alice")
                .skill("aller-vers", {{"effet", "(pres ?x)"}, {"vitesse", "3"}})
                .skill("saisir")
                .language("fipa-sl").language("kif").ontology("logistique")
                .protocol("fipa-request").protocol("fipa-contract-net"),
            note("alice register"));
    });
    alice.at_ms(20, [&] {
        fipa::FipaDF(&alice, "alice").registerAgent(fipa::DfAgentDescription::of("alice"), note("alice again"));
    });
    bob.at_ms(30, [&] {
        fipa::FipaDF(&bob, "bob").registerAgent(
            fipa::DfAgentDescription::of("bob").skill("aller-vers").language("fipa-sl").lease(1s),
            note("bob register"));
    });
    carol.at_ms(40, [&] {
        fipa::FipaDF f(&carol, "carol");
        f.search(go_near, [&](const fipa::DfResult& r) {
            got["search skill"] = names(r.agents);
            for (const auto& a : r.agents) if (fipa::localName(a.name.name) == "alice") found_alice = a;
        });
        fipa::DfAgentDescription m;
        m.languages = {"kif", "fipa-sl"};
        f.search(m, note("search languages"));
        m = fipa::DfAgentDescription();
        m.skill("aller-vers", {{"vitesse", "3"}});
        f.search(m, note("search property"));
        f.search(fipa::DfAgentDescription(), note("search one"), fipa::SearchConstraints());
        f.search(fipa::DfAgentDescription(), note("search all"), fipa::SearchConstraints::all());
        m = fipa::DfAgentDescription();
        m.skill("voler");
        f.search(m, note("search none"));
        f.search(fipa::DfAgentDescription::of(fipa::globalName("alice")), note("global name"));
        f.search(fipa::DfAgentDescription::of("alice@ailleurs"), note("other platform"));
    });
    // Le protocole texte, à côté : deux services inscrits sans passer par df.
    carol.at_ms(50, [&] {
        dir->put(platform::ServiceInfo{"dave", "skill", "soulever", "pddl", "-", "-", "-", {{"charge", "40"}}}, 0);
        dir->put(platform::ServiceInfo{"frank", "skill", "aller-vers", "fipa-sl", "-", "-", "-", {}}, 0);
    });
    carol.at_ms(60, [&] {
        fipa::DfAgentDescription m;
        m.skill("soulever", {{"charge", "40"}});
        m.services[0].languages = {"pddl"};
        fipa::FipaDF(&carol, "carol").search(m, note("search text"));
    });
    alice.at_ms(70, [&] {
        fipa::FipaDF f(&alice, "alice");
        f.modify(fipa::DfAgentDescription::of("alice")
                     .skill("aller-vers", {{"vitesse", "5"}}).skill("pousser").language("fipa-sl"),
                 note("alice modify"));
        f.modify(fipa::DfAgentDescription::of("zed").skill("rien"), note("modify unknown"));
    });
    erin.at_ms(85, [&] {
        fipa::FipaDF(&erin, "erin").registerAgent(fipa::DfAgentDescription::of("erin").skill("trier"), note("erin register"));
    });
    erin.at_ms(90, [&] { fipa::FipaDF(&erin, "erin").deregisterAgent(note("erin deregister")); });
    erin.at_ms(95, [&] { fipa::FipaDF(&erin, "erin").deregisterAgent(note("erin deregister again")); });
    carol.at_ms(100, [&] {
        fipa::DfAgentDescription m;
        m.skill("pousser");
        fipa::FipaDF f(&carol, "carol");
        f.search(m, note("search after modify"));
        m = fipa::DfAgentDescription();
        m.skill("saisir");
        f.search(m, note("search old skill"));
        m = fipa::DfAgentDescription();
        m.skill("trier");
        f.search(m, note("search erin"));
    });
    // Droits : seul l'agent (ou la plateforme) retire ou change son inscription.
    erin.at_ms(110, [&] {
        fipa::FipaDF f(&erin, "erin");
        f.modify(fipa::DfAgentDescription::of("alice").skill("voler"), note("erin modifies alice"));
        f.deregisterAgent(note("erin removes alice"), "alice");
    });
    stranger.at_ms(120, [&] {
        fipa::FipaDF(&stranger, "alice@ailleurs").deregisterAgent(note("stranger removes alice"), "alice");
    });
    carol.at_ms(150, [&] {
        fipa::DfAgentDescription m;
        m.skill("pousser");
        fipa::FipaDF(&carol, "carol").search(m, note("search after attempts"));
    });
    carol.at_ms(1500, [&] { fipa::FipaDF(&carol, "carol").search(go_near, note("search after lease")); });
    carol.at_ms(2100, [&] { fipa::FipaDF(&carol, "carol").search(go_near, note("search after death")); });
    carol.at_ms(2500, [&] { subscription->cancel(); });
    erin.at_ms(2600, [&] {
        fipa::FipaDF(&erin, "erin").registerAgent(fipa::DfAgentDescription::of("erin").skill("aller-vers"), note("erin late"));
    });
    // Personne ne répond : le délai.
    erin.at_ms(2700, [&] {
        fipa::FipaDF(&erin, "erin", "absent", 200).search(go_near, note("timeout"));
    });

    std::vector<platform::ServiceInfo> text_view;
    {
        SimExecutor sim(options());
        sim.add(df);
        for (Node* n : {&alice, &bob, &carol, &erin, &stranger}) { n->install(); sim.add(*n); }
        sim.schedule(at(45), [&] { text_view = *dir->rows(); });
        sim.kill(alice, at(2000));
        sim.schedule(at(2000), [&] { alice_dead = true; });
        sim.runUntil(at(4000));
    }

    same(got["alice register"], "ok ", "register : INFORM done");
    same(got["alice again"], "already-registered", "second register : FAILURE already-registered");
    same(got["bob register"], "ok ", "register avec durée de vie");
    same(got["search skill"], "alice,bob", "une recherche rend les agents qui ont la compétence");
    check(found_alice.services.size() == 2 && found_alice.find("aller-vers") &&
          found_alice.find("aller-vers")->property("effet") == std::string("(pres ?x)") &&
          found_alice.find("aller-vers")->property("vitesse") == std::string("3") && found_alice.find("saisir") &&
          found_alice.languages == std::vector<std::string>{"fipa-sl", "kif"} &&
          found_alice.protocols == std::vector<std::string>{"fipa-request", "fipa-contract-net"} &&
          found_alice.ontologies == std::vector<std::string>{"logistique"},
          "avec toutes ses compétences, leurs propriétés, et les listes de l'agent");
    same(found_alice.name.name, "alice@" + here, "l'agent est rendu sous son nom global, nom@plateforme");
    same(got["global name"] + "|" + got["other platform"],
         "ok alice|(unrecognised-parameter-value df-agent-description name)",
         "nom global de notre plateforme accepté, nom d'une autre plateforme refusé");
    same(got["search languages"], "ok alice", "recherche par deux langues : seul alice les a toutes");
    same(got["search property"], "ok alice", "recherche par propriété d'un service");
    same(got["search one"], "ok alice", "max-results absent : un seul résultat");
    same(got["search all"], "ok alice,bob", "max-results négatif : tous");
    same(got["search none"], "ok ", "aucun agent : suite vide");

    bool row = false, entry = false;
    for (const auto& r : text_view) {
        row = row || (r.agentName == "alice" && r.type == "skill" && r.serviceName == "aller-vers" &&
                      r.properties.count("effet") && r.properties.at("vitesse") == "3");
        entry = entry || (r.agentName == "alice" && r.type == std::string(fipa::ENTRY_TYPE));
    }
    check(row && entry, "inscrit par FIPA : visible dans les lignes du protocole texte");
    same(got["search text"], "ok dave", "inscrit par le protocole texte : trouvé par une recherche FIPA");

    same(got["alice modify"], "ok ", "modify : INFORM done");
    same(got["modify unknown"], "not-registered", "modify d'un agent non inscrit : FAILURE not-registered");
    same(got["search after modify"], "ok alice", "nouvelle compétence trouvée");
    same(got["search old skill"], "ok ", "ancienne compétence retirée");
    same(got["erin register"] + "|" + got["erin deregister"] + "|" + got["erin deregister again"],
         "ok |ok |not-registered", "deregister, puis FAILURE not-registered");
    same(got["search erin"], "ok ", "agent retiré : introuvable");
    same(got["erin modifies alice"] + "|" + got["erin removes alice"], "unauthorised|unauthorised",
         "modify et deregister de l'inscription d'un autre agent : REFUSE unauthorised");
    same(got["stranger removes alice"], "unauthorised",
         "alice@ailleurs n'est pas alice : REFUSE unauthorised");
    same(got["search after attempts"], "ok alice", "l'inscription d'alice est intacte");
    same(got["search after lease"], "ok alice,frank", "durée de vie écoulée : bob n'est plus rendu");
    same(got["search after death"], "ok frank", "agent mort : alice n'est plus rendue");
    same(got["timeout"], "timeout", "pas de réponse : délai dépassé");

    // Notifications : arrivée, changement, départ ; chacune "instant agent services".
    auto told = [&](const std::string& who, int services, std::int64_t from, std::int64_t to) {
        for (const auto& n : news) {
            const auto sp = n.find(' ');
            const std::int64_t t = std::stoll(n.substr(0, sp));
            if (t >= from && t <= to && n.substr(sp + 1) == who + " " + std::to_string(services)) return true;
        }
        return false;
    };
    check(told("alice", 2, 10, 20), "abonné prévenu de l'inscription d'alice, aussitôt");
    check(told("bob", 1, 30, 40), "puis de celle de bob");
    check(told("frank", 1, 50, 310), "d'un service inscrit par le protocole texte, à la relecture");
    check(told("alice", 2, 70, 80), "d'un modify");
    check(told("bob", 0, 1030, 1300), "de la fin d'une durée de vie : description réduite au nom");
    check(told("alice", 0, 2000, 2300), "de la mort d'un agent");
    check(!told("dave", 1, 0, 4000), "pas d'un agent qui ne correspond pas au modèle");
    check(!told("erin", 1, 2500, 4000) && got["erin late"] == "ok ", "plus rien après CANCEL");
    if (g_fail) for (const auto& n : news) std::cout << "    notification : " << n << "\n";
}

// -- DF : abonné disparu ---------------------------------------------------------------

static void test_dead_subscriber()
{
    std::cout << "\n--- DF : l'abonnement d'un agent disparu est retiré ---\n";
    auto dir = std::make_shared<fipa::MemoryDfDirectory>();
    auto reg = std::make_shared<fipa::MemoryAmsDirectory>();
    fipa::DfAgent::Options o;
    o.registry = reg;
    fipa::DfAgent df(dir, o);
    Node alice("alice"), bob("bob"), carol("carol"), dave("dave");
    reg->add(carol, "sim://carol");
    reg->add(dave, "sim://dave");
    std::vector<std::string> carol_news, dave_news;
    fipa::DfAgentDescription model;
    model.skill("porte");
    auto subscribe = [&](Node& who, const std::string& name, std::vector<std::string>& news) {
        who.at_ms(5, [&who, name, &news, model] {
            fipa::FipaDF(&who, name).subscribe(model, [&news](const std::vector<fipa::DfAgentDescription>& agents) {
                for (const auto& a : agents)
                    news.push_back(std::to_string(ms(time::currentClock().now())) + " " + fipa::localName(a.name.name));
            });
        });
    };
    subscribe(carol, "carol", carol_news);
    subscribe(dave, "dave", dave_news);
    alice.at_ms(100, [&] {
        fipa::FipaDF(&alice, "alice").registerAgent(fipa::DfAgentDescription::of("alice").skill("porte"));
    });
    bob.at_ms(1000, [&] {
        fipa::FipaDF(&bob, "bob").registerAgent(fipa::DfAgentDescription::of("bob").skill("porte"));
    });
    {
        SimExecutor sim(options());
        sim.add(df);
        for (Node* n : {&alice, &bob, &carol, &dave}) { n->install(); sim.add(*n); }
        // carol quitte le registre sans CANCEL ; son agent tourne encore, et
        // recevrait donc toute notification envoyée.
        sim.schedule(at(500), [&] { reg->remove("carol"); });
        sim.runUntil(at(2000));
    }
    auto text = [](const std::vector<std::string>& v) {
        std::string out;
        for (const auto& n : v) out += n + " ";
        return out;
    };
    same(text(carol_news), "102 alice ", "carol, partie du registre à 500 ms, n'est plus prévenue ensuite");
    same(text(dave_news), "102 alice 1002 bob ", "dave, toujours au registre, reste abonné");

    // Un abonné connu par son nom global (erin@labo) est au registre sous son
    // nom court : il reste abonné. Celui d'une autre plateforme, que le
    // registre ne connaît pas, n'est pas retiré non plus.
    auto dir2 = std::make_shared<fipa::MemoryDfDirectory>();
    auto reg2 = std::make_shared<fipa::MemoryAmsDirectory>();
    fipa::DfAgent::Options o2;
    o2.registry = reg2;
    o2.platform = "labo";
    fipa::DfAgent df2(dir2, o2);
    Node erin("erin@labo"), frank("frank@ailleurs"), gina("gina");
    reg2->add("erin", "sim://erin");
    reg2->add("gina", "sim://gina");
    std::vector<std::string> erin_news, frank_news;
    subscribe(erin, "erin@labo", erin_news);
    subscribe(frank, "frank@ailleurs", frank_news);
    gina.at_ms(1000, [&] {
        fipa::FipaDF(&gina, "gina").registerAgent(fipa::DfAgentDescription::of("gina").skill("porte"));
    });
    {
        SimExecutor sim(options());
        sim.add(df2);
        for (Node* n : {&erin, &frank, &gina}) { n->install(); sim.add(*n); }
        sim.runUntil(at(2000));
    }
    same(text(erin_news), "1002 gina ", "abonné au nom global, inscrit sous son nom court : gardé");
    same(text(frank_news), "1002 gina ", "abonné d'une autre plateforme : gardé");

    // Contrôle d'un pid avant un signal d'état : le signal ne part que si
    // /proc confirme que le pid est encore celui du processus inscrit (même
    // date de démarrage) et que ce processus attend le signal.
    const std::string base   = "/tmp/gagent-test-proc-" + std::to_string(::getpid());
    const std::string status = base + "-status", stat = base + "-stat";
    // Champ 22 de /proc/<pid>/stat : la date de démarrage. Le nom du
    // processus (entre parenthèses) peut contenir des espaces.
    auto write_stat = [&](unsigned long long start) {
        std::ofstream f(stat);
        f << "4242 (mon agent) S 1 4242 4242 0 -1 4194304 100 0 0 0 1 2 0 0 20 0 3 0 " << start
          << " 1000000 200 18446744073709551615\n";
    };
    auto write_status = [&](const std::string& masks) {
        std::ofstream f(status);
        f << "Name:\tagent\n" << masks;
    };
    const std::string listening = "SigBlk:\t0000000000000000\nSigCgt:\t0000000400000000\n";   // signal 35
    using fipa::SignalTarget;

    write_status(listening);
    check(fipa::signalExpected(status, 35) && !fipa::signalExpected(status, 36),
          "/proc lisible : seul un signal attendu par le processus est envoyé");
    write_stat(777);
    check(fipa::checkSignalTarget(777, stat, status, 35) == SignalTarget::Confirmed,
          "/proc confirme (même date de démarrage, signal attendu) : le signal part");
    check(fipa::checkSignalTarget(777, stat, status, 36) == SignalTarget::NotListening,
          "même processus qui n'attend pas ce signal : refusé, l'inscription reste");
    write_stat(990);
    check(fipa::checkSignalTarget(777, stat, status, 35) == SignalTarget::PidReused,
          "pid repris par un autre processus (autre date de démarrage) : pas de signal, même s'il l'attend");
    check(fipa::checkSignalTarget(0, stat, status, 35) == SignalTarget::Unverified,
          "date de démarrage inconnue à l'inscription : rien n'est confirmé, pas de signal");
    write_stat(777);
    write_status("");
    check(!fipa::signalExpected(status, 35)
              && fipa::checkSignalTarget(777, stat, status, 35) == SignalTarget::Unverified,
          "état sans masques de signaux : pas de signal");
    ::unlink(status.c_str());
    ::unlink(stat.c_str());
    check(!fipa::signalExpected(status, 35)
              && fipa::checkSignalTarget(777, stat, status, 35) == SignalTarget::Unverified,
          "/proc illisible : pas de signal");
    write_status(listening);
    check(fipa::checkSignalTarget(777, stat, status, 35) == SignalTarget::Unverified,
          "date de démarrage illisible : pas de signal, même si le processus l'attend");
    ::unlink(status.c_str());
    check(std::string(fipa::toString(SignalTarget::PidReused)) == "pid-reused"
              && std::string(fipa::toString(SignalTarget::Unverified)) == "pid-unverified",
          "raison écrite dans la trace signal_withheld");
}

// -- AMS -----------------------------------------------------------------------------

// -- Signal d'état : le processus est tenu avant d'être vérifié ---------------

static void test_signal_delivery()
{
    std::cout << "\n--- Signal d'état vers un processus vérifié ---\n";
    const int sig = SIG_AGENT_SUSPEND;
    int ready[2], seen[2];
    if (pipe(ready) != 0 || pipe(seen) != 0) { check(false, "pipe"); return; }
    pid_t child = fork();
    if (child == 0) {
        // Un processus qui attend le signal, et dit ce qu'il a reçu.
        static int out;
        out = seen[1];
        struct sigaction sa {};
        sa.sa_flags     = SA_SIGINFO;
        sa.sa_sigaction = [](int, siginfo_t* info, void*) {
            const char c = info->si_code == SI_QUEUE ? 'Q' : 'k';
            ssize_t w = ::write(out, &c, 1);
            (void)w;
        };
        sigaction(sig, &sa, nullptr);
        char go = 'r';
        ssize_t w = ::write(ready[1], &go, 1);
        (void)w;
        for (;;) pause();
    }
    ::close(ready[1]);
    ::close(seen[1]);
    char c = 0;
    check(::read(ready[0], &c, 1) == 1, "le processus cible est prêt");

    std::ifstream stat("/proc/" + std::to_string(child) + "/stat");
    std::string line;
    std::getline(stat, line);
    // Champ 22 : la date de démarrage, après le nom entre parenthèses.
    std::istringstream rest(line.substr(line.rfind(')') + 1));
    std::string field;
    unsigned long long start = 0;
    for (int i = 3; i <= 22 && rest >> field; ++i)
        if (i == 22) start = std::stoull(field);

    platform::AgentInfo info;
    info.name  = "cible";
    info.pid   = child;
    info.start = start + 1;                       // un autre processus a pris ce pid
    fipa::SignalOutcome out = fipa::sendAgentSignal(info, sig);
    check(out.withheld() && !out.sent && out.target == fipa::SignalTarget::PidReused,
          "date de démarrage différente : rien ne part");

    info.start = start;
    out = fipa::sendAgentSignal(info, sig);
    check(out.sent && out.target == fipa::SignalTarget::Confirmed, "processus confirmé : le signal part");
    check(::read(seen[0], &c, 1) == 1 && c == 'Q',
          "reçu une fois, sous la forme d'un sigqueue (seul signal reçu : le premier n'est pas parti)");

    ::kill(child, SIGKILL);
    int st = 0;
    waitpid(child, &st, 0);
    out = fipa::sendAgentSignal(info, sig);
    check(!out.sent && out.withheld(), "processus disparu : rien ne part, l'agent est à retirer");
    ::close(ready[0]);
    ::close(seen[0]);
}

static void test_ams()
{
    std::cout << "\n--- AMS : chercher, changer d'état, droits, inscrire ---\n";
    // Avec une instance : la plateforme porte son nom.
    ::setenv("GAGENT_INSTANCE", "essai1", 1);
    same(fipa::platformName(), "essai1", "GAGENT_INSTANCE=essai1 : la plateforme s'appelle essai1");
    same(fipa::globalName("bras1") + " " + fipa::globalName("bras1@autre") + " " + fipa::localName("bras1@essai1") +
         " " + fipa::localName("bras1") + " [" + fipa::platformOf("bras1") + "] " + fipa::platformOf("bras1@essai1"),
         "bras1@essai1 bras1@autre bras1 bras1 [] essai1", "du nom court au nom global, et retour");
    auto reg = std::make_shared<fipa::MemoryAmsDirectory>();
    fipa::AmsAgent::Options o;
    o.privileged.push_back("boss");
    o.services.push_back(fipa::ApService{"acl", "gagent.mts.sim", {"sim://plateforme"}});
    fipa::AmsAgent ams(reg, o);

    int beats = 0;
    Node alice("alice", [&](Agent* a) { a->addBehaviour(new Heart(a, beats)); });
    Node bob("bob"), boss("boss"), eve("eve"), stranger("alice@autre");
    reg->add(ams, "sim://ams");
    reg->add(alice, "sim://alice");
    reg->add(bob, "sim://bob");

    std::map<std::string, std::string> got;
    std::map<std::string, int> beats_at;
    std::string platform_text;
    auto note = [&](const std::string& step) {
        return [&got, step](const fipa::AmsResult& r) {
            std::string list;
            for (const auto& a : r.agents) list += (list.empty() ? "" : ",") + fipa::localName(a.name.name) + ":" + a.state;
            got[step] = r.ok() ? "ok " + list : outcome(r.error);
        };
    };

    bob.at_ms(10, [&] {
        fipa::FipaAMS f(&bob, "bob");
        f.search(fipa::AmsAgentDescription(), note("search all"));
        f.setState("alice", "suspended", note("bob suspends alice"));
        f.getDescription([&](const fipa::AmsResult& r) {
            if (r.platform) platform_text = sl::print(fipa::toSl(*r.platform));
        });
    });
    boss.at_ms(100, [&] { fipa::FipaAMS(&boss, "boss").setState("alice", "suspended", note("boss suspends alice")); });
    boss.at_ms(200, [&] {
        fipa::FipaAMS f(&boss, "boss");
        fipa::AmsAgentDescription m; m.state = "suspended";
        f.search(m, note("search suspended"));
        f.setState("alice", "waiting", note("suspended to waiting"));
        f.setState("alice", "transit", note("to transit"));
        f.setState("alice", "suspended", note("same state"));
        f.setState("nobody", "active", note("unknown agent"));
    });
    boss.at_ms(250, [&] {
        fipa::FipaAMS f(&boss, "boss");
        fipa::AmsAgentDescription m;
        m.name = AgentIdentifier("alice@essai1");
        f.search(m, [&](const fipa::AmsResult& r) {
            got["global name"] = r.agents.size() == 1 ? r.agents[0].name.name : outcome(r.error);
        });
        f.setState("alice@ailleurs", "active", note("other platform"));
    });
    boss.at_ms(300, [&] { fipa::FipaAMS(&boss, "boss").releaseWhenDone().setState("alice", "active", note("boss wakes alice")); });
    alice.at_ms(400, [&] { fipa::FipaAMS(&alice, "alice").releaseWhenDone().setState("alice", "waiting", note("alice waits")); });
    boss.at_ms(500, [&] { fipa::FipaAMS(&boss, "boss").setState("alice", "active", note("boss wakes alice again")); });

    // eve : absente du registre, s'inscrit par un message.
    fipa::AmsAgentDescription me;
    me.name = AgentIdentifier("eve");
    eve.at_ms(600, [&] { fipa::FipaAMS(&eve, "eve").registerAgent(me, note("eve without address")); });
    eve.at_ms(610, [&] {
        me.name.addresses = {"sim://eve"};
        me.ownership = "labo";
        fipa::FipaAMS f(&eve, "eve");
        f.registerAgent(me, note("eve register"));
    });
    eve.at_ms(620, [&] {
        fipa::FipaAMS f(&eve, "eve");
        f.registerAgent(me, note("eve again"));
        fipa::AmsAgentDescription m; m.ownership = "labo";
        f.search(m, note("search owner"));
        f.setState("eve", "suspended", note("eve suspends herself"));
        f.deregisterAgent(note("eve removes bob"), "bob");
    });
    stranger.at_ms(630, [&] {
        fipa::FipaAMS(&stranger, "alice@autre").setState("alice", "suspended", note("stranger suspends alice"));
    });
    eve.at_ms(640, [&] { fipa::FipaAMS(&eve, "eve").deregisterAgent(note("eve deregister")); });
    eve.at_ms(650, [&] { fipa::FipaAMS(&eve, "eve").deregisterAgent(note("eve deregister again")); });

    {
        SimExecutor sim(options());
        sim.add(ams);
        for (Node* n : {&alice, &bob, &boss, &eve, &stranger}) { n->install(); sim.add(*n); }
        for (int t : {95, 120, 290, 320, 395, 420, 490, 520, 700})
            sim.schedule(at(t), [&beats_at, &beats, t] { beats_at[std::to_string(t)] = beats; });
        sim.runUntil(at(700));
    }

    same(got["search all"], "ok alice:active,ams:active,bob:active", "search : tous les agents et leur état");
    same(got["bob suspends alice"], "unauthorised", "un autre agent ne change pas l'état d'alice : REFUSE unauthorised");
    same(platform_text,
         "(ap-description :name essai1 :ap-services (set (ap-service :name acl :type gagent.mts.sim "
         ":addresses (sequence sim://plateforme))))", "get-description : la plateforme, sous son nom");
    same(got["boss suspends alice"], "ok ", "la plateforme suspend alice");
    check(beats_at["120"] > 5 && beats_at["290"] == beats_at["120"], "alice est vraiment suspendue : plus aucun pas");
    same(got["search suspended"], "ok alice:suspended", "son état est suspended dans le registre");
    same(got["suspended to waiting"], "(unrecognised-parameter-value ams-agent-description state)",
         "suspended vers waiting : changement refusé");
    same(got["to transit"], "(unrecognised-parameter-value ams-agent-description state)", "transit : refusé");
    same(got["same state"], "ok ", "le même état : rien à faire");
    same(got["unknown agent"], "not-registered", "agent inconnu : FAILURE not-registered");
    same(got["global name"], "alice@essai1", "cherchée et rendue sous son nom global");
    same(got["other platform"], "(unrecognised-parameter-value ams-agent-description name)",
         "agent d'une autre plateforme : refusé");
    same(got["boss wakes alice"], "ok ", "la plateforme réveille alice");
    check(beats_at["395"] > beats_at["320"] + 5, "alice repart");
    same(got["alice waits"], "ok ", "alice se met elle-même en attente");
    check(beats_at["490"] == beats_at["420"], "elle est vraiment en attente");
    check(got["boss wakes alice again"] == "ok " && beats_at["700"] > beats_at["520"] + 5, "puis réveillée");

    same(got["eve without address"], "(missing-parameter agent-identifier addresses)", "register sans adresse : REFUSE");
    same(got["eve register"], "ok ", "register avec adresse");
    same(got["eve again"], "already-registered", "second register : FAILURE already-registered");
    same(got["search owner"], "ok eve:active", "search par propriétaire");
    same(got["eve suspends herself"], "(unrecognised-parameter-value ams-agent-description state)",
         "agent sans processus connu : son état ne change pas");
    same(got["eve removes bob"], "unauthorised", "retirer un autre agent : REFUSE unauthorised");
    same(got["stranger suspends alice"], "unauthorised",
         "alice@autre n'est pas alice : REFUSE unauthorised");
    same(got["eve deregister"] + "|" + got["eve deregister again"], "ok |not-registered",
         "deregister, puis FAILURE not-registered");
    ::unsetenv("GAGENT_INSTANCE");
}

// -- Fichier d'exemples -----------------------------------------------------------------

struct Case {
    std::string name, from = "alice", to = "df", act = "request", protocol = "fipa-request",
                language = "fipa-sl", ontology = fipa::ONTOLOGY, content, conversation;
    std::int64_t wait_ms = 0;
    int line = 0;
    std::vector<std::pair<std::string, std::string>> expected;   // (performative, contenu)
    std::vector<std::pair<std::string, std::string>> replies;
};

static std::vector<Case> load(const std::string& path)
{
    std::ifstream in(path);
    if (!in) throw std::runtime_error("fichier introuvable : " + path);
    std::vector<Case> cases;
    std::string line;
    int n = 0;
    bool in_reply = false;
    auto bad = [&](const std::string& why) {
        throw std::runtime_error(path + ":" + std::to_string(n) + " : " + why);
    };
    while (std::getline(in, line)) {
        ++n;
        if (line.empty() || line[0] == '#') continue;
        const auto sp = line.find(' ');
        const std::string key = line.substr(0, sp), value = sp == std::string::npos ? "" : line.substr(sp + 1);
        if (key == "case") { cases.emplace_back(); cases.back().name = value; cases.back().line = n; in_reply = false; continue; }
        if (cases.empty()) bad("ligne avant le premier cas");
        Case& c = cases.back();
        auto word = [](const std::string& v) { return v == "-" ? std::string() : v; };
        if (key == "from") c.from = value;
        else if (key == "to") c.to = value;
        else if (key == "act") c.act = value;
        else if (key == "protocol") c.protocol = word(value);
        else if (key == "language") c.language = word(value);
        else if (key == "ontology") c.ontology = word(value);
        else if (key == "conversation") c.conversation = value;
        else if (key == "wait") c.wait_ms = std::stoll(value);
        else if (key == "|") c.content += (c.content.empty() ? "" : "\n") + value;
        else if (key == "reply") { c.expected.emplace_back(value, ""); in_reply = true; }
        else if (key == ">" && in_reply) c.expected.back().second += value;
        else bad("ligne inconnue : " + line);
    }
    return cases;
}

/** Envoie les cas de son agent à leur instant et garde tout ce qu'il reçoit. */
struct Player : Behaviour {
    std::vector<std::pair<std::int64_t, Case*>> sends;
    std::map<std::string, Case*>& by_conversation;
    std::string me;
    std::size_t next = 0;
    Player(Agent* a, std::string name, std::map<std::string, Case*>& conv)
        : Behaviour(a), by_conversation(conv), me(std::move(name)) { listen(me); }
    void onStart() override { claim(messaging::MessageTemplate::any()); }
    void action() override {
        while (auto m = receive()) {
            auto it = by_conversation.find(m->getConversationId());
            if (it != by_conversation.end())
                it->second->replies.emplace_back(ACLMessage::performativeToString(m->getPerformative()),
                                                 m->getContent());
        }
        while (next < sends.size() && ms(now()) >= sends[next].first) {
            const Case& c = *sends[next++].second;
            ACLMessage m(ACLMessage::stringToPerformative(c.act));
            m.setSender(AgentIdentifier{me});
            m.addReceiver(AgentIdentifier{c.to});
            m.setContent(c.content);
            m.setConversationId(c.conversation.empty() ? c.name : c.conversation);
            if (!c.protocol.empty()) m.setProtocol(c.protocol);
            if (!c.language.empty()) m.setLanguage(c.language);
            if (!c.ontology.empty()) m.setOntology(c.ontology);
            this_agent->transport().send(c.to, m);
        }
        if (next < sends.size()) blockUntil(at(sends[next].first));
        else block();
    }
    bool done() override { return false; }
};

static void test_examples()
{
    std::cout << "\n--- Fichier d'exemples ---\n";
    const std::string path = std::string(GAGENT_SOURCE_DIR) + "/tests/data/fipa-agent-management/examples.txt";
    std::vector<Case> cases = load(path);

    auto dir = std::make_shared<fipa::MemoryDfDirectory>();
    auto reg = std::make_shared<fipa::MemoryAmsDirectory>();
    fipa::DfAgent::Options od;
    od.platform = "essai1";
    fipa::DfAgent  df(dir, od);
    fipa::AmsAgent::Options o;
    o.platform = "essai1";
    o.services.push_back(fipa::ApService{"acl", "gagent.mts.sim", {"sim://plateforme"}});
    fipa::AmsAgent ams(reg, o);

    std::map<std::string, Case*> by_conversation;
    std::map<std::string, std::unique_ptr<Node>> senders;
    std::map<std::string, Player*> players;
    for (const char* name : {"alice", "bob"}) {
        auto node = std::make_unique<Node>(name, [&, name](Agent* a) {
            players[name] = new Player(a, name, by_conversation);
            a->addBehaviour(players[name]);
        });
        senders[name] = std::move(node);
    }
    reg->add(ams, "sim://ams");
    reg->add(df, "sim://df");
    reg->add(*senders["alice"], "sim://alice");
    reg->add(*senders["bob"], "sim://bob");

    std::int64_t t = 0;
    std::map<std::string, std::vector<std::pair<std::int64_t, Case*>>> plan;
    for (auto& c : cases) {
        t += 100 + c.wait_ms;
        if (!senders.count(c.from)) throw std::runtime_error("cas " + c.name + " : agent inconnu " + c.from);
        if (c.conversation.empty()) by_conversation[c.name] = &c;
        plan[c.from].emplace_back(t, &c);
    }
    {
        SimExecutor sim(options());
        sim.add(df);
        sim.add(ams);
        for (auto& [name, node] : senders) sim.add(*node);
        for (auto& [name, sends] : plan) players[name]->sends = sends;
        sim.runUntil(at(t + 1000));
    }

    const bool print = std::getenv("GAGENT_FIPA_PRINT") != nullptr;
    int right = 0, checked = 0;
    for (const auto& c : cases) {
        if (print) {
            std::cout << "case " << c.name << "\n";
            for (const auto& r : c.replies) std::cout << "reply " << r.first << "\n> " << r.second << "\n";
        }
        if (!c.conversation.empty()) continue;
        ++checked;
        if (c.replies == c.expected) { ++right; continue; }
        std::cout << "  [FAIL] " << c.name << " (ligne " << c.line << ")\n";
        for (const auto& r : c.expected) std::cout << "    attendu " << r.first << " " << r.second << "\n";
        for (const auto& r : c.replies)  std::cout << "    obtenu  " << r.first << " " << r.second << "\n";
        ++g_fail;
    }
    check(right == checked && checked >= 30,
          std::to_string(right) + " cas sur " + std::to_string(checked) + " donnent les réponses attendues");
}

int main()
{
    std::cout << "=== test_fipa_management ===\n";
    try {
        test_ontology();
        test_rows();
        test_df();
        test_dead_subscriber();
        test_signal_delivery();
    test_ams();
        test_examples();
    } catch (const std::exception& e) {
        std::cout << "  [FAIL] exception : " << e.what() << "\n";
        ++g_fail;
    }
    std::cout << "\n" << g_ok << " OK, " << g_fail << " FAIL\n";
    return g_fail == 0 ? 0 : 1;
}
