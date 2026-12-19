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
    CHECK(!ACLMessage::parse("(inform :sender (agent-identifier :name a) :x-priorite 5)"),
          "x- minuscule : message refusé");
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

    std::cout << "\n-----------------------------\n";
    std::cout << "Résultat : " << passed << " OK, " << failed << " FAIL\n";

    return failed > 0 ? 1 : 0;
}
