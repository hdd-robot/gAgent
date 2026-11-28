/*
 * test_tools.cpp - Outils proposés à un LLM (E7b, pas 2)
 *
 *   1. ToolRegistry seul : déclaration (noms, doublons, schéma), description
 *      au format MCP, vérification des arguments, appel (exception,
 *      résultat qui n'est pas du JSON, outil inconnu)
 *   2. PythonBehaviour + script factice (mode réel) : liste des outils au
 *      démarrage, action call -> événement tool_result -> réponse du script ;
 *      erreurs renvoyées au script avec leur raison
 *   3. Outil long (runAsync) : l'agent continue de répondre pendant le calcul
 *   4. Rejeu en simulation : l'outil s'exécute vraiment, son résultat arrive
 *      après sim_duration (temps virtuel) ; deux rejeux -> même trace
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/python/PythonBehaviour.hpp>
#include <gagent/tools/ToolRegistry.hpp>
#include <gagent/utils/Logger.hpp>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

using namespace gagent;
using namespace gagent::messaging;
using namespace gagent::python;
using namespace gagent::tools;
using namespace std::chrono_literals;
using json = nlohmann::json;

#ifndef GAGENT_SOURCE_DIR
#error "GAGENT_SOURCE_DIR doit être défini par CMake"
#endif

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n" << std::flush;
    cond ? g_ok++ : g_fail++;
}

template <class F>
static bool throws(F f)
{
    try { f(); } catch (const std::invalid_argument&) { return true; }
    return false;
}

static std::atomic<int> g_slow_calls{0};

/** add(a, b), boom (lève une exception), slow (long : 300 ms réelles, 100 ms simulées). */
static std::shared_ptr<ToolRegistry> make_tools()
{
    auto reg = std::make_shared<ToolRegistry>();
    ToolSpec add;
    add.name         = "add";
    add.description  = "Additionne deux nombres";
    add.input_schema = R"({"type":"object",
        "properties":{"a":{"type":"number"},"b":{"type":"number"}},"required":["a","b"]})";
    reg->add(add, [](const std::string& args) {
        const json a = json::parse(args);
        return ToolResult::success(json(a["a"].get<double>() + a["b"].get<double>()).dump());
    });

    ToolSpec boom;
    boom.name        = "boom";
    boom.description = "Échoue toujours";
    reg->add(boom, [](const std::string&) -> ToolResult { throw std::runtime_error("panne"); });

    ToolSpec slow;
    slow.name         = "slow";
    slow.description  = "Calcul long";
    slow.long_running = true;
    slow.sim_duration = laws::constant(100ms);
    reg->add(slow, [](const std::string&) {
        ++g_slow_calls;
        std::this_thread::sleep_for(300ms);
        return ToolResult::success("\"fini\"");
    });
    return reg;
}

// -- 1. Registre seul --------------------------------------------------------

static void registry_alone()
{
    std::cout << "\n--- 1. ToolRegistry seul ---\n";
    auto reg = make_tools();
    auto noop = [](const std::string&) { return ToolResult::success(); };

    ToolSpec bad;
    bad.name = "add";
    check(throws([&] { reg->add(bad, noop); }), "nom déjà pris : refusé");
    bad.name = "deux mots";
    check(throws([&] { reg->add(bad, noop); }), "nom avec une espace : refusé");
    bad.name = "a.b";
    check(throws([&] { reg->add(bad, noop); }), "nom avec un point : refusé (API des LLM)");
    bad.name = std::string(65, 'x');
    check(throws([&] { reg->add(bad, noop); }), "nom de plus de 64 caractères : refusé");
    bad.name = "ok_name"; bad.input_schema = "[1,2]";
    check(throws([&] { reg->add(bad, noop); }), "schéma qui n'est pas un objet JSON : refusé");
    bad.input_schema = R"({"type":"object"})";
    check(throws([&] { reg->add(bad, nullptr); }), "fonction vide : refusée");

    const json d = json::parse(reg->describe());
    check(d.is_array() && d.size() == 3 && d[0]["name"] == "add" &&
          d[0].contains("description") && d[0]["inputSchema"]["required"][1] == "b",
          "describe() : liste au format MCP (name, description, inputSchema)");

    check(reg->checkArgs("add", R"({"a":1,"b":2})").empty(), "arguments conformes acceptés");
    check(reg->checkArgs("add", R"({"a":1})") == "argument manquant : b", "argument manquant détecté");
    check(reg->checkArgs("add", R"({"a":"1","b":2})") == "argument a : type number attendu",
          "mauvais type détecté");
    check(reg->checkArgs("add", "[1]") == "arguments : un objet JSON est attendu",
          "arguments qui ne sont pas un objet : refusés");
    check(reg->checkArgs("add", "{a:1") == "arguments : JSON invalide", "JSON invalide : refusé");

    auto r = reg->call("add", R"({"a":2,"b":3})");
    check(r.ok && json::parse(r.content) == 5.0, "add(2, 3) = 5");
    r = reg->call("boom", "{}");
    check(!r.ok && r.error == "erreur de l'outil : panne", "exception de l'outil -> échec, avec la raison");
    r = reg->call("nope", "{}");
    check(!r.ok && r.error == "outil inconnu : nope", "outil inconnu -> échec");

    ToolRegistry other;
    ToolSpec junk; junk.name = "junk";
    other.add(junk, [](const std::string&) { return ToolResult::success("pas du json"); });
    r = other.call("junk", "{}");
    check(!r.ok && r.error == "résultat de l'outil : JSON invalide", "résultat qui n'est pas du JSON -> échec");
}

