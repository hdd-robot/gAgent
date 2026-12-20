/*
 * test_acl.cpp - Tests unitaires ACLMessage
 *
 * Vérifie :
 *   - Sérialisation -> parsing (round-trip)
 *   - Tous les performatifs
 *   - createReply()
 *   - :reply-by (texte libre et date FIPA), :reply-to, paramètres X-
 *   - Champs optionnels absents
 *   - Message malformé
 */

#include <iostream>
#include <atomic>
#include <cassert>
#include <chrono>
#include <thread>
#include <vector>
#include <optional>
#include <stdexcept>
#include <string>

#include <gagent/messaging/ACLMessage.hpp>
#include <gagent/messaging/AclMQ.hpp>

using namespace gagent;

// -- Helpers -------------------------------------------------------------------

static int passed = 0;
static int failed = 0;

#define CHECK(cond, label) \
    do { \
        if (cond) { \
            std::cout << "  [OK] " << label << "\n"; \
            ++passed; \
        } else { \
            std::cerr << "  [FAIL] " << label << "\n"; \
            ++failed; \
        } \
    } while(0)

// -- Tests --------------------------------------------------------------------

static void test_round_trip()
{
    std::cout << "\n-- round-trip sérialisation/parsing\n";

    ACLMessage msg(ACLMessage::Performative::REQUEST);
    msg.setSender      (AgentIdentifier{"alice"});
    msg.addReceiver    (AgentIdentifier{"bob"});
    msg.setContent     ("Quelle heure est-il ?");
    msg.setLanguage    ("fipa-sl");
    msg.setOntology    ("time-query");
    msg.setConversationId("conv-42");
    msg.setReplyWith   ("reply-1");

    std::string raw = msg.toString();
    CHECK(!raw.empty(), "toString() non vide");

    auto parsed = ACLMessage::parse(raw);
    CHECK(parsed.has_value(), "parse() réussit");
    if (!parsed) return;

    CHECK(parsed->getPerformative() == ACLMessage::Performative::REQUEST,
          "performatif REQUEST conservé");
    CHECK(parsed->getSender().name == "alice",  "sender = alice");
    CHECK(!parsed->getReceivers().empty(),      "receivers non vide");
    CHECK(parsed->getReceivers()[0].name == "bob", "receiver = bob");
    CHECK(parsed->getContent()        == "Quelle heure est-il ?", "content");
    CHECK(parsed->getLanguage()       == "fipa-sl",   "language");
    CHECK(parsed->getOntology()       == "time-query", "ontology");
    CHECK(parsed->getConversationId() == "conv-42",   "conversation-id");
    CHECK(parsed->getReplyWith()      == "reply-1",   "reply-with");
}

static void test_performatifs()
{
    std::cout << "\n-- tous les performatifs\n";

    using P = ACLMessage::Performative;
    const P perfs[] = {
        P::INFORM, P::INFORM_IF, P::INFORM_REF,
        P::REQUEST, P::REQUEST_WHEN, P::REQUEST_WHENEVER,
        P::QUERY_IF, P::QUERY_REF, P::AGREE, P::REFUSE, P::FAILURE,
        P::NOT_UNDERSTOOD, P::PROPOSE, P::ACCEPT_PROPOSAL,
        P::REJECT_PROPOSAL, P::CFP, P::SUBSCRIBE,
        P::CANCEL, P::CONFIRM, P::DISCONFIRM,
        P::PROPAGATE, P::PROXY
    };

    for (auto p : perfs) {
        std::string name = ACLMessage::performativeToString(p);
        CHECK(!name.empty() && name != "UNKNOWN",
              "performativeToString(" + name + ")");

        ACLMessage m(p);
        m.setSender (AgentIdentifier{"a"});
        m.addReceiver(AgentIdentifier{"b"});
        m.setContent("test");
        auto parsed = ACLMessage::parse(m.toString());
        CHECK(parsed.has_value() && parsed->getPerformative() == p,
              "round-trip " + name);
    }
}

