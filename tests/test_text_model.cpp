/*
 * test_text_model.cpp - Un texte au LLM, et la cassette (sans réseau)
 *
 *   1. PythonModel : fournisseur echo de gagent_py ; erreurs ; délai ;
 *      textes hors UTF-8, PATH du fils, entrée standard fermée
 *   2. Cassette : enregistrer, rejouer à l'identique sans LLM, compléter ;
 *      fichier impossible à écrire
 *   3. Plusieurs threads ; rejeu en simulation
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/llm/TextModel.hpp>
#include <gagent/utils/Logger.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace gagent;
using namespace gagent::llm;
namespace fs = std::filesystem;

#ifndef GAGENT_SOURCE_DIR
#error "GAGENT_SOURCE_DIR doit être défini par CMake"
#endif

static int g_ok = 0, g_fail = 0;
static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n" << std::flush;
    cond ? g_ok++ : g_fail++;
}

/** Le message de l'exception levée par f, ou "" s'il n'y en a pas. */
template <class E = LlmError>
static std::string fails(const std::function<void()>& f)
{
    try { f(); } catch (const E& e) { return std::string("!") + e.what(); }
    return "";
}

/** Faux LLM : répond selon la question, compte les appels. */
struct Fake : TextModel {
    std::atomic<int> calls{0};
    std::string complete(const TextRequest& r) override {
        ++calls;
        return "réponse à " + r.prompt + " (" + std::to_string(calls.load()) + ")";
    }
};

static TextRequest ask(const std::string& label, const std::string& prompt)
{
    TextRequest r;
    r.label = label; r.system = "Tu es concis."; r.prompt = prompt;
    return r;
}

static PythonModelConfig echo()
{
    PythonModelConfig c;
    c.provider   = "echo";
    c.module_dir = std::string(GAGENT_SOURCE_DIR) + "/python";
    return c;
}

/** Faux interpréteur : un script exécutable. */
/** Le chemin de sh, cherché dans le PATH : /bin/sh manque dans certains
 *  environnements de construction (Guix). */
static std::string shell()
{
    const char* path = std::getenv("PATH");
    std::string rest = path ? path : "";
    for (std::size_t start = 0; start <= rest.size();) {
        std::size_t end = rest.find(':', start);
        if (end == std::string::npos) end = rest.size();
        const fs::path sh = fs::path(rest.substr(start, end - start)) / "sh";
        if (end > start && ::access(sh.c_str(), X_OK) == 0) return sh.string();
        start = end + 1;
    }
    return "/bin/sh";
}

static std::string script(const fs::path& file, const std::string& body)
{
    { std::ofstream s(file); s << "#!" << shell() << "\n" << body << "\n"; }
    fs::permissions(file, fs::perms::owner_all);
    return file.string();
}

static int openFds()
{
    int n = 0;
    for (auto it = fs::directory_iterator("/proc/self/fd"); it != fs::directory_iterator(); ++it) ++n;
    return n;
}