// -- 2-3. Mode réel ----------------------------------------------------------

class Plain : public Agent {
public:
    explicit Plain(std::string name, std::shared_ptr<ITransport> t = nullptr) {
        setAgentName(std::move(name));
        if (t) setTransport(std::move(t));
    }
    void setup() override {}
};

static ACLMessage question(const std::string& content, int n)
{
    ACLMessage m(ACLMessage::Performative::REQUEST);
    m.setSender(AgentIdentifier{"client"});
    m.addReceiver(AgentIdentifier{"llm"});
    m.setContent(content);
    m.setConversationId("conv-" + std::to_string(n));
    m.setReplyWith("rw-" + std::to_string(n));
    return m;
}

/**
 * Lance l'agent 'llm' (script tool_user.py) en mode réel et lui envoie les
 * questions ; sequential : attendre chaque réponse avant la question suivante.
 * Retourne les réponses dans l'ordre d'arrivée (contenu).
 */
static std::vector<std::string> run_real(const std::vector<std::string>& qs, bool sequential,
                                         const std::string& record_path = "")
{
    auto bus = std::make_shared<MockBus>();
    Plain llm("llm", std::make_shared<MockTransport>(bus));
    PythonConfig cfg;
    cfg.script      = std::string(GAGENT_SOURCE_DIR) + "/tests/python/tool_user.py";
    cfg.tick_ms     = 0;
    cfg.tools       = make_tools();
    cfg.record_path = record_path;
    auto* py = new PythonBehaviour(&llm, "llm", cfg);
    llm.addBehaviour(py);
    RealExecutor ex;
    ex.add(llm);
    std::thread th([&] { ex.run(); });

    std::vector<std::string> replies;
    auto wait_for = [&](std::size_t n) {
        auto end = std::chrono::steady_clock::now() + 10s;
        while (replies.size() < n && std::chrono::steady_clock::now() < end) {
            if (auto m = bus->poll("client")) replies.push_back(m->getContent());
            else std::this_thread::sleep_for(5ms);
        }
    };
    for (std::size_t i = 0; i < qs.size(); ++i) {
        MockTransport(bus).send("llm", question(qs[i], int(i)));
        if (sequential) wait_for(i + 1);
    }
    wait_for(qs.size());

    llm.doDelete();
    th.join();
    delete py;
    return replies;
}

static void real_mode()
{
    std::cout << "\n--- 2. Appels d'outils (mode réel, script factice) ---\n";
    const std::vector<std::string> qs = {
        "tools?",
        R"({"tool":"add","args":{"a":2,"b":3}})",
        R"({"tool":"add","args":{"a":2}})",
        R"({"tool":"add","args":{"a":"deux","b":3}})",
        R"({"tool":"nope"})",
        R"({"tool":"boom"})",
    };
    auto r = run_real(qs, true);
    check(r.size() == qs.size(), "une réponse par question ; obtenu " + std::to_string(r.size()));
    if (r.size() != qs.size()) return;
    check(r[0] == "add,boom,slow (format MCP)", "le script reçoit la liste des outils au démarrage : " + r[0]);
    check(r[1] == "5.0", "call add(2, 3) -> tool_result 5 -> réponse du script : " + r[1]);
    check(r[2] == "erreur: argument manquant : b", "argument manquant : erreur renvoyée au script");
    check(r[3] == "erreur: argument a : type number attendu", "mauvais type : erreur renvoyée au script");
    check(r[4] == "erreur: outil inconnu : nope", "outil inconnu : erreur renvoyée au script");
    check(r[5] == "erreur: erreur de l'outil : panne", "exception de l'outil : erreur renvoyée au script");

    std::cout << "\n--- 3. Outil long : l'agent ne l'attend pas ---\n";
    const int before = g_slow_calls;
    auto o = run_real({R"({"tool":"slow"})", R"({"tool":"add","args":{"a":1,"b":1}})"}, false);
    check(o.size() == 2 && o[0] == "2.0" && o[1] == "\"fini\"",
          "add, demandé après slow, répond avant lui (slow tourne sur un worker)");
    check(g_slow_calls - before == 1, "slow exécuté une fois");
}

