/*
 * test_mailbox_stress.cpp — Lecture concurrente d'une même file : aucune
 *                           perte, aucun mauvais aiguillage
 *
 * Défaut corrigé : plusieurs threads de behaviours appelaient zmq_poll /
 * zmq_msg_recv sur le MÊME socket PULL (comportement indéfini : un socket ZMQ
 * n'est pas thread-safe), et le premier réveillé emportait le message,
 * qu'il le concerne ou non.
 *
 * Scénario (vrai ZeroMQ, un seul processus) : K threads consommateurs
 * réclament chacun « leur » conversation sur la même file ; un thread
 * émetteur envoie M messages par conversation, entrelacés, plus S messages
 * que personne ne réclame. Le lecteur ZMQ unique (ZmqReader) lit le socket ;
 * la boîte aux lettres aiguille.
 *
 * Vérifie : chaque consommateur reçoit exactement ses M messages, dans
 * l'ordre d'envoi, et aucun autre ; les S messages parasites restent en
 * file par défaut. À exécuter aussi sous ThreadSanitizer
 * (-DGAGENT_SANITIZE=thread) : aucune course ne doit être signalée.
 *
 * `test_mailbox_stress --legacy` rejoue l'ancien schéma (chaque thread lit
 * lui-même le socket et écarte ce qui ne le concerne pas) pour montrer
 * l'échec. Hors CTest : il est censé échouer.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/messaging/AclMQ.hpp>
#include <gagent/messaging/Mailbox.hpp>
#include <gagent/messaging/ZmqTransport.hpp>

#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

using namespace gagent;
using namespace gagent::messaging;

static constexpr int K = 8;     // consommateurs (behaviours concurrents)
static constexpr int M = 250;   // messages par conversation
static constexpr int S = 20;    // messages non réclamés

class StubAgent : public Agent {
public:
    void setup() override {}
};

struct Consumer {
    int  received   = 0;
    int  out_of_order = 0;
    int  foreign    = 0;
};

static ACLMessage make(const std::string& to, const std::string& conv, int seq)
{
    ACLMessage m(ACLMessage::Performative::INFORM);
    m.setSender(AgentIdentifier{"sender"});
    m.addReceiver(AgentIdentifier{to});
    m.setConversationId(conv);
    m.setContent(std::to_string(seq));
    return m;
}

static int g_send_failures = 0;   // acl_send refusé (file d'envoi pleine)

static void send_all(const std::string& name)
{
    auto send = [&](const ACLMessage& m) { if (!acl_send(name, m)) ++g_send_failures; };
    // Entrelacement : seq 0 de chaque conversation, puis seq 1, etc. ; un
    // parasite tous les M*K/S messages.
    int stray = 0, n = 0;
    for (int seq = 0; seq < M; ++seq) {
        for (int k = 0; k < K; ++k) {
            send(make(name, "c" + std::to_string(k), seq));
            if (++n % (M * K / S) == 0 && stray < S)
                send(make(name, "nobody-" + std::to_string(stray++), 0));
        }
    }
    while (stray < S) send(make(name, "nobody-" + std::to_string(stray++), 0));
}

static int run_mailbox(const std::string& name)
{
    StubAgent ag;
    ag.setTransport(std::make_shared<ZmqTransport>());
    auto mb = ag.mailbox(name);          // lie le socket, lecteur unique

    std::vector<Consumer> cons(K);
    std::vector<std::thread> threads;
    std::atomic<int> ready{0};
    for (int k = 0; k < K; ++k) {
        threads.emplace_back([&, k] {
            Inbox in(mb);
            in.addRule(MessageTemplate::conversation("c" + std::to_string(k)));
            ready++;
            int expected = 0;
            while (cons[k].received < M) {
                auto m = in.take(5000);
                if (!m) break;                                   // perte
                if (m->getConversationId() != "c" + std::to_string(k)) { cons[k].foreign++; continue; }
                if (std::stoi(m->getContent()) != expected) cons[k].out_of_order++;
                expected = std::stoi(m->getContent()) + 1;
                cons[k].received++;
            }
        });
    }
    while (ready < K) std::this_thread::yield();

    std::thread sender([&] { send_all(name); });
    sender.join();
    for (auto& t : threads) t.join();

    // Laisser le lecteur déposer les derniers parasites.
    for (int i = 0; i < 100 && mb->pending(Mailbox::UNCLAIMED) < (std::size_t)S; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

    int ok = 0, fail = 0;
    auto check = [&](bool c, const std::string& l) {
        std::cout << "  [" << (c ? "OK  " : "FAIL") << "] " << l << "\n";
        c ? ok++ : fail++;
    };
    int total = 0, ooo = 0, foreign = 0;
    for (auto& c : cons) { total += c.received; ooo += c.out_of_order; foreign += c.foreign; }
    check(g_send_failures == 0, "aucun envoi refusé par ZeroMQ (" + std::to_string(g_send_failures) + ")");
    check(total == K * M, "messages reçus : " + std::to_string(total) + "/" + std::to_string(K * M));
    check(foreign == 0, "aucun message d'une autre conversation reçu");
    check(ooo == 0, "chaque conversation reçue dans l'ordre d'envoi");
    check(mb->pending(Mailbox::UNCLAIMED) == (std::size_t)S,
          "les " + std::to_string(S) + " messages non réclamés attendent en file par défaut");

    ag.unlinkMailbox(name);
    std::cout << "=== " << ok << " OK, " << fail << " FAIL ===\n";
    return fail == 0 ? 0 : 1;
}

// Ancien schéma : chaque thread lit le socket et écarte ce qui n'est pas à lui.
static int run_legacy(const std::string& name)
{
    acl_bind_direct(name);
    std::vector<Consumer> cons(K);
    std::vector<std::thread> threads;
    for (int k = 0; k < K; ++k) {
        threads.emplace_back([&, k] {
            while (cons[k].received < M) {
                auto m = acl_receive_direct(name, 1000);
                if (!m) break;
                if (m->getConversationId() != "c" + std::to_string(k)) continue;   // perdu
                cons[k].received++;
            }
        });
    }
    std::thread sender([&] { send_all(name); });
    sender.join();
    for (auto& t : threads) t.join();
    int total = 0;
    for (auto& c : cons) total += c.received;
    std::cout << "  ancien schéma : " << total << "/" << K * M << " messages reçus par leur destinataire\n";
    acl_unlink_direct(name);
    return total == K * M ? 0 : 1;
}

int main(int argc, char** argv)
{
    const std::string name = "stress-" + std::to_string(::getpid());
    const bool legacy = argc > 1 && std::strcmp(argv[1], "--legacy") == 0;
    std::cout << "=== test_mailbox_stress (" << (legacy ? "ancien schéma" : "boîte aux lettres")
              << ", " << K << " threads × " << M << " messages) ===\n";
    return legacy ? run_legacy(name) : run_mailbox(name);
}