/** Dans un processus fils qui a fermé ses descripteurs <closed> : echo répond-il ? */
static bool echoWithout(std::initializer_list<int> closed)
{
    std::cout << std::flush;
    const pid_t pid = ::fork();
    if (pid == 0) {
        for (int fd : closed) ::close(fd);
        bool ok = false;
        try { ok = PythonModel(echo()).complete(ask("a", "bonjour")) == "[echo] bonjour"; } catch (...) {}
        ::_exit(ok ? 0 : 1);
    }
    int status = -1;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void test_python(const fs::path& dir)
{
    std::cout << "\n1. PythonModel\n";
    // Avant tout thread : ces essais passent par fork().
    check(echoWithout({STDIN_FILENO}), "entrée standard fermée : réponse quand même");
    check(echoWithout({STDIN_FILENO, STDOUT_FILENO}), "entrée et sortie standard fermées : réponse quand même");

    PythonModel m(echo());
    check(m.complete(ask("a", "bonjour")) == "[echo] bonjour", "fournisseur echo : réponse en texte");
    check(m.complete(ask("b", "accents « é » et \"guillemets\"\nsur deux lignes")) ==
              "[echo] accents « é » et \"guillemets\"\nsur deux lignes",
          "texte rendu intact");

    auto cfg = echo();
    cfg.provider = "nope";
    std::string e = fails([&] { PythonModel(cfg).complete(ask("a", "x")); });
    check(e.find("fournisseur inconnu") != std::string::npos, "fournisseur inconnu : LlmError avec la raison");

    cfg = echo();
    cfg.python = "/nonexistent/python";
    check(!fails([&] { PythonModel(cfg).complete(ask("a", "x")); }).empty(), "interpréteur absent : LlmError");

    const fs::path slow = dir / "slow-python";
    { std::ofstream s(slow); s << "#!" << shell() << "\nexec sleep 30\n"; }
    fs::permissions(slow, fs::perms::owner_all);
    cfg = echo();
    cfg.python = slow.string();
    cfg.timeout_ms = 300;
    const auto t0 = std::chrono::steady_clock::now();
    e = fails([&] { PythonModel(cfg).complete(ask("a", "x")); });
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    check(e.find("300 ms") != std::string::npos && took < 3000,
          "délai dépassé : abandon en " + std::to_string(took) + " ms");

    check(!fails<std::invalid_argument>([] { PythonModel(PythonModelConfig{}); }).empty(),
          "sans fournisseur : refusé");

    // Le délai couvre l'envoi : interpréteur qui ne lit jamais une longue question.
    const auto t1 = std::chrono::steady_clock::now();
    e = fails([&] { PythonModel(cfg).complete(ask("a", std::string(300 * 1024, 'x'))); });
    const auto took1 = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t1).count();
    check(e.find("300 ms") != std::string::npos && took1 < 3000,
          "longue question jamais lue : abandon en " + std::to_string(took1) + " ms");

    // Texte qui n'est pas de l'UTF-8 : refusé avant de lancer quoi que ce soit.
    const int fds = openFds();
    e = fails([&] { PythonModel(echo()).complete(ask("a", "octets \xff\xfe")); });
    check(e.find("UTF-8") != std::string::npos, "question hors UTF-8 : LlmError");
    auto bad_system = ask("a", "x");
    bad_system.system = "\xc3";
    check(!fails([&] { PythonModel(echo()).complete(bad_system); }).empty(), "prompt système hors UTF-8 : LlmError");
    check(openFds() == fds && ::waitpid(-1, nullptr, WNOHANG) < 0 && errno == ECHILD,
          "ni descripteur ni processus laissé derrière");

    cfg = echo();
    cfg.python = script(dir / "nombre", "cat > /dev/null\necho '{\"text\": 3}'");
    check(fails([&] { PythonModel(cfg).complete(ask("a", "x")); }).find("illisible") != std::string::npos,
          "réponse qui n'est pas un texte : LlmError");
    cfg.python = script(dir / "objet", "cat > /dev/null\necho '{\"error\": {\"code\": 1}}'");
    check(fails([&] { PythonModel(cfg).complete(ask("a", "x")); }).find("illisible") != std::string::npos,
          "erreur qui n'est pas un texte : LlmError");

    // L'interpréteur est cherché dans le PATH donné au fils.
    fs::create_directories(dir / "bin");
    script(dir / "bin" / "python-a-moi", "exec python3 \"$@\"");
    cfg = echo();
    cfg.python = "python-a-moi";
    check(fails([&] { PythonModel(cfg).complete(ask("a", "x")); }).find("introuvable") != std::string::npos,
          "interpréteur absent du PATH : LlmError");
    const char* path = std::getenv("PATH");
    cfg.env["PATH"] = (dir / "bin").string() + ":" + (path ? path : "/usr/bin:/bin");
    check(fails([&] { e = PythonModel(cfg).complete(ask("a", "x")); }).empty() && e == "[echo] x",
          "interpréteur trouvé dans le PATH de la configuration");

    // UTF-8 quelle que soit la locale de l'interpréteur.
    cfg = echo();
    cfg.env["PYTHONIOENCODING"] = "ascii";
    check(fails([&] { e = PythonModel(cfg).complete(ask("a", "é « € »")); }).empty() && e == "[echo] é « € »",
          "accents intacts avec une locale sans UTF-8");
}