// -- 4. Rejeu en simulation --------------------------------------------------

class Asker : public Behaviour {
public:
    Asker(Agent* ag, std::string q, std::vector<std::pair<std::string, std::int64_t>>& out)
        : Behaviour(ag), q_(std::move(q)), out_(out) { listen("client"); }
    void onStart() override { claim(MessageTemplate::any()); send(question(q_, 0)); }
    void action() override {
        while (auto m = receive()) out_.push_back({m->getContent(), time::toMicros(now())});
        block();
    }
    bool done() override { return false; }
private:
    std::string q_;
    std::vector<std::pair<std::string, std::int64_t>>& out_;
};

static std::vector<std::pair<std::string, std::int64_t>>
replay(const std::string& path, const std::string& q, std::string* trace)
{
    std::vector<std::pair<std::string, std::int64_t>> replies;
    std::ostringstream out;
    Logger::getInstance().setJsonSink(&out);
    {
        PythonConfig cfg;
        cfg.replay_path = path;
        cfg.tick_ms     = 0;
        cfg.tools       = make_tools();
        Plain llm("llm"), client("client");
        llm.addBehaviour(new PythonBehaviour(&llm, "llm", cfg));
        client.addBehaviour(new Asker(&client, q, replies));
        SimExecutor::Options o;
        o.seed = 1;   // transport sans délai
        SimExecutor sim(o);
        sim.add(llm);
        sim.add(client);
        sim.runUntil(time::fromMicros(20'000'000));
    }
    Logger::getInstance().setJsonSink(nullptr);
    if (trace) *trace = out.str();
    return replies;
}

static void replay_mode()
{
    std::cout << "\n--- 4. Rejeu en simulation ---\n";
    const std::string path = std::filesystem::absolute(
        "tools-cassette-" + std::to_string(::getpid()) + ".jsonl").string();
    std::filesystem::remove(path);
    const std::string q = R"({"tool":"slow"})";
    auto rec = run_real({q}, true, path);
    check(rec.size() == 1 && rec[0] == "\"fini\"", "enregistrement : réponse reçue");

    std::vector<json> lines;
    {
        std::ifstream in(path);
        for (std::string l; std::getline(in, l);) if (!l.empty()) lines.push_back(json::parse(l));
    }
    // start, message (-> call), tool_result (-> réponse)
    const bool shape = lines.size() == 3 && lines[2]["request"]["event"] == "tool_result";
    check(shape, "cassette : start, message, tool_result ; obtenu " + std::to_string(lines.size()) + " lignes");
    if (!shape) { std::filesystem::remove(path); return; }
    const std::int64_t l1 = lines[1]["latency_us"].get<std::int64_t>();   // µs
    const std::int64_t l2 = lines[2]["latency_us"].get<std::int64_t>();

    const int before = g_slow_calls;
    std::string t1, t2;
    auto r = replay(path, q, &t1);
    check(r.size() == 1 && r[0].first == "\"fini\"", "rejeu : même réponse, sans script");
    check(g_slow_calls - before == 1, "l'outil s'exécute vraiment au rejeu");
    check(l1 > 0 && l2 > 0 && r.size() == 1 && r[0].second == l1 + 100'000 + l2,
          "réponse à " + std::to_string(l1) + " + 100 000 (durée simulée de l'outil) + " +
          std::to_string(l2) + " µs virtuelles ; obtenu " +
          (r.empty() ? std::string("rien") : std::to_string(r[0].second)));
    check(t1.find("\"event\":\"tool_call\"") != std::string::npos &&
          t1.find("\"event\":\"tool_result\"") != std::string::npos,
          "trace : tool_call et tool_result");
    replay(path, q, &t2);
    check(!t1.empty() && t1 == t2, "deux rejeux : trace identique octet pour octet");
    std::filesystem::remove(path);
}

int main()
{
    std::cout << "=== test_tools ===\n";
    registry_alone();
    real_mode();
    replay_mode();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
