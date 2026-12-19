/*
 * test_platform.cpp - Tests d'intégration AMS + DF
 *
 * Lance sa propre plateforme (GAGENT_PLATFORM_BIN, fixé par CMake) sous une
 * instance privée (GAGENT_INSTANCE=tp<pid>), puis l'arrête. Sans
 * GAGENT_PLATFORM_BIN : utilise une plateforme déjà lancée, ou ignore les
 * tests (skip) si elle est absente.
 *
 * Vérifie :
 *   AMS : register, double-register, lookup, setstate, deregister, list
 *   DF  : register service, search par type, search par type+ontologie,
 *         deregister, joker *
 *   AMS, vivacité : agent mort retiré, nom d'un agent mort repris, pid
 *         inconnu (-1) jamais déclaré mort
 */

#include <iostream>
#include <cassert>
#include <csignal>
#include <cstdlib>
#include <string>
#include <thread>
#include <chrono>

#include <sys/wait.h>
#include <unistd.h>

#include <gagent/platform/AMSClient.hpp>
#include <gagent/platform/DFClient.hpp>

using namespace gagent::platform;

// -- Helpers -------------------------------------------------------------------

static int passed = 0;
static int failed = 0;
static int skipped = 0;

#define CHECK(cond, label) \
    do { \
        if (cond) { \
            std::cout << "  [OK]   " << label << "\n"; \
            ++passed; \
        } else { \
            std::cerr << "  [FAIL] " << label << "\n"; \
            ++failed; \
        } \
    } while(0)

// Vérifie si la plateforme est accessible
static bool platform_available()
{
    AMSClient c;
    auto r = c.list();   // retourne vide mais ne crash pas si dispo
    // Distinguer "dispo mais vide" de "non dispo" :
    // On tente un REGISTER bidon et regarde si on a une réponse
    bool ok = c.registerAgent("__probe__", -1, "/__probe__");
    if (ok) c.deregisterAgent("__probe__");
    // Si registerAgent retourne false ET list() retourne vide sans erreur,
    // ça peut être un double-register - mais __probe__ ne devrait pas exister.
    // On tente via DFClient aussi pour confirmer.
    DFClient df;
    df.deregisterAgent("__probe__");  // pas d'erreur même si absent
    return ok;  // false = plateforme non joignable
}

// -- Tests AMS -----------------------------------------------------------------

static void test_ams()
{
    std::cout << "\n-- AMS\n";

    AMSClient ams;

    // register
    // Le pid doit être celui d'un processus vivant (l'AMS retire les agents
    // locaux morts) : celui du test.
    const int me = static_cast<int>(::getpid());
    bool r1 = ams.registerAgent("test-alice", me, "/acl_test_alice");
    CHECK(r1, "registerAgent alice -> OK");

    // double register -> doit échouer
    bool r2 = ams.registerAgent("test-alice", me, "/acl_test_alice");
    CHECK(!r2, "double register -> ERROR");

    // register bob
    ams.registerAgent("test-bob", me, "/acl_test_bob");

    // lookup existant
    auto info = ams.lookup("test-alice");
    CHECK(info.has_value(),              "lookup alice -> trouvé");
    CHECK(info->name    == "test-alice", "lookup alice -> nom correct");
    CHECK(info->pid     == me,           "lookup alice -> pid correct");
    CHECK(info->address == "/acl_test_alice", "lookup alice -> adresse correcte");
    CHECK(info->state   == "active",     "lookup alice -> état active");

    // lookup inexistant
    auto miss = ams.lookup("agent-fantome");
    CHECK(!miss.has_value(), "lookup fantôme -> nullopt");

    // setstate
    bool rs = ams.setState("test-alice", "suspended");
    CHECK(rs, "setState alice -> suspended OK");
    auto info2 = ams.lookup("test-alice");
    CHECK(info2.has_value() && info2->state == "suspended",
          "lookup après setState -> suspended");

    // list
    auto agents = ams.list();
    bool has_alice = false, has_bob = false;
    for (auto& a : agents) {
        if (a.name == "test-alice") has_alice = true;
        if (a.name == "test-bob")   has_bob   = true;
    }
    CHECK(has_alice, "list contient alice");
    CHECK(has_bob,   "list contient bob");

    // deregister
    bool rd = ams.deregisterAgent("test-alice");
    CHECK(rd, "deregisterAgent alice -> OK");
    auto gone = ams.lookup("test-alice");
    CHECK(!gone.has_value(), "lookup après deregister -> nullopt");

    // deregister inexistant
    bool rd2 = ams.deregisterAgent("agent-inexistant");
    CHECK(!rd2, "deregister inexistant -> false");

    // nettoyage
    ams.deregisterAgent("test-bob");
}