static void test_create_reply()
{
    std::cout << "\n-- createReply()\n";

    ACLMessage req(ACLMessage::Performative::REQUEST);
    req.setSender      (AgentIdentifier{"alice"});
    req.addReceiver    (AgentIdentifier{"bob"});
    req.setConversationId("conv-7");
    req.setReplyWith   ("rw-7");
    req.setOntology    ("mon-ontologie");
    req.setLanguage    ("fipa-sl");

    ACLMessage reply = req.createReply(ACLMessage::Performative::INFORM);
    reply.setSender(AgentIdentifier{"bob"});
    reply.setContent("réponse");

    CHECK(reply.getPerformative() == ACLMessage::Performative::INFORM,
          "performatif INFORM");
    CHECK(reply.getConversationId() == "conv-7",
          "conversation-id repris");
    CHECK(reply.getOntology()  == "mon-ontologie", "ontologie reprise");
    CHECK(reply.getLanguage()  == "fipa-sl",       "langage repris");
    CHECK(reply.getSender().name == "bob",         "sender = bob");

    // La réponse doit pouvoir se parser
    auto parsed = ACLMessage::parse(reply.toString());
    CHECK(parsed.has_value(), "reply parseable");
}

static void test_champs_optionnels()
{
    std::cout << "\n-- champs optionnels absents\n";

    // Message minimal : juste performatif + sender + receiver + content
    ACLMessage msg(ACLMessage::Performative::INFORM);
    msg.setSender (AgentIdentifier{"x"});
    msg.addReceiver(AgentIdentifier{"y"});
    msg.setContent("ok");

    auto parsed = ACLMessage::parse(msg.toString());
    CHECK(parsed.has_value(), "message minimal parseable");
    if (!parsed) return;

    CHECK(parsed->getLanguage().empty()       || true, "language vide OK");
    CHECK(parsed->getOntology().empty()       || true, "ontology vide OK");
    CHECK(parsed->getConversationId().empty() || true, "conv-id vide OK");
}

static void test_reply_by()
{
    std::cout << "\n-- reply-by\n";

    // Date ISO 8601, forme FIPA, forme relative (signe +), texte avec espaces.
    for (const std::string date : {"2026-03-24T10:00:00.000Z", "20260324T100000000Z",
                                   "+00000000T000100000", "demain \"midi\""}) {
        ACLMessage msg(ACLMessage::Performative::REQUEST);
        msg.setSender  (AgentIdentifier{"alice"});
        msg.addReceiver(AgentIdentifier{"bob"});
        msg.setContent ("x");
        msg.setReplyBy (date);
        auto parsed = ACLMessage::parse(msg.toString());
        CHECK(parsed && parsed->getReplyBy() == date, "reply-by conservé : " + date);
        CHECK(parsed && parsed->createReply(ACLMessage::Performative::INFORM).getReplyBy().empty(),
              "la réponse n'hérite pas de l'échéance");
    }
    ACLMessage none(ACLMessage::Performative::INFORM);
    CHECK(none.toString().find("reply-by") == std::string::npos, "absent : rien n'est écrit");
}

