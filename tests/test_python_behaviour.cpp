/*
 * test_python_behaviour.cpp - PythonBehaviour v2 (étape E7a)
 *
 * Scripts factices dans tests/python/ (pas de vrai LLM). L'agent 'llm'
 * tourne dans ce processus (RealExecutor, MockTransport) ; ses messages
 * sortants vers 'probe' sont relevés sur le bus.
 *
 *   1. décalage (v2) : réponse en 6 s, délai 4 s -> réponse tardive ignorée
 *      et tracée, la question suivante reçoit SA réponse
 *   2. plusieurs actions par réponse, et action spontanée (emit)
 *   3. réactivité : une REQUEST est servie pendant un appel de 5 s
 *   4. interpréteur d'un venv
 *   5. JSON piégé : guillemets, \, retours à la ligne, accents, emoji,
 *      contenu objet imbriqué
 *   6. script qui plante : détecté, tracé (code 3)
 *   7. script v1 brut : fonctionne, et son décalage est rattrapé
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/protocols/Request.hpp>
#include <gagent/python/PythonBehaviour.hpp>
#include <gagent/utils/Logger.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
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

static std::string script(const std::string& name)
{
    return std::string(GAGENT_SOURCE_DIR) + "/tests/python/" + name;
}

static std::ostringstream g_trace;   // trace JSON de tout le test

static int count(const std::string& t, const std::string& needle)
{
    int n = 0;
    for (auto p = t.find(needle); p != std::string::npos; p = t.find(needle, p + 1)) ++n;
    return n;
}

class LlmAgent : public Agent {
public:
    explicit LlmAgent(std::shared_ptr<ITransport> t) { setAgentName("llm"); setTransport(std::move(t)); }
    void setup() override {}
};

/** Un agent 'llm' qui tourne dans un thread, avec son PythonBehaviour. */
struct Harness {
    std::shared_ptr<MockBus> bus = std::make_shared<MockBus>();
    LlmAgent         agent{std::make_shared<MockTransport>(bus)};
    PythonBehaviour* py = nullptr;
    RealExecutor     ex;
    std::thread      th;

    explicit Harness(PythonConfig cfg, bool with_request_server = false) {
        py = new PythonBehaviour(&agent, "llm", std::move(cfg));
        agent.addBehaviour(py);
        if (with_request_server)
            agent.addBehaviour(new protocols::RequestParticipant(&agent, "llm", 0));
        ex.add(agent);
        th = std::thread([this] { ex.run(); });
    }

    void sendInform(const std::string& content) {
        ACLMessage m(ACLMessage::Performative::INFORM);
        m.setSender(AgentIdentifier{"probe"});
        m.addReceiver(AgentIdentifier{"llm"});
        m.setContent(content);
        MockTransport(bus).send("llm", m);
    }

    /** Messages reçus par 'probe' jusqu'à <n> ou <limit>. */
    std::vector<ACLMessage> collect(std::size_t n, std::chrono::milliseconds limit) {
        std::vector<ACLMessage> out;
        auto end = std::chrono::steady_clock::now() + limit;
        while (out.size() < n && std::chrono::steady_clock::now() < end) {
            if (auto m = bus->poll("probe")) out.push_back(*m);
            else std::this_thread::sleep_for(10ms);
        }
        return out;
    }

    ~Harness() {
        agent.doDelete();
        if (th.joinable()) th.join();
        delete py;   // arrête le script
    }
};

static PythonConfig cfg_for(const std::string& name, int timeout_ms = 30000)
{
    PythonConfig c;
    c.script = script(name);
    c.request_timeout_ms = timeout_ms;
    c.tick_ms = 0;
    return c;
}

// -- 1. Décalage -------------------------------------------------------------

static void test_desync_v2()
{
    std::cout << "\n--- 1. Réponse lente (protocole v2) ---\n";
    const auto before = g_trace.str().size();
    {
        Harness h(cfg_for("slow_first.py", 4000));
        h.sendInform("lent");            // réponse dans 6 s, délai 4 s
        std::this_thread::sleep_for(5s);
        h.sendInform("m2");              // envoyée pendant que le script dort encore
        auto got = h.collect(2, 5s);
        std::vector<std::string> contents;
        for (auto& m : got) contents.push_back(m.getContent());
        check(contents.size() == 1 && contents[0] == "réponse à m2",
              "seule la réponse à m2 est exécutée, attribuée à m2");
    }
    std::string t = g_trace.str().substr(before);
    check(count(t, "\"llm_timeout\"") == 1, "l'attente de 'lent' a expiré (llm_timeout)");
    check(count(t, "\"llm_late_response\"") == 1, "sa réponse tardive est ignorée et tracée (llm_late_response)");
}