// -- Vivacité des agents locaux ------------------------------------------------

// pid d'un processus qui vient de se terminer (et dont le pid est libre).
static int dead_pid()
{
    pid_t p = ::fork();
    if (p == 0) _exit(0);
    ::waitpid(p, nullptr, 0);
    return static_cast<int>(p);
}

static void test_ams_liveness()
{
    std::cout << "\n-- AMS : vivacité\n";
    AMSClient ams;

    // Agent mort : retiré par LOOKUP.
    ams.registerAgent("test-mort", dead_pid(), "/acl_test_mort");
    CHECK(!ams.lookup("test-mort").has_value(), "lookup d'un agent mort -> retiré");

    // Agent tué puis relancé sous le même nom : le nom est repris.
    bool first  = ams.registerAgent("test-relance", dead_pid(), "/acl_test_relance");
    bool second = ams.registerAgent("test-relance", static_cast<int>(::getpid()),
                                    "/acl_test_relance");
    CHECK(first && second, "nom d'un agent mort repris par un agent vivant");
    auto r = ams.lookup("test-relance");
    CHECK(r && r->pid == static_cast<int>(::getpid()), "... avec le pid du nouvel agent");
    ams.deregisterAgent("test-relance");

    // Pid inconnu (-1) : jamais déclaré mort (kill(-1, 0) n'a pas de sens).
    ams.registerAgent("test-sans-pid", -1, "/acl_test_sans_pid");
    CHECK(ams.lookup("test-sans-pid").has_value(), "pid -1 : gardé");
    CHECK(!ams.registerAgent("test-sans-pid", static_cast<int>(::getpid()), "/x"),
          "pid -1 : nom non repris");
    ams.deregisterAgent("test-sans-pid");

    // REGISTER_ENDPOINT ne prend pas le nom d'un agent local en vie.
    const int me = static_cast<int>(::getpid());
    ams.registerAgent("test-tenu", me, "ipc:///tmp/acl_test_tenu");
    ams.registerEndpoint("test-tenu", static_cast<int>(::getppid()), "ipc:///tmp/acl_voleur");
    auto held = ams.lookup("test-tenu");
    CHECK(held && held->pid == me && held->address == "ipc:///tmp/acl_test_tenu",
          "endpoint d'un agent en vie : pas écrasé par un autre processus");
    ams.registerEndpoint("test-tenu", me, "ipc:///tmp/acl_test_tenu2");
    held = ams.lookup("test-tenu");
    CHECK(held && held->address == "ipc:///tmp/acl_test_tenu2",
          "... mais mis à jour par l'agent lui-même");
    ams.deregisterAgent("test-tenu");
    ams.registerAgent("test-tenu-mort", dead_pid(), "ipc:///tmp/acl_test_tenu_mort");
    ams.registerEndpoint("test-tenu-mort", me, "ipc:///tmp/acl_repris");
    held = ams.lookup("test-tenu-mort");
    CHECK(held && held->pid == me && held->address == "ipc:///tmp/acl_repris",
          "endpoint d'un agent mort : repris");
    ams.deregisterAgent("test-tenu-mort");
}

// -- Plateforme privée ----------------------------------------------------------

static pid_t g_platform = -1;

