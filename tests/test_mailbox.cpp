/*
 * test_mailbox.cpp - Boîte aux lettres : file par défaut bornée, routes gardées
 *
 * Sans transport ni thread : les messages sont déposés par push().
 *   1. file des messages non réclamés bornée, le plus ancien est jeté ;
 *   2. un message réclamé n'est jamais jeté, et ne compte pas ;
 *   3. réglage : Mailbox, Agent, clé unclaimed_limit de la configuration ;
 *   4. routes tenues à jour quand une règle arrive, part, ou qu'une Inbox ferme ;
 *   5. conversation("") ne réclame rien ; règle des réponses d'un initiateur.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/platform/PlatformConfig.hpp>

#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <unistd.h>

using namespace gagent;
using namespace gagent::messaging;
using P = ACLMessage::Performative;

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

static ACLMessage msg(const std::string& content, const std::string& conv = "", P p = P::INFORM,
                      const std::string& protocol = "")
{
    ACLMessage m(p);
    m.setSender(AgentIdentifier{"eve"});
    m.setContent(content);
    m.setConversationId(conv);
    m.setProtocol(protocol);
    return m;
}

/** Vide l'Inbox `id` : les contenus, séparés par des espaces. */
static std::string drain(Mailbox& mb, Mailbox::InboxId id)
{
    std::string out;
    while (auto m = mb.tryTake(id)) out += m->getContent() + " ";
    return out;
}

static void test_limit()
{
    std::cout << "\n--- 1. File par défaut bornée ---\n";
    Mailbox mb(nullptr, "bob");
    check(mb.unclaimedLimit() == 1000 && Mailbox::DEFAULT_UNCLAIMED_LIMIT == 1000, "limite par défaut : 1000");
    for (int i = 0; i < 1005; ++i) mb.push(msg("m" + std::to_string(i)));
    check(mb.pending(Mailbox::UNCLAIMED) == 1000 && mb.dropped() == 5,
          "1005 messages non réclamés : 1000 gardés, 5 jetés");
    auto first = mb.tryTake(Mailbox::UNCLAIMED);
    same(first ? first->getContent() : "", "m5", "les plus anciens sont jetés : le premier lu est le sixième");

    mb.setUnclaimedLimit(3);
    check(mb.pending(Mailbox::UNCLAIMED) == 3, "limite réduite à 3 : la file est coupée tout de suite");
    same(drain(mb, Mailbox::UNCLAIMED), "m1002 m1003 m1004 ", "les trois derniers restent, dans l'ordre");
    mb.setUnclaimedLimit(0);
    check(mb.unclaimedLimit() == 3, "limite nulle refusée : la précédente reste");

    std::cout << "\n--- 2. Un message réclamé n'est jamais jeté ---\n";
    const auto in = mb.openInbox();
    mb.addRule(in, MessageTemplate::conversation("c1"));
    for (int i = 0; i < 10; ++i) mb.push(msg("c" + std::to_string(i), "c1"));
    for (int i = 0; i < 5; ++i)  mb.push(msg("u" + std::to_string(i)));
    check(mb.pending(in) == 10 && mb.pending(Mailbox::UNCLAIMED) == 3 && mb.pendingTotal() == 13,
          "10 messages réclamés gardés ; 3 non réclamés sur 5");
    // L'Inbox ferme : ses messages rejoignent la file par défaut, qui reste bornée.
    mb.closeInbox(in);
    check(mb.pending(Mailbox::UNCLAIMED) == 3 && mb.pendingTotal() == 3,
          "Inbox fermée : ses messages deviennent non réclamés, la limite s'applique");
    same(drain(mb, Mailbox::UNCLAIMED), "u2 u3 u4 ", "les plus récents restent");
}