// -- 2. Plusieurs actions, actions spontanées --------------------------------

static void test_multi()
{
    std::cout << "\n--- 2. Plusieurs actions et action spontanée ---\n";
    Harness h(cfg_for("multi.py"));
    auto spont = h.collect(1, 3s);
    check(spont.size() == 1 && spont[0].getContent() == "spontané",
          "action spontanée reçue sans événement déclencheur");
    h.sendInform("go");
    auto two = h.collect(2, 3s);
    check(two.size() == 2 && two[0].getContent() == "un" && two[1].getContent() == "deux",
          "une réponse portant deux actions : les deux sont exécutées, dans l'ordre");
}

// -- 3. Réactivité -----------------------------------------------------------

static void test_reactivity()
{
    std::cout << "\n--- 3. L'agent n'attend pas le script ---\n";
    Harness h(cfg_for("slow_all.py"), /*with_request_server=*/true);
    std::this_thread::sleep_for(300ms);   // script démarré
    h.sendInform("pense");                // le script réfléchit 5 s
    std::this_thread::sleep_for(200ms);

    ACLMessage req(ACLMessage::Performative::REQUEST);
    req.setSender(AgentIdentifier{"probe"});
    req.addReceiver(AgentIdentifier{"llm"});
    req.setProtocol("fipa-request");
    req.setConversationId("q1");
    auto t0 = std::chrono::steady_clock::now();
    MockTransport(h.bus).send("llm", req);
    auto first = h.collect(1, 3s);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - t0).count();
    check(first.size() == 1 && first[0].getPerformative() == ACLMessage::Performative::INFORM
          && first[0].getConversationId() == "q1" && ms < 500,
          "REQUEST servie en " + std::to_string(ms) + " ms pendant l'appel de 5 s");
    auto later = h.collect(1, 7s);
    check(later.size() == 1 && later[0].getContent() == "réfléchi",
          "la réponse du script arrive ensuite");
}

// -- 4. venv -----------------------------------------------------------------

static void test_venv()
{
    std::cout << "\n--- 4. Interpréteur d'un venv ---\n";
    namespace fs = std::filesystem;
    const fs::path dir = fs::absolute("venv-test-" + std::to_string(::getpid()));
    const std::string cmd = "python3 -m venv --without-pip '" + dir.string() + "' 2>/dev/null";
    if (std::system(cmd.c_str()) != 0 || !fs::exists(dir / "bin" / "python")) {
        check(false, "création du venv impossible (module venv absent ?)");
        return;
    }
    {
        auto c = cfg_for("venv_probe.py");
        c.python = (dir / "bin" / "python").string();
        Harness h(c);
        h.sendInform("qui es-tu ?");
        auto got = h.collect(1, 5s);
        check(got.size() == 1 && fs::equivalent(fs::path(got[0].getContent()), dir),
              "le script tourne dans le venv (sys.prefix = " +
              (got.empty() ? std::string("?") : got[0].getContent()) + ")");
    }
    fs::remove_all(dir);
}

// -- 5. JSON piégé -----------------------------------------------------------

static void test_json()
{
    std::cout << "\n--- 5. JSON piégé ---\n";
    const std::string tricky =
        "il a dit \"non\" \\ puis\nretour à la ligne\t\u2014 été, \u6F22\u5B57, \U0001F916, {\"faux\":\"objet\"}";
    Harness h(cfg_for("echo_json.py"));
    h.sendInform(tricky);
    auto got = h.collect(2, 5s);
    check(got.size() == 2 && got[0].getContent() == tricky,
          "contenu renvoyé à l'identique (guillemets, \\, \\n, accents, emoji)");
    bool nested_ok = false;
    if (got.size() == 2) {
        auto j = nlohmann::json::parse(got[1].getContent(), nullptr, false);
        nested_ok = !j.is_discarded()
                 && j["plan"]["étapes"][1] == "b \"c\""
                 && j["plan"]["étapes"][2] == "d\\e"
                 && j["plan"]["coût"] == 3;
    }
    check(nested_ok, "contenu objet imbriqué transmis comme JSON valide");
}

// -- 6. Plantage -------------------------------------------------------------

static void test_crash()
{
    std::cout << "\n--- 6. Script qui plante ---\n";
    const auto before = g_trace.str().size();
    int status = -2;
    bool done = false;
    {
        Harness h(cfg_for("crash.py"));
        h.sendInform("boum");
        for (int i = 0; i < 100 && !h.py->done(); ++i) std::this_thread::sleep_for(20ms);
        done   = h.py->done();
        status = h.py->exitStatus();
    }
    std::string t = g_trace.str().substr(before);
    check(done && status == 3, "plantage détecté, code de sortie 3");
    check(count(t, "\"python_exit\"") >= 1 && t.find("\"expected\":false") != std::string::npos,
          "tracé (python_exit, inattendu)");
}

