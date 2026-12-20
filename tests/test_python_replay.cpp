/*
 * test_python_replay.cpp - Enregistrer puis rejouer les échanges LLM (E7c)
 *
 *   1. Enregistrement (mode réel, script factice) : une ligne par échange,
 *      question sans identifiant de conversation, temps de réponse > 0
 *   2. Rejeu (SimExecutor, aucun script) : bonnes réponses, identifiants de
 *      la conversation courante, question répétée rejouée dans l'ordre,
 *      livraison à l'instant virtuel enregistré
 *   3. Deux rejeux -> trace JSON identique octet pour octet
 *   4. Question absente -> llm_replay_miss, puis expiration au délai ; une
 *      seule clé 'event' par ligne de trace
 *   5. replay_latency remplace le temps enregistré
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/python/PythonBehaviour.hpp>
#include <gagent/utils/Logger.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::python;
using namespace std::chrono_literals;

#ifndef GAGENT_SOURCE_DIR
#error "GAGENT_SOURCE_DIR doit être défini par CMake"
#endif

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n" << std::flush;
    cond ? g_ok++ : g_fail++;
}

static int count(const std::string& t, const std::string& needle)
{
    int n = 0;
    for (auto p = t.find(needle); p != std::string::npos; p = t.find(needle, p + 1)) ++n;
    return n;
}

static ACLMessage question(const std::string& content, const std::string& conv,
                           const std::string& rw)
{
    ACLMessage m(ACLMessage::Performative::REQUEST);
    m.setSender(AgentIdentifier{"client"});
    m.addReceiver(AgentIdentifier{"llm"});
    m.setContent(content);
    m.setConversationId(conv);
    m.setReplyWith(rw);
    return m;
}

const std::vector<std::string> QUESTIONS = {"bonjour", "plan ?", "bonjour"};

// -- 1. Enregistrement (mode réel) -------------------------------------------

class Plain : public Agent {
public:
    explicit Plain(std::string name, std::shared_ptr<ITransport> t = nullptr) {
        setAgentName(std::move(name));
        if (t) setTransport(std::move(t));
    }
    void setup() override {}
};

static void record_cassette(const std::string& path)
{
    std::cout << "\n--- 1. Enregistrement (mode réel) ---\n";
    auto bus = std::make_shared<MockBus>();
    Plain llm("llm", std::make_shared<MockTransport>(bus));
    PythonConfig cfg;
    cfg.script      = std::string(GAGENT_SOURCE_DIR) + "/tests/python/replay_source.py";
    cfg.tick_ms     = 0;
    cfg.record_path = path;
    auto* py = new PythonBehaviour(&llm, "llm", cfg);
    llm.addBehaviour(py);
    RealExecutor ex;
    ex.add(llm);
    std::thread th([&] { ex.run(); });

    int got = 0;
    for (std::size_t i = 0; i < QUESTIONS.size(); ++i) {
        MockTransport(bus).send("llm", question(QUESTIONS[i], "conv-rec-" + std::to_string(i),
                                                "rw-rec-" + std::to_string(i)));
        auto end = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < end) {
            if (bus->poll("client")) { ++got; break; }
            std::this_thread::sleep_for(10ms);
        }
    }
    llm.doDelete();
    th.join();
    delete py;

    std::ifstream in(path);
    std::vector<nlohmann::json> lines;
    for (std::string l; std::getline(in, l);) if (!l.empty()) lines.push_back(nlohmann::json::parse(l));

    // start + 3 messages
    bool shape = lines.size() == 4;
    bool clean = true, latency = true;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const auto& q = lines[i]["request"];
        clean   = clean && q["event"] == "message" && !q["msg"].contains("conversation_id")
                        && !q["msg"].contains("reply_with") && !q.contains("id");
        latency = latency && lines[i]["latency_us"].get<std::int64_t>() > 0;
    }
    check(got == 3, "le script a répondu aux 3 questions");
    check(shape, "cassette : 4 lignes (start + 3 messages) ; obtenu " + std::to_string(lines.size()));
    check(clean, "questions enregistrées sans id ni identifiants de conversation");
    check(latency && lines.size() == 4 && lines[1]["conversation_id"] == "conv-rec-0",
          "temps de réponse > 0 et identifiants d'origine gardés à part");
}

// -- 2-5. Rejeu (simulation) -------------------------------------------------

struct Reply {
    std::string  content, conv, in_reply_to;
    std::int64_t at_ms;
};

/** Pose les questions à t = 0, 1 s, 2 s... et note les réponses. */
class Client : public Behaviour {
public:
    Client(Agent* ag, std::vector<std::string> qs, std::vector<Reply>& out)
        : Behaviour(ag), qs_(std::move(qs)), out_(out) { listen("client"); }
    void onStart() override { claim(MessageTemplate::any()); }
    void action() override {
        while (auto m = receive())
            out_.push_back({m->getContent(), m->getConversationId(), m->getInReplyTo(),
                            time::toMicros(now()) / 1000});
        const auto t = now();
        if (next_ < qs_.size() && t >= time::fromMicros(std::int64_t(next_) * 1'000'000)) {
            send(question(qs_[next_], "conv-sim-" + std::to_string(next_),
                          "rw-sim-" + std::to_string(next_)));
            ++next_;
        }
        if (next_ < qs_.size()) blockUntil(time::fromMicros(std::int64_t(next_) * 1'000'000));
        else                    block();
    }
    bool done() override { return false; }
private:
    std::vector<std::string> qs_;
    std::vector<Reply>& out_;
    std::size_t next_ = 0;
};

