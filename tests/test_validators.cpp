/*
 * test_validators.cpp — Garde-fou : le LLM propose, les validateurs
 * vérifient, l'agent exécute (E7b, pas 3)
 *
 * Scénario générique : un outil « assign » confie une tâche à un exécutant
 * (world_effect). Deux validateurs : « liste » (exécutants connus : A, B) et
 * « capacite » (deux tâches au plus par exécutant).
 *
 *   1. Registre seul : outil sans world_effect non contrôlé ; acceptation ;
 *      refus avec la raison et sans exécution ; premier refus décisif ;
 *      validateur qui lève une exception = refus ; ce que voit le
 *      validateur ; world_effect sans validateur
 *   2. Avec un script (mode réel) : le refus revient au script avec sa
 *      raison ; seules les actions acceptées sont exécutées ; traces
 *   3. validate_send : un message ACL refusé n'est pas envoyé et le script
 *      en est prévenu (action_rejected)
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/python/PythonBehaviour.hpp>
#include <gagent/tools/ToolRegistry.hpp>
#include <gagent/utils/Logger.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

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

static int count(const std::string& t, const std::string& needle)
{
    int n = 0;
    for (auto p = t.find(needle); p != std::string::npos; p = t.find(needle, p + 1)) ++n;
    return n;
}

/** Monde du scénario : tâches effectivement confiées, par exécutant. */
struct World {
    std::mutex mtx;
    std::map<std::string, int> assigned;
    int capacity_checks = 0;
    ProposedAction last_seen;
    int executed(const std::string& w) { std::lock_guard<std::mutex> l(mtx); return assigned[w]; }
};

static std::shared_ptr<ToolRegistry> make_registry(World& w)
{
    auto reg = std::make_shared<ToolRegistry>();

    ToolSpec add;
    add.name = "add";
    add.description = "Calcul pur : pas de garde-fou";
    reg->add(add, [](const std::string&) { return ToolResult::success("0"); });

    ToolSpec assign;
    assign.name         = "assign";
    assign.description  = "Confie une tâche à un exécutant";
    assign.world_effect = true;
    assign.input_schema = R"({"type":"object",
        "properties":{"task":{"type":"string"},"worker":{"type":"string"}},
        "required":["task","worker"]})";
    reg->add(assign, [&w](const std::string& args) {
        const json a = json::parse(args);
        std::lock_guard<std::mutex> l(w.mtx);
        ++w.assigned[a["worker"].get<std::string>()];
        return ToolResult::success(json{{"assigned", a["task"]}, {"to", a["worker"]}}.dump());
    });

    reg->addValidator(std::make_shared<FunctionValidator>("liste", [&w](const ProposedAction& p) {
        w.last_seen = p;
        if (p.tool != "assign") return Verdict::accept();
        const std::string who = json::parse(p.args_json)["worker"];
        return (who == "A" || who == "B") ? Verdict::accept()
                                          : Verdict::reject("exécutant inconnu : " + who);
    }));
    reg->addValidator(std::make_shared<FunctionValidator>("capacite", [&w](const ProposedAction& p) {
        if (p.tool != "assign") return Verdict::accept();
        const std::string who = json::parse(p.args_json)["worker"];
        std::lock_guard<std::mutex> l(w.mtx);
        ++w.capacity_checks;
        return w.assigned[who] < 2 ? Verdict::accept() : Verdict::reject(who + " est plein");
    }));
    reg->addValidator(std::make_shared<FunctionValidator>("destinataires", [](const ProposedAction& p) {
        if (p.tool != "send") return Verdict::accept();
        return json::parse(p.args_json)["to"] == "interdit" ? Verdict::reject("destinataire interdit")
                                                            : Verdict::accept();
    }));
    return reg;
}

static std::string assign_args(const std::string& task, const std::string& worker)
{
    return json{{"task", task}, {"worker", worker}}.dump();
}

// ── 1. Registre seul ────────────────────────────────────────────────────────