static void test_cassette(const fs::path& dir)
{
    std::cout << "\n2. Cassette\n";
    const std::string tape = (dir / "a.cassette").string();
    auto live = std::make_shared<Fake>();

    std::string r1, r2, r3;
    {
        Cassette c(tape, Cassette::Mode::Record, live);
        r1 = c.complete(ask("plan", "le plan"));
        r2 = c.complete(ask("plan", "le plan"));
        r3 = c.complete(ask("bilan", "le bilan"));
    }
    check(live->calls == 3 && r1 != r2, "enregistrement : chaque appel va au LLM");

    Cassette replay(tape, Cassette::Mode::Replay);   // sans LLM
    check(replay.remaining("plan") == 2, "deux réponses enregistrées sous 'plan'");
    check(replay.complete(ask("bilan", "le bilan")) == r3 &&
              replay.complete(ask("plan", "le plan")) == r1 &&
              replay.complete(ask("plan", "le plan")) == r2,
          "rejeu sans LLM : mêmes réponses, dans l'ordre de chaque étiquette");
    check(fails([&] { replay.complete(ask("plan", "le plan")); }).find("aucune réponse") != std::string::npos,
          "étiquette épuisée : LlmError");
    check(fails([&] { replay.complete(ask("inconnue", "x")); }).find("aucune réponse") != std::string::npos,
          "étiquette inconnue : LlmError, sans réseau");

    Cassette changed(tape, Cassette::Mode::Replay);
    auto other = ask("plan", "le plan");
    other.system = "Tu es bavard.";
    check(fails([&] { changed.complete(other); }).find("a changé") != std::string::npos,
          "question changée depuis l'enregistrement : refusée");
    check(changed.remaining("plan") == 2 && changed.complete(ask("plan", "le plan")) == r1,
          "ce refus ne consomme rien : la question d'origine a encore sa réponse");

    {
        Cassette auto1(tape, Cassette::Mode::Auto, live);
        check(auto1.complete(ask("plan", "le plan")) == r1 && live->calls == 3, "auto : l'enregistré est rejoué");
        auto1.complete(ask("nouveau", "du neuf"));
        check(live->calls == 4, "auto : le reste va au LLM");
    }
    Cassette auto2(tape, Cassette::Mode::Auto, live);
    auto2.complete(ask("plan", "le plan"));
    auto2.complete(ask("nouveau", "du neuf"));
    check(live->calls == 4, "auto relancé : tout est rejoué, aucun appel");

    check(!fails<std::invalid_argument>([&] { auto2.complete(ask("", "x")); }).empty(), "sans étiquette : refusé");
    check(!fails([&] { Cassette((dir / "absente").string(), Cassette::Mode::Replay); }).empty(),
          "rejeu d'un fichier absent : LlmError");
    check(!fails<std::invalid_argument>([&] { Cassette(tape, Cassette::Mode::Record); }).empty(),
          "enregistrer sans LLM : refusé");
    { std::ofstream bad(dir / "bad.cassette"); bad << "{\"request\":{\"label\":\"x\"},\"text\":\"ok\"}\npas du json\n"; }
    check(fails([&] { Cassette((dir / "bad.cassette").string(), Cassette::Mode::Replay); }).find("bad.cassette:2") !=
              std::string::npos,
          "ligne illisible : LlmError avec sa position");

    // Fichier impossible à écrire : su tout de suite, avant de payer le LLM.
    const std::string nowhere = (dir / "pas-de-dossier" / "x.cassette").string();
    check(fails([&] { Cassette(nowhere, Cassette::Mode::Auto, live); }).find("écriture impossible") != std::string::npos &&
              fails([&] { Cassette(nowhere, Cassette::Mode::Record, live); }).find("écriture impossible") != std::string::npos,
          "auto, enregistrement : fichier impossible à écrire refusé à la construction");

    // Texte hors UTF-8 : jamais enregistré, et la question n'est pas payée.
    {
        const std::string u = (dir / "u.cassette").string();
        Cassette c(u, Cassette::Mode::Auto, live);
        const int before = live->calls;
        check(fails([&] { c.complete(ask("u", "\xff")); }).find("UTF-8") != std::string::npos && live->calls == before,
              "question hors UTF-8 : LlmError, sans appel au LLM");
        struct Raw : TextModel {
            std::string complete(const TextRequest&) override { return "\xff"; }
        };
        Cassette r(u, Cassette::Mode::Auto, std::make_shared<Raw>());
        check(fails([&] { r.complete(ask("u", "x")); }).find("UTF-8") != std::string::npos && fs::file_size(u) == 0,
              "réponse hors UTF-8 : LlmError, rien d'enregistré");
    }

    // De bout en bout : enregistré par gagent_py, rejoué sans lui.
    const std::string e2e = (dir / "e2e.cassette").string();
    { Cassette c(e2e, Cassette::Mode::Record, std::make_shared<PythonModel>(echo())); c.complete(ask("q", "bonjour")); }
    check(Cassette(e2e, Cassette::Mode::Replay).complete(ask("q", "bonjour")) == "[echo] bonjour",
          "réponse de gagent_py enregistrée puis rejouée à l'identique");
}