// -- 8. Secrets de Config::env -------------------------------------------------

static void test_env_secrets()
{
    std::cout << "\n--- 8. Secrets de l'environnement du script ---\n";
    check(Logger::isSecretName("OPENAI_API_KEY") && Logger::isSecretName("hf_token") &&
          Logger::isSecretName("Client_Secret") && Logger::isSecretName("DB_PASSWORD") &&
          !Logger::isSecretName("MODEL") && !Logger::isSecretName("PATH"),
          "noms reconnus : KEY, TOKEN, SECRET, PASSWORD, majuscules ou minuscules");

    ::setenv("GAGENT_TEST_AMBIENT_TOKEN", "ambiant-55", 1);   // pas dans Config::env
    const auto before = g_trace.str().size();
    const std::string text_log = (std::filesystem::temp_directory_path() /
                                  ("gagent-test-py-secrets-" + std::to_string(::getpid()) + ".log")).string();
    Logger::getInstance().setLogFile(text_log);
    std::vector<ACLMessage> got;
    {
        auto c = cfg_for("env_echo.py");
        c.env["OPENAI_API_KEY"] = "sk-essai-123456";
        c.env["db_password"]    = "motdepasse-77";
        c.env["MODEL"]          = "petit-modele";
        Harness h(c);
        h.sendInform("OPENAI_API_KEY db_password MODEL GAGENT_TEST_AMBIENT_TOKEN");
        got = h.collect(1, 5s);
        // Ce que l'agent écrirait dans son journal en traitant la réponse.
        if (!got.empty()) {
            LOG_JSON("reponse_du_script", {"content", got[0].getContent()});
            LOG_INFO("réponse : " + got[0].getContent());
            LOG_WARNING("réponse suspecte : " + got[0].getContent());
            LOG_ERROR("réponse refusée : " + got[0].getContent());
        }
    }
    check(got.size() == 1 && got[0].getContent() == "sk-essai-123456|motdepasse-77|petit-modele|ambiant-55",
          "le script reçoit bien ses variables, et sa réponse n'est pas changée");
    std::string t = g_trace.str().substr(before);
    check(count(t, "sk-essai-123456") == 0 && count(t, "motdepasse-77") == 0 && count(t, "\"content\":\"***|***|petit-modele|ambiant-55\"") == 1,
          "les valeurs de KEY et PASSWORD sont remplacées par *** dans le journal");
    check(count(t, "petit-modele") >= 1 && count(t, "ambiant-55") >= 1,
          "les autres variables, et celles hors de Config::env, ne sont pas cachées");
    std::string text;
    {
        std::ifstream f(text_log);
        std::stringstream ss;
        ss << f.rdbuf();
        text = ss.str();
    }
    std::filesystem::remove(text_log);
    check(count(text, "sk-essai-123456") == 0 && count(text, "motdepasse-77") == 0 &&
          count(text, "***|***|petit-modele|ambiant-55") == 3,
          "journal texte (info, avertissement, erreur) : les mêmes valeurs sont remplacées par ***");
    check(count(t, "\"event\":\"log\"") == 2 && count(t, "refusée : ***|***|petit-modele|ambiant-55") == 1,
          "et les lignes JSON de l'avertissement et de l'erreur aussi");
    Logger::clearSecrets();
    ::unsetenv("GAGENT_TEST_AMBIENT_TOKEN");
}

// -- 7. Script v1 ------------------------------------------------------------

static void test_v1()
{
    std::cout << "\n--- 7. Script v1 brut (compatibilité) ---\n";
    const auto before = g_trace.str().size();
    {
        Harness h(cfg_for("v1_raw.py", 2000));
        h.sendInform("lent");             // répond dans 4 s, délai 2 s
        std::this_thread::sleep_for(3s);
        h.sendInform("rapide");
        auto got = h.collect(2, 5s);
        check(h.py->protocolVersion() == 1, "protocole v1 reconnu");
        check(got.size() == 1 && got[0].getContent() == "v1 : rapide",
              "la réponse tardive est écartée ; 'rapide' reçoit sa réponse");
    }
    std::string t = g_trace.str().substr(before);
    check(count(t, "\"python_protocol_v1\"") == 1, "avertissement python_protocol_v1 tracé");
}

int main()
{
    Logger::getInstance().setJsonSink(&g_trace);
    std::cout << "=== test_python_behaviour ===\n";
    test_multi();
    test_json();
    test_crash();
    test_venv();
    test_reactivity();
    test_desync_v2();
    test_v1();
    test_env_secrets();
    Logger::getInstance().setJsonSink(nullptr);
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