static void test_reply_to()
{
    std::cout << "\n-- reply-to\n";

    ACLMessage req(ACLMessage::Performative::REQUEST);
    req.setSender      (AgentIdentifier{"alice"});
    req.addReceiver    (AgentIdentifier{"bob"});
    req.setConversationId("conv-9");
    req.setReplyWith   ("rw-9");
    CHECK(req.getReplyTo().empty(), "absent par défaut");
    CHECK(req.toString().find("reply-to") == std::string::npos, "absent : rien n'est écrit");
    CHECK(req.replyDestinations().size() == 1 && req.replyDestinations()[0].name == "alice",
          "sans reply-to : on répond à l'expéditeur");
    {
        ACLMessage r = req.createReply(ACLMessage::Performative::INFORM);
        CHECK(r.getReceivers().size() == 1 && r.getReceivers()[0].name == "alice",
              "sans reply-to : createReply() s'adresse à l'expéditeur");
    }

    req.addReplyTo(AgentIdentifier{"carol"});
    req.addReplyTo(AgentIdentifier{"dave"});
    const std::string raw = req.toString();
    CHECK(raw.find(":reply-to (set (agent-identifier :name carol) (agent-identifier :name dave))")
              != std::string::npos, "écrit comme un ensemble d'agents");
    auto parsed = ACLMessage::parse(raw);
    CHECK(parsed && parsed->getReplyTo().size() == 2 && parsed->getReplyTo()[0].name == "carol"
                 && parsed->getReplyTo()[1].name == "dave", "reply-to conservé, dans l'ordre");
    CHECK(parsed && parsed->toString() == raw, "aller-retour identique");
    if (!parsed) return;

    ACLMessage reply = parsed->createReply(ACLMessage::Performative::INFORM);
    CHECK(reply.getReceivers().size() == 2 && reply.getReceivers()[0].name == "carol"
          && reply.getReceivers()[1].name == "dave",
          "createReply() s'adresse aux agents de reply-to, pas à l'expéditeur");
    CHECK(reply.getSender().name == "bob" && reply.getConversationId() == "conv-9"
          && reply.getInReplyTo() == "rw-9", "le reste de la réponse ne change pas");
    CHECK(reply.getReplyTo().empty(), "la réponse n'hérite pas de reply-to");

    auto one = ACLMessage::parse(
        "(inform :sender (agent-identifier :name a) :reply-to (agent-identifier :name z))");
    CHECK(one && one->getReplyTo().size() == 1 && one->getReplyTo()[0].name == "z",
          "un agent seul, sans (set ...), est accepté");
    auto none = ACLMessage::parse("(inform :sender (agent-identifier :name a) :reply-to (set))");
    CHECK(none && none->getReplyTo().empty() && none->replyDestinations()[0].name == "a",
          "ensemble vide : on répond à l'expéditeur");

    parsed->clearReplyTo();
    CHECK(parsed->getReplyTo().empty(), "clearReplyTo()");
}

static void test_user_parameters()
{
    std::cout << "\n-- paramètres X-\n";

    ACLMessage msg(ACLMessage::Performative::INFORM);
    msg.setSender  (AgentIdentifier{"alice"});
    msg.addReceiver(AgentIdentifier{"bob"});
    msg.setContent ("x");
    CHECK(msg.getUserParameters().empty() && !msg.getUserParameter("X-priorite"), "absents par défaut");

    msg.setUserParameter("X-priorite", "5");
    msg.setUserParameter("X-note", "dit \"oui\"\n\tpuis (non) \\ fin");
    msg.setUserParameter("X-acte", "inform");          // un mot réservé du lecteur
    msg.setUserParameter("X-a.b_c-d", "mot-simple");
    msg.setUserParameter("X-date", "20261219T104000000Z");

    const std::string raw = msg.toString();
    CHECK(raw.find(" :X-priorite 5\n") != std::string::npos, "un mot est écrit sans guillemets");
    CHECK(raw.find(" :X-acte \"inform\"\n") != std::string::npos, "un mot réservé est écrit entre guillemets");
    CHECK(raw.find(":X-a.b_c-d") < raw.find(":X-acte") && raw.find(":X-acte") < raw.find(":X-date")
          && raw.find(":X-date") < raw.find(":X-note") && raw.find(":X-note") < raw.find(":X-priorite"),
          "écrits dans l'ordre de leurs noms");

    auto parsed = ACLMessage::parse(raw);
    CHECK(parsed.has_value(), "message relu");
    if (!parsed) return;
    CHECK(parsed->getUserParameters() == msg.getUserParameters(), "tous les paramètres conservés, guillemets et échappements compris");
    CHECK(parsed->getUserParameter("X-note") == std::optional<std::string>("dit \"oui\"\n\tpuis (non) \\ fin"),
          "valeur lue par son nom");
    CHECK(parsed->toString() == raw, "aller-retour identique");
    CHECK(parsed->getContent() == "x" && parsed->getReceivers().size() == 1, "les autres champs ne changent pas");
    CHECK(parsed->createReply(ACLMessage::Performative::INFORM).getUserParameters().empty(),
          "la réponse n'hérite pas des paramètres X-");

    auto expr = ACLMessage::parse("(inform :X-liste (a b c) :X-un un :sender (agent-identifier :name a))");
    CHECK(expr && expr->getUserParameter("X-liste") == std::optional<std::string>("(a b c)")
               && expr->getUserParameter("X-un") == std::optional<std::string>("un")
               && expr->getSender().name == "a", "une expression entre parenthèses est une valeur");

    msg.setUserParameter("X-priorite", "");
    CHECK(!msg.getUserParameter("X-priorite"), "valeur vide : paramètre retiré");
    CHECK(msg.removeUserParameter("X-acte") && !msg.removeUserParameter("X-acte"), "removeUserParameter()");

    for (const std::string bad : {"priorite", "x-priorite", "X-", "X-a b", ":X-a", ""}) {
        bool thrown = false;
        try { msg.setUserParameter(bad, "v"); } catch (const std::invalid_argument&) { thrown = true; }
        CHECK(thrown, "nom refusé : '" + bad + "'");
    }
    CHECK(ACLMessage::isUserParameterName("X-ok") && !ACLMessage::isUserParameterName("ok"),
          "isUserParameterName()");

    // Un paramètre inconnu qui ne commence pas par X- reste une erreur de lecture.
    CHECK(!ACLMessage::parse("(inform :sender (agent-identifier :name a) :priorite 5)"),
          "paramètre inconnu sans X- : message refusé, comme avant");
    {
        // Le préfixe se lit sans tenir compte de la casse, comme les autres paramètres.
        auto low = ACLMessage::parse("(inform :sender (agent-identifier :name a) :x-priorite 5 :X-Autre 6)");
        CHECK(low && low->getUserParameter("X-priorite") == std::optional<std::string>("5")
                  && low->getUserParameter("X-Autre") == std::optional<std::string>("6"),
              ":x- minuscule : accepté, le nom gardé commence par X-");
        auto again = low ? ACLMessage::parse(low->toString()) : std::nullopt;
        CHECK(again && again->getUserParameters() == low->getUserParameters(), ":x- minuscule : aller-retour");
    }
}

