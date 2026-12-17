/*
 * test_text_model.cpp - Un texte au LLM, et la cassette (sans réseau)
 *
 *   1. PythonModel : fournisseur echo de gagent_py ; erreurs ; délai
 *   2. Cassette : enregistrer, rejouer à l'identique sans LLM, compléter
 *   3. Plusieurs threads ; rejeu en simulation
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/llm/TextModel.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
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

static void test_python(const fs::path& dir)
{
    std::cout << "\n1. PythonModel\n";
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
    { std::ofstream s(slow); s << "#!/bin/sh\nexec sleep 30\n"; }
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

int main()
{
    std::cout << "=== test_text_model ===\n";
    const fs::path dir = fs::temp_directory_path() / ("gagent-text-model-" + std::to_string(::getpid()));
    fs::create_directories(dir);
    test_python(dir);
    test_cassette(dir);
    test_threads(dir);
    fs::remove_all(dir);
    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
