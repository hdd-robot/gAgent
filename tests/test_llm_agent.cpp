/*
 * test_llm_agent.cpp — LlmAgent : un agent LLM par héritage (E7b)
 *
 * Coordinateur hérite de LlmAgent : script (configure), outils
 * (declareTools), garde-fou (declareValidators) et un behaviour C++ en plus
 * (setupBehaviours).
 *
 *   1. Assemblage : behaviour LLM, outils et validateurs en place
 *   2. Mode réel : le LLM voit les outils, s'en sert, le garde-fou refuse ;
 *      un message réclamé par le behaviour C++ ne va pas au LLM
 *   3. Simulation : le même agent, en rejeu, refait la même chose
 *   4. Outils déclarés au mauvais endroit (PythonConfig::tools) : refusé
 *   5. De bout en bout avec gagent_py.llm (faux client OpenAI dans le
 *      script) : le LLM reçoit les outils, demande assign, le garde-fou
 *      refuse la troisième tâche, le LLM reçoit l'erreur
 */

#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/python/LlmAgent.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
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

/** Behaviour C++ ordinaire : répond « pong » aux QUERY-REF. */
class Pong : public Behaviour {
public:
    Pong(Agent* ag, const std::string& name) : Behaviour(ag), name_(name) { listen(name); }
    void onStart() override {
        claim(MessageTemplate::forPerformatives({ACLMessage::Performative::QUERY_REF}));
    }
    void action() override {
        while (auto m = receive()) {
            ACLMessage r = m->createReply(ACLMessage::Performative::INFORM);
            r.setSender(AgentIdentifier{name_});
            r.setContent("pong");
            send(r);
        }
        block();
    }
    bool done() override { return false; }
private:
    std::string name_;
};

/** L'agent LLM de l'utilisateur. */
class Coordinateur : public LlmAgent {
public:
    explicit Coordinateur(PythonConfig base, std::string script = "tool_user.py")
        : base_(std::move(base)), script_(std::move(script)) {
        setAgentName("coordinateur");
    }
    int confiees = 0;   // tâches effectivement confiées

protected:
    void configure(PythonConfig& cfg) override {
        cfg = base_;
        cfg.script  = std::string(GAGENT_SOURCE_DIR) + "/tests/python/" + script_;
        cfg.tick_ms = 0;
    }
    void declareTools(ToolRegistry& outils) override {
        ToolSpec add;
        add.name = "add";
        add.description = "Additionne deux nombres";
        add.input_schema = R"({"type":"object","properties":{"a":{"type":"number"},
            "b":{"type":"number"}},"required":["a","b"]})";
        outils.add(add, [](const std::string& args) {
            const json a = json::parse(args);
            return ToolResult::success(json(a["a"].get<double>() + a["b"].get<double>()).dump());
        });

        ToolSpec assign;
        assign.name         = "assign";
        assign.description  = "Confie une tâche à un exécutant";
        assign.world_effect = true;
        assign.input_schema = R"({"type":"object","properties":{"task":{"type":"string"}},
            "required":["task"]})";
        outils.add(assign, [this](const std::string& args) {
            ++confiees;
            return ToolResult::success(json{{"assigned", json::parse(args)["task"]}}.dump());
        });
    }
    void declareValidators(ToolRegistry& outils) override {
        outils.addValidator(std::make_shared<FunctionValidator>("capacite",
            [this](const ProposedAction&) {
                return confiees < 2 ? Verdict::accept() : Verdict::reject("capacité atteinte");
            }));
    }
    void setupBehaviours() override { addBehaviour(new Pong(this, "coordinateur")); }

private:
    PythonConfig base_;
    std::string  script_;
};

static ACLMessage question(const std::string& content, int n,
                           ACLMessage::Performative p = ACLMessage::Performative::REQUEST)
{
    ACLMessage m(p);
    m.setSender(AgentIdentifier{"client"});
    m.addReceiver(AgentIdentifier{"coordinateur"});
    m.setContent(content);
    m.setConversationId("conv-" + std::to_string(n));
    m.setReplyWith("rw-" + std::to_string(n));
    return m;
}