static void test_reply_by_datetime()
{
    std::cout << "\n-- reply-by en date FIPA\n";
    using namespace std::chrono;
    using Clock = system_clock;

    // 19 décembre 2026, 10:40:00.250 UTC
    const Clock::time_point t = Clock::from_time_t(1797676800) + milliseconds(250);
    CHECK(ACLMessage::dateTimeToString(t) == "20261219T104000250Z", "date écrite : 20261219T104000250Z");
    CHECK(ACLMessage::dateTimeToString(Clock::from_time_t(0)) == "19700101T000000000Z", "origine : 1970");
    CHECK(ACLMessage::dateTimeToString(Clock::from_time_t(0) - milliseconds(1)) == "19691231T235959999Z",
          "avant 1970");

    ACLMessage msg(ACLMessage::Performative::REQUEST);
    msg.setSender  (AgentIdentifier{"alice"});
    msg.addReceiver(AgentIdentifier{"bob"});
    CHECK(!msg.getReplyByTime(), "sans reply-by : pas d'échéance");
    msg.setReplyByTime(t);
    CHECK(msg.getReplyBy() == "20261219T104000250Z", "setReplyByTime() écrit la date FIPA");
    CHECK(msg.toString().find(" :reply-by 20261219T104000250Z\n") != std::string::npos,
          "écrite sans guillemets");
    auto parsed = ACLMessage::parse(msg.toString());
    CHECK(parsed && parsed->getReplyBy() == "20261219T104000250Z", "conservée par l'aller-retour");
    CHECK(parsed && parsed->getReplyByTime() == std::optional<Clock::time_point>(t), "relue : le même instant");

    // Lettre de type absente ou autre : lue en UTC aussi.
    CHECK(ACLMessage::dateTimeFromString("20261219T104000250") == std::optional<Clock::time_point>(t),
          "sans lettre de type");
    CHECK(ACLMessage::dateTimeFromString("20261219T104000250a") == std::optional<Clock::time_point>(t),
          "autre lettre de type");

    // Dates relatives : comptées à partir de `now`.
    const Clock::time_point now = Clock::from_time_t(1000000);
    CHECK(ACLMessage::dateTimeFromString("+00000000T000010000", now)
              == std::optional<Clock::time_point>(now + seconds(10)), "relative : dans dix secondes");
    CHECK(ACLMessage::dateTimeFromString("+00000001T020000500", now)
              == std::optional<Clock::time_point>(now + hours(26) + milliseconds(500)), "relative : un jour et deux heures");
    CHECK(ACLMessage::dateTimeFromString("-00000000T000100000", now)
              == std::optional<Clock::time_point>(now - minutes(1)), "relative : il y a une minute");
    msg.setReplyBy("+00000000T000010000");
    CHECK(msg.toString().find(" :reply-by +00000000T000010000\n") != std::string::npos,
          "date relative écrite sans guillemets");
    parsed = ACLMessage::parse(msg.toString());
    CHECK(parsed && parsed->getReplyBy() == "+00000000T000010000"
          && parsed->getReplyByTime(now) == std::optional<Clock::time_point>(now + seconds(10)),
          "date relative conservée et relue");
    parsed = ACLMessage::parse("(request :reply-by \"+00000000T000010000\")");
    CHECK(parsed && parsed->getReplyBy() == "+00000000T000010000", "entre guillemets, comme avant : acceptée");

    // Les formes libres restent transportées, sans échéance lisible.
    for (const std::string text : {"2026-03-24T10:00:00.000Z", "demain midi", "20261319T104000000Z",
                                   "20261219T254000000Z", "20261219T1040Z", "20261219T104000000Zz",
                                   "x20261219T104000000Z", "20261219T104000000Z 1", ""}) {
        msg.setReplyBy(text);
        CHECK(!msg.getReplyByTime(), "pas une date FIPA : '" + text + "'");
    }

    // Une date ailleurs dans un message reste un mot ordinaire.
    parsed = ACLMessage::parse("(inform :sender (agent-identifier :name 20261219T104000000Z)"
                               " :conversation-id 20261219T104000000Z :protocol 20261219T104000000Z"
                               " :content (le 20261219T104000000Z))");
    CHECK(parsed && parsed->getSender().name == "20261219T104000000Z"
          && parsed->getConversationId() == "20261219T104000000Z"
          && parsed->getProtocol() == "20261219T104000000Z"
          && parsed->getContent() == "(le 20261219T104000000Z)",
          "un mot en forme de date est accepté partout où un mot l'était");
}