// Lance agentplatform sous une instance privée ; vrai s'il répond.
static bool start_platform(const char* bin)
{
    std::string inst = "tp" + std::to_string(::getpid());
    ::setenv("GAGENT_INSTANCE", inst.c_str(), 1);
    std::cout.flush();   // sinon le fils réécrit le tampon hérité
    g_platform = ::fork();
    if (g_platform == 0) {
        ::setpgid(0, 0);
        if (!std::freopen("/dev/null", "r", stdin)) _exit(126);
        if (!std::freopen("/dev/null", "w", stdout)) _exit(126);
        ::execl(bin, "agentplatform", static_cast<char*>(nullptr));
        _exit(127);
    }
    for (int i = 0; i < 50; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (AMSClient().registerAgent("__probe__", -1, "/p")) {
            AMSClient().deregisterAgent("__probe__");
            return true;
        }
    }
    return false;
}

static void stop_platform()
{
    if (g_platform <= 0) return;
    ::kill(g_platform, SIGTERM);
    int st = 0;
    for (int i = 0; i < 30 && ::waitpid(g_platform, &st, WNOHANG) == 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (::waitpid(g_platform, &st, WNOHANG) == 0) {
        ::kill(g_platform, SIGKILL);
        ::waitpid(g_platform, &st, 0);
    }
    g_platform = -1;
}

// -- Tests DF -----------------------------------------------------------------

static void test_df()
{
    std::cout << "\n-- DF\n";

    DFClient df;

    // register services
    bool r1 = df.registerService("test-alice", "planning",    "planner",    "fipa-sl", "logistics");
    bool r2 = df.registerService("test-bob",   "translation", "translator", "fipa-sl", "nlp");
    bool r3 = df.registerService("test-carol", "planning",    "planner2",   "fipa-sl", "routing");
    CHECK(r1 && r2 && r3, "registerService x3 -> OK");

    // search par type
    auto planners = df.search("planning");
    CHECK(planners.size() >= 2, "search planning -> >= 2 résultats");
    bool found_alice = false, found_carol = false;
    for (auto& s : planners) {
        if (s.agentName == "test-alice") found_alice = true;
        if (s.agentName == "test-carol") found_carol = true;
    }
    CHECK(found_alice, "search planning -> alice présente");
    CHECK(found_carol, "search planning -> carol présente");

    // search inexistant
    auto none = df.search("service-inexistant");
    CHECK(none.empty(), "search inexistant -> vide");

    // search par type + ontologie
    auto logistics = df.search("planning", "logistics");
    CHECK(logistics.size() >= 1, "search planning+logistics -> >= 1 résultat");
    bool only_alice = true;
    for (auto& s : logistics)
        if (s.agentName == "test-carol") only_alice = false;
    CHECK(only_alice, "search planning+logistics -> pas carol (routing)");

    // joker *
    auto all = df.search("*");
    CHECK(all.size() >= 3, "search * -> >= 3 résultats");

    // deregister
    df.deregisterAgent("test-alice");
    auto after = df.search("planning");
    bool alice_gone = true;
    for (auto& s : after)
        if (s.agentName == "test-alice") alice_gone = false;
    CHECK(alice_gone, "search planning après deregister alice -> alice absente");

    // nettoyage
    df.deregisterAgent("test-bob");
    df.deregisterAgent("test-carol");
}

// -- main ---------------------------------------------------------------------

int main()
{
    std::cout << "=== Tests plateforme AMS + DF ===\n";
#ifdef GAGENT_PLATFORM_BIN
    if (!start_platform(GAGENT_PLATFORM_BIN)) {
        std::cerr << "[FAIL] " GAGENT_PLATFORM_BIN " ne répond pas\n";
        stop_platform();
        return 1;
    }
#endif

    if (!platform_available()) {
        std::cout << "\n[SKIP] agentplatform non disponible - tests ignorés\n";
        std::cout << "       Lancer './agentplatform' puis relancer ce test.\n";
        ++skipped;
        return 0;   // pas d'échec si plateforme absente
    }

    test_ams();
    test_ams_liveness();
    test_df();
    stop_platform();

    std::cout << "\n-----------------------------\n";
    std::cout << "Résultat : " << passed << " OK, "
              << failed  << " FAIL, "
              << skipped << " SKIP\n";

    return failed > 0 ? 1 : 0;
}