const std::vector<std::string> ASSIGNS = {
    R"({"tool":"assign","args":{"task":"t1"}})",
    R"({"tool":"assign","args":{"task":"t2"}})",
    R"({"tool":"assign","args":{"task":"t3"}})",
};

// ── 1-2. Mode réel ──────────────────────────────────────────────────────────

static void real_mode(const std::string& cassette)
{
    auto bus = std::make_shared<MockBus>();
    PythonConfig base;
    base.record_path = cassette;
    Coordinateur c(base);
    c.setTransport(std::make_shared<MockTransport>(bus));
    // Comme Agent::_init() dans le processus de l'agent : setup(), puis l'exécuteur.
    static_cast<Agent&>(c).setup();
    RealExecutor ex;
    ex.add(c);

    std::thread th([&] { ex.run(); });
    std::vector<std::string> replies;
    auto ask = [&](const ACLMessage& m) {
        MockTransport(bus).send("coordinateur", m);
        auto end = std::chrono::steady_clock::now() + 10s;
        const std::size_t want = replies.size() + 1;
        while (replies.size() < want && std::chrono::steady_clock::now() < end) {
            if (auto r = bus->poll("client")) replies.push_back(r->getContent());
            else std::this_thread::sleep_for(5ms);
        }
    };
    ask(question("tools?", 0));

    std::cout << "\n--- 1. Assemblage ---\n";
    check(c.llm() != nullptr, "le behaviour LLM est créé par LlmAgent");
    check(c.tools().size() == 2 && c.tools().validatorCount() == 1,
          "outils (2) et validateur (1) déclarés par la sous-classe");
    ask(question(R"({"tool":"add","args":{"a":2,"b":3}})", 1));
    for (std::size_t i = 0; i < ASSIGNS.size(); ++i) ask(question(ASSIGNS[i], int(10 + i)));
    ask(question("ping", 20, ACLMessage::Performative::QUERY_REF));
    const int protocol = c.llm() ? c.llm()->protocolVersion() : 0;
    c.doDelete();
    th.join();
    // Sans fork, l'exécuteur est détruit avant l'agent : arrêter le script
    // d'abord (comme « delete py » dans les autres tests), pour que son
    // thread lecteur ne remette plus rien à un agent sans exécuteur.
    if (c.llm()) c.llm()->onEnd();

    std::cout << "\n--- 2. Mode réel ---\n";
    check(replies.size() == 6, "une réponse par message ; obtenu " + std::to_string(replies.size()));
    if (replies.size() != 6) return;
    check(protocol == 2, "le script parle le protocole v2");
    check(replies[0] == "add,assign (format MCP)", "le LLM reçoit les outils de declareTools : " + replies[0]);
    check(replies[1] == "5.0", "le LLM se sert d'un outil : add(2, 3) = " + replies[1]);
    check(replies[2] == R"({"assigned": "t1"})" && replies[3] == R"({"assigned": "t2"})",
          "deux tâches confiées");
    check(replies[4] == "refus(capacite): refusé par capacite : capacité atteinte" && c.confiees == 2,
          "troisième : refusée par le validateur de declareValidators, rien d'exécuté");
    check(replies[5] == "pong", "QUERY-REF : traité par le behaviour C++ de setupBehaviours, pas par le LLM");
}

// ── 5. De bout en bout avec gagent_py.llm ───────────────────────────────────

