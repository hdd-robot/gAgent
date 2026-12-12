/*
 * test_nsap.cpp
 *
 * Valide la pile de snapshots (NSAP) de l'Environnement.
 *
 * Scénario :
 *   t0 : agent1 à (10, 20)
 *   push -> snap #0
 *   t1 : agent1 bouge à (50, 80), agent2 apparaît
 *   push -> snap #1
 *   pull -> retour à t1 (agent1 en 50,80 ; agent2 présent)
 *   pull -> retour à t0 (agent1 en 10,20 ; agent2 absent)
 *   pull -> pile vide -> retourne -1
 *   clear_nsap -> pile vidée
 */

#include <iostream>
#include <cassert>
#include <thread>
#include <chrono>
#include <map>
#include <string>
#include <unistd.h>

#include <gagent/env/Environnement.hpp>
#include <gagent/platform/EnvClient.hpp>

using namespace gagent;
using gagent::platform::EnvAddress;
using gagent::platform::EnvClient;

// Espace propre au test : ne touche pas l'environnement d'une autre session.
static EnvAddress test_addr()
{
    return EnvAddress::forSpace("test_nsap_" + std::to_string(::getpid()));
}

// Écrit l'état d'un agent, comme Agent::attributUpdated(), avec accusé.
static void inject(const std::map<std::string, std::string>& attrs)
{
    EnvClient::Options o;
    o.type = "agent";
    o.sync = true;
    bool ok = EnvClient(test_addr()).put("", attrs, o);
    assert(ok);
    (void)ok;
}

static void wait() { std::this_thread::sleep_for(std::chrono::milliseconds(200)); }

// Retrouve un VisualAgent par id dans la liste
static VisualAgent* find(Environnement& env, const std::string& id) {
    for (auto* va : env.list_visual_agents)
        if (va->id == id) return va;
    return nullptr;
}

int main()
{
    std::cout << "=== Test NSAP (pile de snapshots) ===\n\n";

    Environnement env;
    env.link_id   ("id");
    env.link_pos_x("x");
    env.link_pos_y("y");
    env.link_name ("name");

    // Ouvre l'environnement sans event_loop (comme start() sans GUI)
    bool opened = env.open(test_addr());
    assert(opened);
    (void)opened;

    // -- t0 : agent1 à (10, 20) -------------------------------------------
    std::cout << "-- t0 : agent1 à (10, 20)\n";
    inject({{"id", "agent1"}, {"name", "agent1"}, {"x", "10"}, {"y", "20"}});
    wait();

    env.make_agent();
    assert(env.list_visual_agents.size() == 1);
    assert(find(env, "agent1")->pos_x == 10.0f);
    std::cout << "  agent1.x = " << find(env, "agent1")->pos_x << " OK\n";

    // push #0
    int r = env.push_nsap();
    assert(r == 1);
    assert(env.get_nsaps()->size() == 1);
    std::cout << "  push #0 -> pile = " << r << " OK\n\n";

    // -- t1 : agent1 > (50, 80), agent2 apparaît -------------------------
    std::cout << "-- t1 : agent1>(50,80), agent2 apparaît\n";
    inject({{"id", "agent1"}, {"name", "agent1"}, {"x", "50"}, {"y", "80"}});
    inject({{"id", "agent2"}, {"name", "agent2"}, {"x", "100"}, {"y", "100"}});
    wait();

    env.make_agent();
    assert(env.list_visual_agents.size() == 2);
    assert(find(env, "agent1")->pos_x == 50.0f);
    assert(find(env, "agent2") != nullptr);
    std::cout << "  2 agents OK, agent1.x = 50 OK\n";

    // push #1
    r = env.push_nsap();
    assert(r == 2);
    assert(env.get_nsaps()->size() == 2);
    std::cout << "  push #1 -> pile = " << r << " OK\n\n";

    // -- pull > retour t1 -------------------------------------------------
    std::cout << "-- pull > retour t1\n";
    r = env.pull_nsap();
    assert(r == 1);
    env.make_agent();
    assert(env.list_visual_agents.size() == 2);
    assert(find(env, "agent1")->pos_x == 50.0f);
    assert(find(env, "agent2") != nullptr);
    std::cout << "  agent1.x = 50 OK, agent2 présent OK\n\n";

    // -- pull > retour t0 -------------------------------------------------
    std::cout << "-- pull > retour t0\n";
    r = env.pull_nsap();
    assert(r == 0);
    env.make_agent();
    assert(env.list_visual_agents.size() == 1);
    assert(find(env, "agent1")->pos_x == 10.0f);
    assert(find(env, "agent2") == nullptr);
    std::cout << "  agent1.x = 10 OK, agent2 absent OK\n\n";

    // -- pull sur pile vide > -1 -------------------------------------------
    std::cout << "-- pull sur pile vide\n";
    r = env.pull_nsap();
    assert(r == -1);
    std::cout << "  retourne -1 OK\n\n";

    // -- clear_nsap --------------------------------------------------------
    std::cout << "-- clear_nsap\n";
    env.push_nsap();
    env.push_nsap();
    assert(env.get_nsaps()->size() == 2);
    env.clear_nsap();
    assert(env.get_nsaps()->empty());
    std::cout << "  pile vidée OK\n\n";

    std::cout << "=== Tous les tests NSAP passent OK ===\n";

    env.close();
    return 0;
}