static void test_threads(const fs::path& dir)
{
    std::cout << "\n3. Plusieurs threads, simulation\n";
    const std::string tape = (dir / "t.cassette").string();
    auto live = std::make_shared<Fake>();
    const int N = 8, K = 20;
    std::vector<std::vector<std::string>> got(N);
    {
        Cassette c(tape, Cassette::Mode::Auto, live);
        std::vector<std::thread> ts;
        for (int i = 0; i < N; ++i)
            ts.emplace_back([&, i] {
                for (int k = 0; k < K; ++k)
                    got[i].push_back(c.complete(ask("t" + std::to_string(i), "q" + std::to_string(k))));
            });
        for (auto& t : ts) t.join();
    }
    Cassette replay(tape, Cassette::Mode::Replay);
    bool same = live->calls == N * K;
    for (int i = 0; i < N; ++i)
        for (int k = 0; k < K; ++k)
            same = same && replay.complete(ask("t" + std::to_string(i), "q" + std::to_string(k))) == got[i][k];
    check(same, std::to_string(N) + " threads : " + std::to_string(N * K) + " réponses enregistrées et rejouées");

    // Un behaviour qui appelle le LLM par runAsync, en temps virtuel.
    struct Ask : Behaviour {
        Cassette& c; std::string& out; std::int64_t& at;
        std::shared_ptr<AsyncResult<std::string>> r;
        Ask(Agent* a, Cassette& x, std::string& o, std::int64_t& t) : Behaviour(a), c(x), out(o), at(t) {}
        void action() override {
            if (!r) {
                AsyncOptions o;
                o.sim_duration = laws::constant(std::chrono::milliseconds(1500));
                r = runAsync([this] { return c.complete(ask("t0", "q0")); }, o);
            }
            if (!r->ready()) { block(); return; }
            out = r->get();
            at = time::toMicros(now()) / 1000;
        }
        bool done() override { return r && r->ready(); }
    };
    struct Node : Agent {
        std::function<void(Agent*)> s;
        explicit Node(std::function<void(Agent*)> f) : s(std::move(f)) { setAgentName("passerelle"); }
        void setup() override { s(this); }
    };
    Cassette sim_tape(tape, Cassette::Mode::Replay);
    std::string out;
    std::int64_t at = -1;
    std::unique_ptr<Ask> beh;   // un agent ne supprime pas ses behaviours
    Node n([&](Agent* a) { beh = std::make_unique<Ask>(a, sim_tape, out, at); a->addBehaviour(beh.get()); });
    SimExecutor sim(SimExecutor::Options{});
    sim.add(n);
    sim.runUntil(time::fromMicros(10'000'000));
    check(out == got[0][0] && at == 1500, "simulation : réponse rejouée, livrée à 1 500 ms virtuelles");
}