static std::vector<Reply> replay(const std::string& path, std::vector<std::string> qs,
                                 std::string* trace = nullptr,
                                 std::optional<laws::DelayLaw> law = std::nullopt)
{
    std::vector<Reply> replies;
    std::ostringstream out;
    Logger::getInstance().setJsonSink(&out);
    {
        PythonConfig cfg;
        cfg.replay_path        = path;
        cfg.tick_ms            = 0;
        cfg.request_timeout_ms = 3000;
        cfg.replay_latency     = law;
        Plain llm("llm"), client("client");
        llm.addBehaviour(new PythonBehaviour(&llm, "llm", cfg));
        client.addBehaviour(new Client(&client, std::move(qs), replies));

        SimExecutor::Options o;
        o.seed = 1;   // transport sans délai : seules comptent les latences rejouées
        SimExecutor sim(o);
        sim.add(llm);
        sim.add(client);
        sim.runUntil(time::fromMicros(20'000'000));
    }
    Logger::getInstance().setJsonSink(nullptr);
    if (trace) *trace = out.str();
    return replies;
}

int main()
{
    std::cout << "=== test_python_replay ===\n";
    const std::string path = std::filesystem::absolute(
        "cassette-test-" + std::to_string(::getpid()) + ".jsonl").string();
    std::filesystem::remove(path);
    record_cassette(path);

    // Latences enregistrées, pour les instants attendus
    std::vector<std::int64_t> lat;
    {
        std::ifstream in(path);
        for (std::string l; std::getline(in, l);)
            if (!l.empty()) lat.push_back(nlohmann::json::parse(l)["latency_us"].get<std::int64_t>() / 1000);
    }

    std::cout << "\n--- 2. Rejeu (simulation, aucun script) ---\n";
    std::string t1, t2;
    auto r = replay(path, QUESTIONS, &t1);
    check(r.size() == 3, "3 réponses rejouées ; obtenu " + std::to_string(r.size()));
    if (r.size() == 3) {
        check(r[0].content == "réponse n°1 à bonjour" && r[1].content == "réponse n°1 à plan ?"
              && r[2].content == "réponse n°2 à bonjour",
              "bonnes réponses ; question répétée rejouée dans l'ordre (n°1 puis n°2)");
        check(r[0].conv == "conv-sim-0" && r[2].conv == "conv-sim-2"
              && r[0].in_reply_to == "rw-sim-0" && r[2].in_reply_to == "rw-sim-2",
              "identifiants de la conversation courante (pas ceux de l'enregistrement)");
        check(lat.size() == 4 && r[0].at_ms == lat[1] && r[1].at_ms == 1000 + lat[2]
              && r[2].at_ms == 2000 + lat[3],
              "livrées à l'instant virtuel question + temps enregistré (" +
              std::to_string(r[0].at_ms) + ", " + std::to_string(r[1].at_ms) + ", " +
              std::to_string(r[2].at_ms) + " ms)");
    }

    std::cout << "\n--- 3. Déterminisme ---\n";
    replay(path, QUESTIONS, &t2);
    check(!t1.empty() && t1 == t2, "deux rejeux : trace identique octet pour octet");

    std::cout << "\n--- 4. Question absente ---\n";
    std::string t4;
    auto miss = replay(path, {"question jamais vue"}, &t4);
    check(miss.empty() && count(t4, "\"llm_replay_miss\"") == 1,
          "llm_replay_miss tracé, aucune réponse");
    {
        bool at_3s = false;
        std::istringstream lines(t4);
        for (std::string l; std::getline(lines, l);)
            if (l.find("\"event\":\"llm_timeout\"") != std::string::npos &&
                l.find("\"vt_us\":3000000,") != std::string::npos) at_3s = true;
        check(at_3s, "la question expire à 3 000 ms virtuelles (délai configuré)");
    }
    {
        // Une seule clé "event" par ligne : sinon jq ne garde que la dernière.
        std::istringstream lines(t1 + t4);
        int bad = 0, n = 0;
        for (std::string l; std::getline(lines, l);) {
            if (l.empty()) continue;
            ++n;
            if (count(l, "\"event\":") != 1) ++bad;
        }
        check(n > 0 && bad == 0 && count(t4, "\"kind\":\"message\"") >= 1,
              "trace : une seule clé 'event' par ligne (type de requête dans 'kind') ; " +
              std::to_string(bad) + " ligne(s) fautive(s) sur " + std::to_string(n));
    }

    std::cout << "\n--- 5. Temps de réponse tiré d'une loi ---\n";
    auto fixed = replay(path, {"plan ?"}, nullptr, laws::constant(50ms));
    check(fixed.size() == 1 && fixed[0].at_ms == 50, "replay_latency = 50 ms : réponse à 50 ms");

    std::filesystem::remove(path);
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