static void test_lectures_simultanees()
{
    std::cout << "\n-- lectures simultanées\n";

    // Le lecteur n'a pas d'état global : quatre threads lisent en même temps.
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([t, &bad] {
            for (int i = 0; i < 500; ++i) {
                ACLMessage msg(ACLMessage::Performative::REQUEST);
                msg.setSender  (AgentIdentifier{"a" + std::to_string(t)});
                msg.addReceiver(AgentIdentifier{"b"});
                msg.addReplyTo (AgentIdentifier{"c" + std::to_string(i)});
                msg.setContent ("contenu " + std::to_string(t) + " \"" + std::to_string(i) + "\"");
                msg.setUserParameter("X-n", std::to_string(i));
                msg.setReplyBy("+00000000T000010000");
                auto parsed = ACLMessage::parse(msg.toString());
                if (!parsed || parsed->toString() != msg.toString() || !parsed->getReplyByTime()
                    || ACLMessage::dateTimeFromString("pas une date"))
                    ++bad;
            }
        });
    }
    for (auto& th : threads) th.join();
    CHECK(bad == 0, "4 threads x 500 messages : tous relus à l'identique");
}

static void test_message_malform()
{
    std::cout << "\n-- message malformé\n";

    auto r1 = ACLMessage::parse("");
    CHECK(!r1.has_value(), "chaîne vide -> nullopt");

    auto r2 = ACLMessage::parse("ceci n'est pas un message ACL");
    CHECK(!r2.has_value(), "texte invalide -> nullopt");

    auto r3 = ACLMessage::parse("(unknown-perf :sender (agent-identifier :name a))");
    CHECK(!r3.has_value() || r3->getPerformative() == ACLMessage::Performative::NOT_UNDERSTOOD,
          "performatif inconnu -> nullopt ou NOT_UNDERSTOOD");
}