static void registry_alone()
{
    std::cout << "\n--- 1. Registre seul ---\n";
    World w;
    auto reg = make_registry(w);
    reg->addValidator(std::make_shared<FunctionValidator>("tout-refuser",
        [](const ProposedAction&) { return Verdict::reject("non"); }));

    auto r = reg->call("add", "{}");
    check(r.ok, "outil sans world_effect : pas soumis aux validateurs (même un qui refuse tout)");
    check(!reg->prepare("add", "{}").validated, "prepare : add n'est pas marqué validé");

    World w2;
    auto reg2 = make_registry(w2);
    auto p = reg2->prepare("assign", assign_args("t1", "A"), "coordinateur");
    check(p.ok() && p.validated, "prepare : assign accepté par les trois validateurs");
    check(w2.executed("A") == 0, "prepare seul n'exécute rien");
    check(w2.last_seen.agent == "coordinateur" && w2.last_seen.tool == "assign" &&
          json::parse(w2.last_seen.args_json)["worker"] == "A",
          "le validateur voit l'agent, l'outil et les arguments");
    r = p.run();
    check(r.ok && w2.executed("A") == 1, "run : la tâche est confiée");

    r = reg2->call("assign", assign_args("t2", "A"));
    check(r.ok && w2.executed("A") == 2, "deuxième tâche pour A : acceptée");
    r = reg2->call("assign", assign_args("t3", "A"));
    check(!r.ok && r.rejected_by == "capacite" && r.error == "refusé par capacite : A est plein",
          "troisième tâche pour A : refusée, avec la raison (" + r.error + ")");
    check(w2.executed("A") == 2, "action refusée : la fonction de l'outil n'est pas appelée");

    const int checks = w2.capacity_checks;
    r = reg2->call("assign", assign_args("t4", "Z"));
    check(!r.ok && r.rejected_by == "liste" && r.error == "refusé par liste : exécutant inconnu : Z",
          "exécutant inconnu : refusé par le premier validateur");
    check(w2.capacity_checks == checks, "après un refus, les validateurs suivants ne sont pas consultés");

    r = reg2->call("assign", R"({"task":"t5"})");
    check(!r.ok && r.rejected_by.empty() && r.error == "argument manquant : worker",
          "arguments invalides : erreur de forme, avant les validateurs");

    reg2->addValidator(std::make_shared<FunctionValidator>("fragile",
        [](const ProposedAction&) -> Verdict { throw std::runtime_error("base indisponible"); }));
    r = reg2->call("assign", assign_args("t6", "B"));
    check(!r.ok && r.rejected_by == "fragile" &&
          r.error == "refusé par fragile : erreur du validateur : base indisponible" &&
          w2.executed("B") == 0,
          "validateur qui lève une exception : refus, rien n'est exécuté");

    ToolRegistry bare;
    ToolSpec act; act.name = "act"; act.world_effect = true;
    bare.add(act, [](const std::string&) { return ToolResult::success("1"); });
    check(bare.call("act", "{}").ok, "world_effect sans validateur : exécuté");
}

// ── 2-3. Avec un script (mode réel) ─────────────────────────────────────────

class Plain : public Agent {
public:
    explicit Plain(std::string name, std::shared_ptr<ITransport> t) {
        setAgentName(std::move(name));
        setTransport(std::move(t));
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

static void with_script()
{
    World w;
    auto bus = std::make_shared<MockBus>();
    Plain llm("llm", std::make_shared<MockTransport>(bus));
    PythonConfig cfg;
    cfg.script        = std::string(GAGENT_SOURCE_DIR) + "/tests/python/tool_user.py";
    cfg.tick_ms       = 0;
    cfg.tools         = make_registry(w);
    cfg.validate_send = true;
    auto* py = new PythonBehaviour(&llm, "llm", cfg);
    llm.addBehaviour(py);

    std::ostringstream trace;
    Logger::getInstance().setJsonSink(&trace);
    RealExecutor ex;
    ex.add(llm);
    std::thread th([&] { ex.run(); });

    const std::vector<std::string> qs = {
        R"({"tool":"assign","args":{"task":"t1","worker":"A"}})",
        R"({"tool":"assign","args":{"task":"t2","worker":"A"}})",
        R"({"tool":"assign","args":{"task":"t3","worker":"A"}})",
        R"({"tool":"assign","args":{"task":"t4","worker":"Z"}})",
        R"({"send_to":"interdit","content":"secret"})",
    };
    std::vector<std::string> replies;
    for (std::size_t i = 0; i < qs.size(); ++i) {
        MockTransport(bus).send("llm", question(qs[i], int(i)));
        auto end = std::chrono::steady_clock::now() + 10s;
        while (replies.size() < i + 1 && std::chrono::steady_clock::now() < end) {
            if (auto m = bus->poll("client")) replies.push_back(m->getContent());
            else std::this_thread::sleep_for(5ms);
        }
    }
    llm.doDelete();
    th.join();
    delete py;
    Logger::getInstance().setJsonSink(nullptr);
    const std::string t = trace.str();

    std::cout << "\n--- 2. Le refus revient au LLM ---\n";
    check(replies.size() == qs.size(), "une réponse par demande ; obtenu " + std::to_string(replies.size()));
    if (replies.size() != qs.size()) return;
    check(replies[0] == R"({"assigned": "t1", "to": "A"})" && replies[1] == R"({"assigned": "t2", "to": "A"})",
          "deux premières tâches pour A : exécutées, résultat rendu au script");
    check(replies[2] == "refus(capacite): refusé par capacite : A est plein",
          "troisième : le script reçoit le refus et sa raison (" + replies[2] + ")");
    check(replies[3] == "refus(liste): refusé par liste : exécutant inconnu : Z",
          "exécutant inconnu : refus reçu par le script");
    check(w.executed("A") == 2 && w.executed("Z") == 0, "seules les actions acceptées ont été exécutées");
    const int validated = count(t, "\"event\":\"action_validated\",\"agent\"");
    check(validated == 2 + 5,   // 2 assign + 5 réponses au client
          "trace : action_validated pour chaque action acceptée (2 assign, 5 messages) ; obtenu " +
          std::to_string(validated));
    check(count(t, "\"event\":\"action_rejected\",\"agent\"") == 3 &&
          t.find("\"validator\":\"capacite\"") != std::string::npos,
          "trace : action_rejected, avec le validateur et la raison");

    std::cout << "\n--- 3. validate_send : un message refusé n'est pas envoyé ---\n";
    check(!bus->poll("interdit"), "aucun message n'a atteint « interdit »");
    check(replies[4] == "rejeté(destinataires): refusé par destinataires : destinataire interdit",
          "le script est prévenu (action_rejected) : " + replies[4]);
}

int main()
{
    std::cout << "=== test_validators ===\n";
    registry_alone();
    with_script();
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