static void end_to_end()
{
    std::cout << "\n--- 5. De bout en bout : gagent_py.llm + outils + garde-fou ---\n";
    auto bus = std::make_shared<MockBus>();
    Coordinateur c(PythonConfig{}, "llm_e2e.py");
    c.setTransport(std::make_shared<MockTransport>(bus));
    static_cast<Agent&>(c).setup();
    RealExecutor ex;
    ex.add(c);
    std::thread th([&] { ex.run(); });

    std::vector<std::string> replies;
    for (int i = 1; i <= 3; ++i) {
        MockTransport(bus).send("coordinateur", question("t" + std::to_string(i), 30 + i));
        auto end = std::chrono::steady_clock::now() + 10s;
        while (replies.size() < std::size_t(i) && std::chrono::steady_clock::now() < end) {
            if (auto r = bus->poll("client")) replies.push_back(r->getContent());
            else std::this_thread::sleep_for(5ms);
        }
    }
    c.doDelete();
    th.join();
    if (c.llm()) c.llm()->onEnd();

    check(replies.size() == 3, "trois réponses ; obtenu " + std::to_string(replies.size()));
    if (replies.size() != 3) return;
    check(replies[0] == R"(résultat : {"assigned": "t1"})" &&
          replies[1] == R"(résultat : {"assigned": "t2"})",
          "le LLM voit l'outil, l'appelle, reçoit le résultat et répond : " + replies[0]);
    check(replies[2] == "résultat : erreur : refusé par capacite : capacité atteinte" &&
          c.confiees == 2,
          "troisième : le garde-fou refuse, le LLM reçoit l'erreur : " + replies[2]);
}

// ── 3. Simulation (rejeu) ───────────────────────────────────────────────────

class Asker : public Behaviour {
public:
    Asker(Agent* ag, std::vector<std::string>& out) : Behaviour(ag), out_(out) { listen("client"); }
    void onStart() override { claim(MessageTemplate::any()); }
    void action() override {
        while (auto m = receive()) out_.push_back(m->getContent());
        const auto t = now();
        if (next_ < ASSIGNS.size() && t >= time::fromMicros(std::int64_t(next_) * 1'000'000)) {
            send(question(ASSIGNS[next_], int(10 + next_)));
            ++next_;
        }
        if (next_ < ASSIGNS.size()) blockUntil(time::fromMicros(std::int64_t(next_) * 1'000'000));
        else                        block();
    }
    bool done() override { return false; }
private:
    std::vector<std::string>& out_;
    std::size_t next_ = 0;
};

class Client : public Agent {
public:
    explicit Client(std::vector<std::string>& out) : out_(out) { setAgentName("client"); }
    void setup() override { addBehaviour(new Asker(this, out_)); }
private:
    std::vector<std::string>& out_;
};

static void sim_mode(const std::string& cassette)
{
    std::cout << "\n--- 3. Le même agent en simulation (rejeu) ---\n";
    std::vector<std::string> replies;
    int confiees = -1;
    {
        PythonConfig base;
        base.replay_path = cassette;
        Coordinateur c(base);
        Client client(replies);
        SimExecutor::Options o;
        o.seed = 1;   // transport sans délai
        SimExecutor sim(o);
        sim.add(c);
        sim.add(client);
        sim.runUntil(time::fromMicros(20'000'000));
        confiees = c.confiees;
    }
    check(replies.size() == 3 && replies[0] == R"({"assigned": "t1"})" &&
          replies[1] == R"({"assigned": "t2"})" &&
          replies[2] == "refus(capacite): refusé par capacite : capacité atteinte",
          "mêmes réponses, sans script : deux tâches confiées, la troisième refusée");
    check(confiees == 2, "outils et validateur s'exécutent vraiment au rejeu");
}

// ── 4. Outils au mauvais endroit ───────────────────────────────────────────

class Maladroit : public LlmAgent {
protected:
    void configure(PythonConfig& cfg) override {
        cfg.script = "inutile.py";
        cfg.tools  = std::make_shared<ToolRegistry>();
    }
};

int main()
{
    std::cout << "=== test_llm_agent ===\n";
    const std::string cassette = std::filesystem::absolute(
        "llm-agent-" + std::to_string(::getpid()) + ".jsonl").string();
    std::filesystem::remove(cassette);
    real_mode(cassette);
    sim_mode(cassette);
    std::filesystem::remove(cassette);

    std::cout << "\n--- 4. Outils déclarés dans PythonConfig::tools ---\n";
    Maladroit m;
    bool refused = false;
    try { static_cast<Agent&>(m).setup(); } catch (const std::logic_error&) { refused = true; }
    check(refused && m.llm() == nullptr, "refusé : les outils se déclarent dans declareTools()");

    end_to_end();

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