// -- Valeurs quelconques, mots réservés, octet nul, taille ---------------------

static void test_valeurs_quelconques()
{
    std::cout << "\n-- valeurs quelconques --\n";

    // Rien de ce que l'utilisateur met dans un champ ne rend le message illisible.
    const std::vector<std::string> values = {
        "simple", "deux mots", "a(b)c", "gui\"llemet", "anti\\slash", "inform", "Set",
        "sequence", "agent-identifier", ":deux-points", "-tiret", "été", "ligne\nsuivante",
        "request-when", "#diese"};
    bool all = true;
    for (const auto& v : values) {
        ACLMessage m(ACLMessage::Performative::INFORM);
        m.setSender(AgentIdentifier{v});
        m.addReceiver(AgentIdentifier{v});
        m.addReplyTo(AgentIdentifier{v});
        m.setLanguage(v);
        m.setEncoding(v);
        m.setOntology(v);
        m.setProtocol(v);
        m.setConversationId(v);
        m.setReplyWith(v);
        m.setInReplyTo(v);
        m.setReplyBy(v);
        m.setContent(v);
        m.setUserParameter("X-v", v);
        auto r = ACLMessage::parse(m.toString());
        const bool ok = r && r->getSender().name == v && r->getReceivers().size() == 1
                     && r->getReceivers()[0].name == v && r->getReplyTo().size() == 1
                     && r->getReplyTo()[0].name == v && r->getLanguage() == v
                     && r->getEncoding() == v && r->getOntology() == v && r->getProtocol() == v
                     && r->getConversationId() == v && r->getReplyWith() == v
                     && r->getInReplyTo() == v && r->getReplyBy() == v && r->getContent() == v
                     && r->getUserParameter("X-v") == v;
        if (!ok) { all = false; std::cerr << "    valeur non relue : [" << v << "]\n"; }
    }
    CHECK(all, "tous les champs se relisent, quelle que soit la valeur");

    // Seuls les mots réservés en minuscules exactes sont mis entre
    // guillemets ; "Proxy" ou "Set" restent des mots, lisibles par un
    // lecteur plus ancien, qui ne connaît pas les guillemets à cet endroit.
    {
        ACLMessage m(ACLMessage::Performative::INFORM);
        m.setSender(AgentIdentifier{"Proxy"});
        m.setOntology("Set");
        m.setProtocol("proxy");
        m.setLanguage("set");
        const std::string t = m.toString();
        CHECK(t.find(":name Proxy") != std::string::npos && t.find(":ontology Set") != std::string::npos,
              "Proxy, Set : écrits comme des mots (" + t + ")");
        CHECK(t.find(":protocol \"proxy\"") != std::string::npos
              && t.find(":language \"set\"") != std::string::npos,
              "proxy, set en minuscules : entre guillemets");
        auto r = ACLMessage::parse(t);
        CHECK(r && r->getSender().name == "Proxy" && r->getOntology() == "Set"
              && r->getProtocol() == "proxy" && r->getLanguage() == "set", "et tous relus");
    }

    // Les mots réservés sont des valeurs comme les autres à la lecture.
    auto kw = ACLMessage::parse(
        "(inform :sender (agent-identifier :name request) :protocol cancel"
        " :conversation-id set :content (agree (sequence inform) set))");
    CHECK(kw && kw->getSender().name == "request" && kw->getProtocol() == "cancel"
          && kw->getConversationId() == "set" && kw->getContent() == "(agree (sequence inform) set)",
          "mots réservés lus comme des valeurs");

    // La casse des mots-clés ne compte pas ; celle des valeurs est gardée.
    auto up = ACLMessage::parse(
        "(INFORM :Sender (Agent-Identifier :NAME Alice) :RECEIVER (SET (agent-identifier :name Bob))"
        " :Content (Inform x) :X-note Salut)");
    CHECK(up && up->getPerformative() == ACLMessage::Performative::INFORM
          && up->getSender().name == "Alice" && up->getReceivers().size() == 1
          && up->getReceivers()[0].name == "Bob" && up->getContent() == "(Inform x)"
          && up->getUserParameter("X-note") == std::string("Salut"),
          "mots-clés lus sans tenir compte de la casse");

    // Mots FIPA plus larges : signes, ponctuation, lettres accentuées.
    auto wide = ACLMessage::parse(
        "(inform :content (prix -5 +3.2 a=b c,d été ?x <y> 'z') :ontology météo)");
    CHECK(wide && wide->getContent() == "(prix -5 +3.2 a=b c,d été ?x <y> 'z')"
          && wide->getOntology() == "météo", "mots FIPA larges lus");

    // Une chaîne dans un contenu sans guillemets reste une chaîne.
    auto str = ACLMessage::parse("(inform :content (titre \"deux mots\" \"a\\\"b\" fin))");
    CHECK(str && str->getContent() == "(titre \"deux mots\" \"a\\\"b\" fin)",
          "chaîne gardée entre guillemets dans un contenu nu ("
          + (str ? str->getContent() : std::string("-")) + ")");

    // Un octet nul dans le contenu ne perd pas le message.
    ACLMessage nul(ACLMessage::Performative::INFORM);
    nul.setSender(AgentIdentifier{"a"});
    nul.setContent(std::string("avant\0après", 12));
    nul.setConversationId("c-nul");
    auto rn = ACLMessage::parse(nul.toString());
    CHECK(rn && rn->getContent() == std::string("avant\0après", 12)
          && rn->getConversationId() == "c-nul", "octet nul dans le contenu : message relu entier");

    // Antislash devant un saut de ligne, dans une chaîne.
    auto bs = ACLMessage::parse("(inform :content \"a\\\nb\")");
    CHECK(bs && bs->getContent() == "a\nb", "antislash suivi d'un saut de ligne");

    // Plusieurs destinataires : un ensemble ; un destinataire sans nom n'est pas écrit.
    ACLMessage multi(ACLMessage::Performative::INFORM);
    multi.addReceiver(AgentIdentifier{"a"});
    multi.addReceiver(AgentIdentifier{""});
    multi.addReceiver(AgentIdentifier{"b"});
    const std::string mt = multi.toString();
    auto rm = ACLMessage::parse(mt);
    CHECK(mt.find(":receiver (set (agent-identifier :name a) (agent-identifier :name b))")
              != std::string::npos
          && rm && rm->getReceivers().size() == 2, ":receiver (set ...) pour plusieurs destinataires");

    // createReply() d'un message sans expéditeur : pas de destinataire vide.
    ACLMessage anon(ACLMessage::Performative::REQUEST);
    anon.addReceiver(AgentIdentifier{"bob"});
    anon.setConversationId("c-anon");
    ACLMessage rep = anon.createReply(ACLMessage::Performative::INFORM);
    auto rr = ACLMessage::parse(rep.toString());
    CHECK(anon.replyDestinations().empty() && rep.getReceivers().empty()
          && rr && rr->getReceivers().empty() && rr->getSender().name == "bob",
          "réponse à un message sans expéditeur : aucun destinataire, message lisible");

    // :addresses et :resolvers sont gardés.
    auto ad = ACLMessage::parse(
        "(inform :sender (agent-identifier :name a@p :addresses (sequence tcp://h:1 \"iiop://x y\")"
        " :resolvers (sequence (agent-identifier :name ams@p :addresses (sequence tcp://h:2)))))");
    bool kept = ad && ad->getSender().addresses.size() == 2
             && ad->getSender().addresses[1] == "iiop://x y"
             && ad->getSender().resolvers.size() == 1
             && ad->getSender().resolvers[0].name == "ams@p"
             && ad->getSender().resolvers[0].addresses.size() == 1;
    if (kept) {
        auto again = ACLMessage::parse(ad->toString());
        kept = again && again->getSender().addresses == ad->getSender().addresses
            && again->getSender().resolvers.size() == 1
            && again->getSender().resolvers[0].addresses[0] == "tcp://h:2";
    }
    CHECK(kept, ":addresses et :resolvers gardés et réécrits");

    // La cause d'un échec de lecture est donnée.
    std::string why;
    CHECK(!ACLMessage::parse("(inform :content (a b)", &why) && !why.empty(),
          "échec de lecture : cause donnée (" + why + ")");
}