static void test_settings()
{
    std::cout << "\n--- 3. Réglage : agent et configuration ---\n";
    const std::string path = "/tmp/gagent_test_mailbox_" + std::to_string(::getpid()) + ".cfg";
    auto write = [&](const std::string& text) { std::ofstream(path) << text; };

    write("master_port=40011\nunclaimed_limit=250\n");
    check(platform::PlatformConfig::fromFile(path).unclaimedLimit() == 250, "clé unclaimed_limit lue : 250");
    write("master_port=40011\n");
    check(platform::PlatformConfig::fromFile(path).unclaimedLimit() == 1000, "clé absente : 1000");
    for (const std::string bad : {"0", "-5", "beaucoup", "12x", ""}) {
        write("unclaimed_limit=" + bad + "\n");
        check(platform::PlatformConfig::fromFile(path).unclaimedLimit() == 1000,
              "valeur '" + bad + "' refusée : 1000 gardé");
    }
    std::remove(path.c_str());

    struct Stub : Agent { void setup() override {} };
    auto bus = std::make_shared<MockBus>();
    Stub a;
    a.setTransport(std::make_shared<MockTransport>(bus));
    const std::size_t from_config = platform::PlatformConfig::instance().unclaimedLimit();
    check(a.mailbox("a1")->unclaimedLimit() == from_config,
          "sans réglage : la limite de la configuration (" + std::to_string(from_config) + ")");
    a.setUnclaimedLimit(7);
    check(a.mailbox("a1")->unclaimedLimit() == 7, "Agent::setUnclaimedLimit : boîte déjà ouverte réglée");
    check(a.mailbox("a2")->unclaimedLimit() == 7, "et les boîtes ouvertes ensuite");
    a.setUnclaimedLimit(0);
    check(a.mailbox("a3")->unclaimedLimit() == 7, "zéro refusé : la limite reste");
    a.stopMailboxes();
}

static void test_routes()
{
    std::cout << "\n--- 4. Routes tenues à jour ---\n";
    Mailbox mb(nullptr, "bob");
    int woken = 0;
    const auto a = mb.openInbox([&] { ++woken; });
    const auto b = mb.openInbox();
    mb.push(msg("x1", "c1", P::INFORM, "proto"));
    mb.push(msg("x2", "c2", P::INFORM, "proto"));
    mb.push(msg("x3", "c1/fille"));
    check(mb.pending(Mailbox::UNCLAIMED) == 3, "aucune règle : trois messages non réclamés");

    mb.addRule(a, MessageTemplate::forProtocol("proto"));
    check(mb.pending(a) == 2 && woken == 2, "règle de protocole posée après coup : ses deux messages lui reviennent");
    mb.addRule(b, MessageTemplate::conversation("c1"));
    check(mb.pending(b) == 1 && mb.pending(a) == 1, "une règle de conversation passe avant celle du protocole");
    mb.addRule(a, MessageTemplate::conversationTree("c1"));
    check(mb.pending(a) == 2 && mb.pending(Mailbox::UNCLAIMED) == 0, "conversation mère : la fille est réclamée");
    mb.removeRule(b, MessageTemplate::conversation("c1"));
    check(mb.pending(a) == 3 && mb.pending(b) == 0, "règle retirée : le message revient à la règle suivante");
    same(drain(mb, a), "x1 x2 x3 ", "lus dans l'ordre d'arrivée");

    std::cout << "\n--- 5. conversation(\"\"), réponses d'un initiateur ---\n";
    mb.addRule(b, MessageTemplate::conversation(""));
    mb.push(msg("libre"));
    mb.push(msg("autre", "c9"));
    check(mb.pending(b) == 0 && mb.pending(Mailbox::UNCLAIMED) == 2,
          "une règle sur une conversation vide ne réclame rien");
    check(!MessageTemplate::conversation("").matches(msg("x")) && MessageTemplate::conversation("c").matches(msg("x", "c")),
          "conversation(\"\") n'accepte aucun message");
    drain(mb, Mailbox::UNCLAIMED);

    mb.addRule(a, MessageTemplate::conversationReplies("req-1", {P::REQUEST}));
    mb.addRule(b, MessageTemplate::forProtocol("fipa-request", {P::REQUEST, P::CANCEL}));
    mb.push(msg("demande", "req-1", P::REQUEST, "fipa-request"));
    mb.push(msg("accord", "req-1", P::AGREE, "fipa-request"));
    mb.push(msg("annule", "req-1", P::CANCEL, "fipa-request"));
    mb.push(msg("resultat", "req-1", P::INFORM, "fipa-request"));
    same(drain(mb, a), "accord resultat ", "initiateur : les réponses de sa conversation");
    same(drain(mb, b), "demande annule ", "participant du même agent : la demande et le CANCEL");
}

int main()
{
    std::cout << "=== test_mailbox ===\n";
    test_limit();
    test_settings();
    test_routes();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