// -- Secrets de PythonModelConfig::env ---------------------------------------------

static void test_env_secrets(const fs::path& dir)
{
    std::cout << "\n4. Secrets de l'environnement du script\n";
    auto count = [](const std::string& t, const std::string& needle) {
        int n = 0;
        for (auto p = t.find(needle); p != std::string::npos; p = t.find(needle, p + 1)) ++n;
        return n;
    };
    const std::string key = "sk-modele-424242", token = "jeton-modele-7", mode = "mode-ordinaire-9";

    std::ostringstream json_log;
    const fs::path text_log = dir / "secrets.log";
    Logger::getInstance().setJsonSink(&json_log);
    Logger::getInstance().setLogFile(text_log.string());

    // Avant la construction du modèle, rien n'est caché.
    LOG_JSON("avant", {"k", key});
    check(count(json_log.str(), key) == 1, "avant la construction du modèle : la valeur n'est pas encore cachée");
    json_log.str("");

    PythonModelConfig c = echo();
    c.env["ANTHROPIC_API_KEY"] = key;
    c.env["hf_Token"]          = token;
    c.env["MODE"]              = mode;
    PythonModel m(c);
    const std::string answer = m.complete(ask("a", "clé " + key + " jeton " + token + " mode " + mode));
    check(answer == "[echo] clé " + key + " jeton " + token + " mode " + mode,
          "la réponse du modèle n'est pas changée");

    LOG_JSON("reponse_du_modele", {"content", answer},
             LogField::raw("args", "{\"api_key\":\"" + key + "\",\"mode\":\"" + mode + "\"}"));
    LOG_INFO("réponse : " + answer);
    LOG_WARNING("réponse suspecte : " + answer);
    LOG_ERROR("réponse refusée : " + answer);
    Logger::getInstance().setJsonSink(nullptr);

    const std::string j = json_log.str();
    std::string text;
    {
        std::ifstream f(text_log);
        std::stringstream ss;
        ss << f.rdbuf();
        text = ss.str();
    }
    check(count(j, key) == 0 && count(j, token) == 0,
          "journal JSON : les valeurs de ANTHROPIC_API_KEY et hf_Token n'apparaissent jamais");
    check(count(j, "\"content\":\"[echo] clé *** jeton *** mode " + mode + "\"") == 1 &&
          count(j, "\"args\":{\"api_key\":\"***\",\"mode\":\"" + mode + "\"}") == 1 &&
          count(j, "\"event\":\"log\"") == 2 && count(j, "refusée : [echo] clé *** jeton ***") == 1,
          "elles sont remplacées par *** : événement, JSON brut, avertissement et erreur");
    check(count(text, key) == 0 && count(text, token) == 0 && count(text, "clé *** jeton *** mode " + mode) == 3,
          "journal texte (info, avertissement, erreur) : remplacées par *** aussi");
    check(count(j, mode) >= 4 && count(text, mode) == 3, "une variable au nom ordinaire (MODE) reste visible");
    Logger::clearSecrets();
}

int main()
{
    std::cout << "=== test_text_model ===\n";
    const fs::path dir = fs::temp_directory_path() / ("gagent-text-model-" + std::to_string(::getpid()));
    fs::create_directories(dir);
    test_python(dir);
    test_cassette(dir);
    test_threads(dir);
    test_env_secrets(dir);
    fs::remove_all(dir);
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