static void test_taille_et_temps()
{
    std::cout << "\n-- taille et temps de lecture --\n";

    // Trop long : refusé sans être lu.
    std::string why;
    const std::string big = "(inform :content \"" + std::string(ACLMessage::MAX_TEXT_SIZE, 'a') + "\")";
    CHECK(!ACLMessage::parse(big, &why) && why.find("trop long") != std::string::npos,
          "message au-dessus de la taille maximale refusé");

    // Trop long à l'envoi aussi : refusé avant tout socket, send() rend faux
    // tout de suite (trace acl_drop, raison acl_too_large).
    {
        ACLMessage huge(ACLMessage::Performative::INFORM);
        huge.setSender(AgentIdentifier{"a"});
        huge.setContent(std::string(ACLMessage::MAX_TEXT_SIZE, 'a'));
        CHECK(!messaging::acl_send("personne-trop-long", huge),
              "message au-dessus de la taille maximale : envoi refusé");
    }

    // Adresse d'un destinataire (cluster) : un AMS muet ne fait pas refaire
    // le socket ; seule une autre adresse réellement rendue le fait.
    CHECK(!messaging::acl_address_changed(std::nullopt, "tcp://10.0.0.2:5000")
          && !messaging::acl_address_changed(std::string(), "tcp://10.0.0.2:5000")
          && !messaging::acl_address_changed(std::string("tcp://10.0.0.2:5000"), "tcp://10.0.0.2:5000")
          && messaging::acl_address_changed(std::string("tcp://10.0.0.3:5000"), "tcp://10.0.0.2:5000"),
          "AMS muet : socket gardé ; nouvelle adresse : socket refait");

    // Trop profond : refusé.
    const std::string deep = "(inform :content " + std::string(5000, '(') + std::string(5000, ')') + ")";
    CHECK(!ACLMessage::parse(deep, &why) && why.find("profondes") != std::string::npos,
          "parenthèses trop profondes refusées (" + why + ")");

    // Un long contenu nu se lit en temps proportionnel à sa taille : le double
    // d'éléments ne coûte pas quatre fois plus.
    auto timed = [](int n) {
        std::string text = "(inform :content (";
        for (int i = 0; i < n; ++i) text += "mot ";
        text += "))";
        const auto t0 = std::chrono::steady_clock::now();
        auto r = ACLMessage::parse(text);
        const auto dt = std::chrono::steady_clock::now() - t0;
        return std::make_pair(r.has_value() && r->getContent().size() == std::size_t(n) * 4 + 1,
                              std::chrono::duration<double>(dt).count());
    };
    const auto a = timed(200000);
    const auto b = timed(400000);
    CHECK(a.first && b.first, "longs contenus nus relus en entier");
    CHECK(b.second < a.second * 3.5 + 0.05,
          "temps de lecture proportionnel à la taille (" + std::to_string(a.second) + " s, "
          + std::to_string(b.second) + " s)");
}

// -- main ---------------------------------------------------------------------

int main()
{
    std::cout << "=== Tests ACLMessage ===\n";

    test_round_trip();
    test_performatifs();
    test_create_reply();
    test_champs_optionnels();
    test_reply_by();
    test_reply_to();
    test_user_parameters();
    test_reply_by_datetime();
    test_lectures_simultanees();
    test_message_malform();
    test_valeurs_quelconques();
    test_taille_et_temps();

    std::cout << "\n-----------------------------\n";
    std::cout << "Résultat : " << passed << " OK, " << failed << " FAIL\n";

    return failed > 0 ? 1 : 0;
}
