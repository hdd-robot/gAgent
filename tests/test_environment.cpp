/*
 * test_environment.cpp - l'environnement (le tableau blanc)
 *
 *   - une écriture ne bloque jamais l'agent (environnement absent ou tué) ;
 *   - contenu : plus de 1000 octets, refus au-delà de 64 Ko, « ; » et « : »
 *     gardés, JSON et UTF-8, toutes les clés exportées, objets ;
 *   - dates, auteurs, version globale ; put, merge, unset ;
 *   - lectures : GET, QUERY, SINCE, PEEK_NSAP ;
 *   - abonnements, filtres, rattrapage, durée de vie ;
 *   - un client muet ou une ligne sans fin ne bloque pas les lecteurs ;
 *   - l'entrée d'un agent est effacée à son arrêt ;
 *   - instances séparées (GAGENT_INSTANCE), accès TCP ;
 *   - auteur noté par l'environnement d'après le processus qui écrit ;
 *   - journal exporté, taille réglable ;
 *   - EnvWatchBehaviour (une fois, toujours), diffusion et retrait, même
 *     ordre pour tous, délai entre écriture et réveil (cible : 10 ms).
 *
 * Tout se passe dans une instance propre au test (GAGENT_INSTANCE) : une
 * plateforme ou un environnement lancés à côté ne sont pas touchés.
 */

#include <gagent/core/Agent.hpp>
#include <gagent/core/AgentCore.hpp>
#include <gagent/core/AgentFactory.hpp>
#include <gagent/core/Behaviour.hpp>
#include <gagent/core/Executor.hpp>
#include <gagent/env/EnvWatchBehaviour.hpp>
#include <gagent/env/Environnement.hpp>
#include <gagent/messaging/AclMQ.hpp>
#include <gagent/messaging/MockTransport.hpp>
#include <gagent/platform/EnvClient.hpp>

#include <nlohmann/json.hpp>
#include <zmq.h>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <limits>
#include <chrono>
#include <fstream>
#include <sstream>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <random>
#include <arpa/inet.h>
#include <netinet/in.h>

/**
 * `count` ports TCP libres qui se suivent ; 0 s'il n'y en a pas.
 *
 * Un environnement en TCP écoute sur trois ports : port, port + 1 et
 * port + 2. Les trois sont donc vérifiés. Ils sont pris sous la plage où le
 * système choisit les ports des connexions sortantes (32768 et plus, sous
 * Linux) : un port de cette plage peut être pris, entre la vérification et
 * l'ouverture, par la connexion d'un autre test lancé en même temps
 * (ctest -j). Le premier numéro est tiré au hasard, pour que deux tests ne
 * choisissent pas les mêmes.
 */
static int free_ports(int count)
{
    static std::mt19937 rng{std::random_device{}()};
    auto is_free = [](int port) {
        int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) return false;
        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port        = htons(static_cast<uint16_t>(port));
        const bool ok = ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
        ::close(fd);
        return ok;
    };
    for (int attempt = 0; attempt < 200; ++attempt) {
        const int first = std::uniform_int_distribution<int>(10000, 32000 - count)(rng);
        bool ok = true;
        for (int i = 0; i < count && ok; ++i) ok = is_free(first + i);
        if (ok) return first;
    }
    return 0;
}

static int free_port() { return free_ports(1); }

using namespace gagent;
using gagent::platform::EnvAddress;
using gagent::platform::EnvClient;
using gagent::platform::EnvSubscription;
using json = nlohmann::json;

static int passed = 0;
static int failed = 0;

#define CHECK(cond, label) \
    do { \
        if (cond) { std::cout << "  [OK]   " << label << "\n"; ++passed; } \
        else      { std::cout << "  [FAIL] " << label << "\n"; ++failed; } \
    } while (0)

static bool wait_for(const std::function<bool()>& cond, int timeout_ms)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < end) {
        if (cond()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return cond();
}

static std::int64_t ms_since(std::chrono::steady_clock::time_point t0)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
}

static json parse(const std::string& s)
{
    json j = json::parse(s, nullptr, false);
    return j.is_discarded() ? json() : j;
}

static json get_entry(EnvClient& c, const std::string& id)
{
    json r = parse(c.get(id));
    return r.value("found", false) ? r["entry"] : json();
}

static EnvClient::Options sync_t(const std::string& type = "")
{
    EnvClient::Options o;
    o.type = type;
    o.sync = true;
    return o;
}

/**
 * Exécute fn dans un processus qui porte le nom <name> (comme un agent) :
 * c'est l'environnement qui note l'auteur, d'après le processus qui écrit.
 */
static void as_process(const std::string& name, const std::function<void()>& fn)
{
    pid_t pid = ::fork();
    if (pid == 0) {
        EnvClient::setDefaultAuthor(name);
        fn();
        EnvClient::flush();
        _exit(0);
    }
    ::waitpid(pid, nullptr, 0);
}

/** Prochain événement d'abonnement, parsé (null si rien). */
static json next_event(EnvSubscription& s, int timeout_ms = 2000)
{
    return parse(s.next(timeout_ms));
}

static int connect_unix(const std::string& path)
{
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// -- Écritures non bloquantes ------------------------------------------

static void scenario_nonblocking(const std::string& inst)
{
    std::cout << "\n-- écritures sans environnement, ou après kill -9\n";
    EnvAddress a = EnvAddress::forSpace(inst + "_absent");
    EnvClient c(a);

    auto t0 = std::chrono::steady_clock::now();
    int refused = 0;
    for (int i = 0; i < 15000; ++i)
        if (!c.merge("x", {{"i", std::to_string(i)}})) ++refused;
    auto dt = ms_since(t0);
    CHECK(dt < 3000, "15000 écritures sans environnement rendent la main ("
                         + std::to_string(dt) + " ms)");
    CHECK(refused > 0 && EnvClient::droppedWrites() > 0,
          "les écritures perdues sont comptées (" + std::to_string(EnvClient::droppedWrites()) + ")");

    // Un environnement tué par kill -9 : rien n'est nettoyé.
    EnvAddress k = EnvAddress::forSpace(inst + "_killed");
    pid_t pid = ::fork();
    if (pid == 0) {
        Environnement env;
        if (!env.open(k)) _exit(2);
        while (true) std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    EnvClient kc(k);
    bool up = wait_for([&] { return kc.version() >= 0; }, 3000);
    CHECK(up, "environnement lancé dans un processus");
    ::kill(pid, SIGKILL);
    ::waitpid(pid, nullptr, 0);

    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 15000; ++i) kc.merge("x", {{"i", std::to_string(i)}});
    dt = ms_since(t0);
    CHECK(dt < 3000, "après kill -9, 15000 écritures rendent la main (" + std::to_string(dt) + " ms)");
    CHECK(kc.version() == -1, "lecture sans environnement : -1, sans attente");

    // Le socket resté de l'environnement tué n'empêche pas d'en relancer un.
    Environnement env2;
    CHECK(env2.open(k), "un nouvel environnement s'ouvre sur l'espace d'un environnement tué");
    env2.close();
    EnvClient::flush();
}

// -- Contenu des entrées --------------------------

static void scenario_entries(Environnement& env, EnvClient& c)
{
    std::cout << "\n-- contenu des entrées\n";

    std::string big(1200, 'a');
    bool ok = c.put("note1", {{"note", big}}, sync_t());
    json e = get_entry(c, "note1");
    CHECK(ok && e["attrs"].value("note", "") == big, "une valeur de 1200 octets arrive entière");

    std::string huge(70 * 1024, 'b');
    CHECK(!c.put("huge", {{"note", huge}}), "une écriture de plus de 64 Ko est refusée (false)");
    CHECK(get_entry(c, "huge").is_null(), "... et n'arrive pas");

    c.put("sep", {{"note", "a;b:c"}, {"clé:avec:deux-points", "v"}}, sync_t());
    e = get_entry(c, "sep");
    CHECK(e["attrs"].value("note", "") == "a;b:c" && e["attrs"].size() == 2
              && e["attrs"].value("clé:avec:deux-points", "") == "v",
          "« ; » et « : » dans les clés et valeurs gardés tels quels");

    EnvAddress addr = c.address();
    as_process("robot", [&] {
        EnvClient(addr).putJson("cube-1",
            R"({"color":"rouge","confidence":0.8,"seen_by":["cam1","cam2"],"nom":"été ☀"})",
            sync_t("object"));
    });
    e = get_entry(c, "cube-1");
    CHECK(e.value("type", "") == "object", "une entrée qui n'est pas un agent (type object)");
    CHECK(e["attrs"]["confidence"] == 0.8 && e["attrs"]["seen_by"].size() == 2,
          "valeurs JSON (nombre, liste) gardées");
    CHECK(e["attrs"].value("nom", "") == "été ☀", "UTF-8 gardé");

    json agents = parse(c.getAgents());
    bool exported = false;
    for (auto& a : agents["agents"])
        if (a.value("id", "") == "cube-1")
            exported = a["attrs"].contains("confidence") && a["attrs"].contains("seen_by");
    CHECK(exported, "GET_AGENTS exporte toutes les clés (attrs)");

    // Dates, auteurs, version globale
    std::uint64_t v0 = env.version();
    e = get_entry(c, "cube-1");
    std::int64_t created = e.value("created_ms", 0LL);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    as_process("camera", [&] { EnvClient(addr).merge("cube-1", {{"color", "bleu"}}, sync_t()); });
    e = get_entry(c, "cube-1");
    CHECK(e.value("created_ms", 0LL) == created && e.value("modified_ms", 0LL) > created,
          "created_ms gardé, modified_ms avancé");
    CHECK(e.value("author", "") == "camera" && e.value("created_by", "") == "robot",
          "l'agent camera écrit l'objet cube-1 : author = camera, created_by = robot, id = cube-1");
    json g = parse(c.get("cube-1"));
    CHECK(g["entry"].value("author", "") == "camera", "la lecture porte l'auteur");
    CHECK(env.version() == v0 + 1 && e.value("version", 0ULL) == v0 + 1,
          "le numéro de version global augmente de 1 par écriture");

    // merge, null, unset, put
    CHECK(e["attrs"].value("color", "") == "bleu" && e["attrs"].contains("confidence"),
          "merge ne remplace que les clés données");
    c.mergeJson("cube-1", R"({"confidence":null})", sync_t());
    CHECK(!get_entry(c, "cube-1")["attrs"].contains("confidence"), "merge avec null retire la clé");
    c.unset("cube-1", {"seen_by"}, sync_t());
    CHECK(!get_entry(c, "cube-1")["attrs"].contains("seen_by"), "unset retire une clé");
    c.put("cube-1", {{"only", "1"}}, sync_t());
    e = get_entry(c, "cube-1");
    CHECK(e["attrs"].size() == 1 && e.value("type", "") == "object",
          "put remplace tous les attributs (le type reste)");

    CHECK(!c.mergeJson("x", "pas du json"), "JSON invalide refusé côté client");
    CHECK(!c.putJson("x", "{}", sync_t("type avec espace")), "type invalide refusé");
}

// -- Lectures --------------------------------------------------------

static void scenario_reads(Environnement& env, EnvClient& c)
{
    std::cout << "\n-- GET, QUERY, SINCE, PEEK_NSAP\n";
    c.put("table",  {{"color", "bois"}}, sync_t("object"));
    c.put("cube-2", {{"color", "rouge"}}, sync_t("object"));
    c.put("cube-3", {{"color", "vert"}}, sync_t("object"));

    json r = parse(c.query(R"({"type":"object","id_prefix":"cube-"})"));
    CHECK(r["entries"].size() == 3, "QUERY par type et préfixe d'id (3 cubes)");
    r = parse(c.query(R"({"where":{"color":"rouge"}})"));
    CHECK(r["entries"].size() == 1 && r["entries"][0].value("id", "") == "cube-2",
          "QUERY par clé = valeur");
    CHECK(parse(c.query("{}"))["entries"].size() == parse(c.stats()).value("entries", 0u),
          "QUERY sans filtre : toutes les entrées");

    std::uint64_t n = env.version();
    c.merge("cube-2", {{"color", "orange"}}, sync_t());
    c.remove("cube-3", sync_t());
    r = parse(c.since(n));
    bool ok = !r.value("reset", true) && r["events"].size() == 2
           && r["events"][0].value("event", "") == "updated"
           && r["events"][1].value("event", "") == "deleted"
           && r["events"][1].value("id", "") == "cube-3";
    CHECK(ok, "SINCE n : les changements depuis n, effacements compris");
    CHECK(parse(c.since(env.version() + 100)).value("reset", false),
          "SINCE n inconnu : reset avec toutes les entrées");

    // Instantané regardé sans être restauré
    env.push_nsap();
    int seq = static_cast<int>(env.get_nsaps()->rbegin()->first);
    c.merge("cube-2", {{"color", "noir"}}, sync_t());
    json p = parse(c.peekNsap(seq));
    bool seen = false;
    for (auto& e : p["entries"])
        if (e.value("id", "") == "cube-2") seen = e["attrs"].value("color", "") == "orange";
    CHECK(seen && p.contains("timestamp") && p.contains("time_ms"),
          "PEEK_NSAP montre l'instantané avec sa date");
    CHECK(get_entry(c, "cube-2")["attrs"].value("color", "") == "noir" && env.get_nsaps()->size() == 1,
          "... sans le restaurer ni le retirer");
    CHECK(parse(c.peekNsap(999)).contains("error"), "PEEK_NSAP d'un instantané inconnu : erreur");
    env.clear_nsap();
}

// -- Durée de vie, abonnements -----------------------------------------

static void scenario_events(Environnement& env, EnvClient& c)
{
    std::cout << "\n-- abonnements, durée de vie\n";
    EnvSubscription all(EnvSubscription::Filter(), c.address());
    EnvSubscription::Filter cubes;
    cubes.type = "object";
    cubes.id_prefix = "bloc-";
    cubes.keys = {"pos"};
    EnvSubscription sub(cubes, c.address());

    c.put("bloc-1", {{"pos", "1,2"}, {"color", "rouge"}}, sync_t("object"));
    json ev = next_event(all);
    CHECK(ev.value("event", "") == "created" && ev.value("id", "") == "bloc-1"
              && ev.contains("version") && ev.contains("entry"),
          "abonné : created, avec version et entrée");

    c.merge("bloc-1", {{"color", "bleu"}}, sync_t());
    ev = next_event(all);
    CHECK(ev.value("event", "") == "updated" && ev["changed"] == json::array({"color"}),
          "abonné : updated avec les clés changées");

    c.merge("bloc-1", {{"pos", "3,4"}}, sync_t());
    c.put("autre", {{"pos", "0"}}, sync_t("object"));
    json e1 = next_event(sub), e2 = next_event(sub), e3 = next_event(sub, 300);
    CHECK(e1.value("event", "") == "created" && e2.value("event", "") == "updated"
              && e2["changed"] == json::array({"pos"}) && e3.is_null(),
          "filtre type + préfixe + clés : created, puis seulement le changement de pos");
    for (int i = 0; i < 2; ++i) next_event(all, 500);

    // Durée de vie
    EnvClient::Options o = sync_t("object");
    o.ttl_ms = 300;
    c.put("marque", {{"odeur", "1"}}, o);
    ev = next_event(all);
    CHECK(ev.value("event", "") == "created" && ev["entry"].contains("expires_ms"),
          "entrée avec durée de vie (expires_ms)");
    ev = next_event(all, 2000);
    CHECK(ev.value("event", "") == "expired" && ev.value("id", "") == "marque",
          "à l'échéance : événement expired");
    CHECK(get_entry(c, "marque").is_null(), "... et l'entrée est effacée");

    c.remove("bloc-1", sync_t());
    ev = next_event(all);
    CHECK(ev.value("event", "") == "deleted" && ev.value("id", "") == "bloc-1",
          "abonné : deleted");

    // Rattrapage : un abonné qui part d'un numéro passé reçoit ce qu'il a manqué.
    std::uint64_t n = env.version();
    c.put("r1", {{"a", "1"}}, sync_t("object"));
    c.put("r2", {{"a", "2"}}, sync_t("object"));
    EnvSubscription late(EnvSubscription::Filter(), c.address(), static_cast<std::int64_t>(n));
    json l1 = next_event(late), l2 = next_event(late);
    CHECK(l1.value("id", "") == "r1" && l2.value("id", "") == "r2",
          "abonné en retard : reçoit les événements manqués");

    // NSAP restauré : l'état saute, les abonnés reçoivent reset avec les entrées.
    while (!all.next(100).empty()) {}
    env.push_nsap();
    c.put("r3", {{"a", "3"}}, sync_t("object"));
    env.pull_nsap();
    json ev3 = next_event(all), ev4 = next_event(all);
    bool reset = false;
    for (auto& x : {ev3, ev4})
        if (x.value("event", "") == "reset") {
            reset = x.contains("entries");
            for (auto& e : x["entries"]) if (e.value("id", "") == "r3") reset = false;
        }
    CHECK(reset, "pull_nsap : événement reset avec les entrées restaurées");

    // Écritures non bloquantes en rafale : l'abonné ne perd rien (ou se rattrape).
    while (!all.next(100).empty()) {}
    std::uint64_t start = env.version();
    int accepted = 0;
    for (int i = 0; i < 2000; ++i)
        if (c.merge("rafale", {{"i", std::to_string(i)}})) ++accepted;
    EnvClient::flush();
    int got = 0;
    std::uint64_t last = start;
    while (true) {
        json x = next_event(all, 1500);
        if (x.is_null()) break;
        if (x.value("id", "") == "rafale") ++got;
        last = all.lastVersion();
    }
    CHECK(accepted == 2000, "2000 écritures en rafale acceptées sans bloquer");
    CHECK(last == env.version() && got == accepted,
          "... un événement par écriture, dans l'ordre (" + std::to_string(got) + ")");
}

// -- Lecteurs ---------------------------------------------------------------

static void scenario_readers(EnvClient& c)
{
    std::cout << "\n-- client muet, ligne sans fin\n";
    std::string path = c.address().socketPath();
    int mute = connect_unix(path);
    auto t0 = std::chrono::steady_clock::now();
    std::string r = c.getAgents();
    CHECK(!r.empty() && ms_since(t0) < 1000, "un client muet ne bloque pas GET_AGENTS");

    int big = connect_unix(path);
    bool cut = false;
    if (big >= 0) {
        std::string junk(1 << 20, 'x');
        std::size_t sent = 0;
        while (sent < junk.size()) {
            ssize_t n = ::send(big, junk.data() + sent, junk.size() - sent, MSG_NOSIGNAL);
            if (n <= 0) break;
            sent += static_cast<std::size_t>(n);
        }
        char buf[16];
        cut = ::recv(big, buf, sizeof(buf), 0) == 0 || sent < junk.size();
        ::close(big);
    }
    CHECK(cut, "une ligne sans fin est coupée");
    CHECK(!c.getAgents().empty(), "l'environnement répond encore");
    if (mute >= 0) ::close(mute);
}

// -- Un vrai agent -------------------------------------------------------

// Garde l'agent en vie (sans comportement, il s'arrêterait après setup()).
class IdleBehaviour : public CyclicBehaviour {
public:
    explicit IdleBehaviour(Agent* ag) : CyclicBehaviour(ag) {}
    void action() override { block(std::chrono::milliseconds(100)); }
};

class PublishingAgent : public Agent {
public:
    void setup() override {
        addBehaviour(new IdleBehaviour(this));
        addAttribut("id");
        addAttribut("x");
        addAttribut("note");
        addAttribut("pid");
        setAttribut("id", getAgentId().getAgentName());
        setAttribut("x", "10");
        setAttribut("note", std::string(1500, 'n') + ";k:v");
        setAttribut("pid", std::to_string(::getpid()));
        attributUpdated();
    }
};

static void scenario_agent(EnvClient& c, const std::string& name)
{
    std::cout << "\n-- entrée d'un agent, effacée à son arrêt\n";
    pid_t launcher = ::fork();
    if (launcher == 0) {
        ::setpgid(0, 0);
        AgentCore::initAgentSystem();
        auto* a = new PublishingAgent();
        a->setAgentName(name);
        a->init();
        AgentCore::syncAgentSystem();
        _exit(0);
    }
    ::setpgid(launcher, launcher);

    json e;
    bool seen = wait_for([&] { e = get_entry(c, name); return !e.is_null(); }, 5000);
    CHECK(seen && e.value("type", "") == "agent" && e.value("author", "") == name,
          "attributUpdated() : entrée de type agent, auteur = nom de l'agent");
    CHECK(seen && e["attrs"].value("note", "").size() == 1504, "attribut de 1504 octets avec « ; » et « : »");

    pid_t agent = seen ? std::atoi(e["attrs"].value("pid", "0").c_str()) : 0;
    if (agent > 0) ::kill(agent, SIGTERM);
    bool gone = wait_for([&] { return get_entry(c, name).is_null(); }, 5000);
    CHECK(seen && gone, "SIGTERM à l'agent : son entrée est effacée");

    ::kill(-launcher, SIGKILL);
    ::waitpid(launcher, nullptr, 0);
}

static void scenario_agent_without_env(const std::string& name)
{
    std::cout << "\n-- attributUpdated() sans environnement\n";
    pid_t pid = ::fork();
    if (pid == 0) {
        // Espace où rien n'écoute : setup() doit finir, l'agent s'arrêter.
        ::setpgid(0, 0);   // le SIGTERM plus bas ne vise que ce groupe
        ::setenv("GAGENT_INSTANCE", (name + "_vide").c_str(), 1);
        AgentCore::initAgentSystem();
        auto* a = new PublishingAgent();
        a->setAgentName(name);
        a->init();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        ::kill(0, SIGTERM);
        AgentCore::syncAgentSystem();
        _exit(0);
    }
    ::setpgid(pid, pid);
    int status = 0;
    bool done = wait_for([&] { return ::waitpid(pid, &status, WNOHANG) == pid; }, 8000);
    CHECK(done, "l'agent démarre et s'arrête sans environnement");
    if (!done) { ::kill(-pid, SIGKILL); ::waitpid(pid, nullptr, 0); }
}

// -- Instances, TCP --------------------------------------------------

static void scenario_spaces(const std::string& inst, EnvClient& c)
{
    std::cout << "\n-- instances séparées\n";
    Environnement other;
    EnvAddress b = EnvAddress::forSpace(inst + "_b");
    CHECK(other.open(b), "un second environnement, autre instance");
    EnvClient cb(b);
    cb.put("seul-b", {{"k", "v"}}, sync_t());
    CHECK(get_entry(c, "seul-b").is_null() && !get_entry(cb, "seul-b").is_null(),
          "une écriture dans une instance n'apparaît pas dans l'autre");

    Environnement dup;
    CHECK(!dup.open(b), "un second environnement sur la même instance est refusé");
    CHECK(!get_entry(cb, "seul-b").is_null(), "... et le premier sert toujours");
    other.close();
    CHECK(::access(b.socketPath().c_str(), F_OK) != 0
              && ::access(b.ipcWriteEndpoint().substr(6).c_str(), F_OK) != 0,
          "close() retire le socket et les fichiers ipc");

    std::cout << "\n-- écritures et lectures en TCP\n";
    EnvAddress t = EnvAddress::forSpace(inst + "_tcp");
    Environnement tenv;
    // Trois ports qui se suivent. Un autre programme peut encore en prendre
    // un entre la vérification et l'ouverture : l'ouverture est alors
    // refusée, et elle est refaite sur trois autres ports.
    bool up = false;
    for (int attempt = 0; attempt < 5 && !up; ++attempt) {
        t.port = free_ports(3);
        up = t.port > 0 && tenv.open(t);
    }
    CHECK(up, "environnement avec écoute TCP");
    if (!up) return;
    EnvAddress rc = t;
    rc.host = "127.0.0.1";
    rc.space = "ailleurs";   // le client distant ne passe pas par les fichiers locaux
    EnvClient remote(rc);
    remote.put("distant", {{"k", "v"}}, sync_t());
    remote.merge("distant", {{"k2", "v2"}});
    bool ok = wait_for([&] {
        json e = get_entry(remote, "distant");
        return !e.is_null() && e["attrs"].contains("k2");
    }, 3000);
    CHECK(ok, "écriture non bloquante et lecture par TCP");
    EnvSubscription s(EnvSubscription::Filter(), rc);
    remote.merge("distant", {{"k3", "v3"}}, sync_t());
    json ev = next_event(s);
    CHECK(ev.value("event", "") == "updated", "événements par TCP");
    tenv.close();
}

// -- Auteur noté par l'environnement ------------------------------------------

static void scenario_author(EnvClient& c)
{
    std::cout << "\n-- auteur noté par l'environnement\n";
    EnvAddress addr = c.address();

    // Le processus de ce test porte le nom « testeur » (première écriture).
    c.put("a-1", {{"k", "1"}}, sync_t());
    CHECK(get_entry(c, "a-1").value("author", "") == "testeur",
          "auteur = nom du processus qui écrit (sans rien fournir à l'écriture)");
    EnvClient::setDefaultAuthor("faux-nom");
    c.put("a-2", {{"k", "2"}}, sync_t());
    CHECK(get_entry(c, "a-2").value("author", "") == "testeur",
          "un processus ne change pas de nom en cours de route");
    EnvClient::setDefaultAuthor("testeur");

    // Un processus vivant porte « gardien » : un autre ne peut pas le prendre.
    int ready[2];
    if (::pipe(ready) != 0) return;
    pid_t holder = ::fork();
    if (holder == 0) {
        EnvClient::setDefaultAuthor("gardien");
        EnvClient(addr).put("g-1", {{"k", "1"}}, sync_t());
        char x = 1;
        if (::write(ready[1], &x, 1) != 1) _exit(1);
        ::pause();
        _exit(0);
    }
    char x;
    if (::read(ready[0], &x, 1) != 1) x = 0;
    ::close(ready[0]);
    ::close(ready[1]);
    as_process("gardien", [&] { EnvClient(addr).put("g-2", {{"k", "2"}}, sync_t()); });
    std::string a1 = get_entry(c, "g-1").value("author", "");
    std::string a2 = get_entry(c, "g-2").value("author", "");
    CHECK(a1 == "gardien" && a2.rfind("pid:", 0) == 0,
          "un autre processus ne peut pas écrire sous un nom déjà porté (" + a2 + ")");
    ::kill(holder, SIGKILL);
    ::waitpid(holder, nullptr, 0);
    as_process("gardien", [&] { EnvClient(addr).put("g-3", {{"k", "3"}}, sync_t()); });
    CHECK(get_entry(c, "g-3").value("author", "") == "gardien",
          "le nom d'un processus terminé peut être repris");

    // L'événement porte l'auteur de l'écriture, pas celui de l'entrée.
    EnvSubscription sub(EnvSubscription::Filter(), addr);
    as_process("effaceur", [&] { EnvClient(addr).remove("g-3", sync_t()); });
    json ev = next_event(sub);
    CHECK(ev.value("event", "") == "deleted" && ev.value("author", "") == "effaceur"
              && ev["entry"].value("author", "") == "gardien",
          "l'événement deleted porte l'auteur de l'effacement");
}

// -- Journal ---------------------------------------------------------------------

static void scenario_journal(Environnement& env, EnvClient& c)
{
    std::cout << "\n-- journal des événements\n";
    std::uint64_t v0 = env.version();
    for (int i = 0; i < 5; ++i) c.merge("j", {{"i", std::to_string(i)}}, sync_t());
    json j = parse(c.journal(3));
    bool ok = j["events"].size() == 3;
    for (auto& e : j["events"])
        ok = ok && e.contains("time_ms") && e.value("author", "") == "testeur" && e.contains("version");
    CHECK(ok && j["events"][2].value("version", 0ULL) == v0 + 5,
          "JOURNAL n : les n derniers, avec date, auteur et version");

    std::size_t before = env.journalSize();
    env.setJournalSize(4);
    j = parse(c.journal());
    CHECK(j.value("size", 0u) == 4 && j["events"].size() == 4, "taille du journal réglable (4)");
    CHECK(parse(c.since(v0)).value("reset", false), "SINCE plus ancien que le journal : reset");
    env.setJournalSize(before);
}

// -- EnvWatchBehaviour, diffusion, ordre, délai --------------------------------

static std::string g_dir;

static void append_line(const std::string& path, const std::string& line)
{
    std::ofstream f(path, std::ios::app);
    f << line << "\n";
}

static std::vector<std::string> read_lines(const std::string& path)
{
    std::vector<std::string> out;
    std::ifstream f(path);
    std::string l;
    while (std::getline(f, l)) out.push_back(l);
    return out;
}

static std::int64_t now_us()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// Note chaque événement : genre id auteur version [délai_us] [ancien->nouveau]
class Recorder : public EnvWatchBehaviour {
public:
    Recorder(Agent* ag, platform::EnvFilter f, Mode m, std::string file)
        : EnvWatchBehaviour(ag, std::move(f), m), file_(std::move(file)) {}
    void onStart() override {
        EnvWatchBehaviour::onStart();
        append_line(file_ + ".ready", "1");
    }
    void onEvent(const EnvEvent& ev) override {
        std::ostringstream l;
        l << ev.kind << " " << (ev.id.empty() ? "-" : ev.id) << " " << ev.author
          << " " << ev.version;
        auto t = ev.new_values.find("t");
        if (t != ev.new_values.end()) l << " lat=" << (now_us() - std::atoll(t->second.c_str()));
        auto o = ev.old_values.find("color");
        auto n = ev.new_values.find("color");
        if (o != ev.old_values.end() && n != ev.new_values.end())
            l << " color=" << o->second << "->" << n->second;
        if (ev.kind == "broadcast") l << " content=" << ev.content;
        append_line(file_, l.str());
    }
private:
    std::string file_;
};

struct WatchSpec {
    std::string name;
    platform::EnvFilter filter;
    EnvWatchBehaviour::Mode mode;
};

class WatchAgent : public Agent {
public:
    explicit WatchAgent(WatchSpec s) : spec_(std::move(s)) {}
    void setup() override {
        addBehaviour(new Recorder(this, spec_.filter, spec_.mode, g_dir + "/" + spec_.name));
    }
private:
    WatchSpec spec_;
};

static pid_t start_watchers(const std::vector<WatchSpec>& specs)
{
    pid_t pid = ::fork();
    if (pid == 0) {
        ::setpgid(0, 0);
        AgentCore::initAgentSystem();
        for (auto& sp : specs) {
            auto* a = new WatchAgent(sp);
            a->setAgentName(sp.name);
            a->init();
        }
        AgentCore::syncAgentSystem();
        _exit(0);
    }
    ::setpgid(pid, pid);
    return pid;
}

static void scenario_watch(EnvClient& c, const std::string& inst)
{
    std::cout << "\n-- EnvWatchBehaviour : notification, diffusion, ordre, délai\n";
    char tmpl[] = "/tmp/gagent-environment-XXXXXX";
    if (!::mkdtemp(tmpl)) { CHECK(false, "mkdtemp"); return; }
    g_dir = tmpl;

    platform::EnvFilter objets;
    objets.type = "object";
    objets.id_prefix = "w-";
    platform::EnvFilter sourd = objets;
    sourd.broadcasts = false;
    platform::EnvFilter couleur;
    couleur.id = "w-1";
    couleur.keys = {"color"};
    const std::string A = inst + "-vigie", B = inst + "-temoin",
                      C = inst + "-sourd", D = inst + "-unefois";
    pid_t grp = start_watchers({{A, objets, EnvWatchBehaviour::Mode::Always},
                                {B, objets, EnvWatchBehaviour::Mode::Always},
                                {C, sourd, EnvWatchBehaviour::Mode::Always},
                                {D, couleur, EnvWatchBehaviour::Mode::Once}});
    bool ready = wait_for([&] {
        for (auto& n : {A, B, C, D})
            if (read_lines(g_dir + "/" + n + ".ready").empty()) return false;
        return true;
    }, 5000);
    CHECK(ready, "quatre agents avec un EnvWatchBehaviour");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    EnvAddress addr = c.address();
    as_process("camera", [&] {
        EnvClient w(addr);
        w.put("w-1", {{"color", "rouge"}}, sync_t("object"));
        w.merge("w-1", {{"pos", "1"}}, sync_t());
        w.merge("w-1", {{"color", "bleu"}}, sync_t());
        w.put("autre", {{"color", "vert"}}, sync_t("object"));   // hors filtre
        w.broadcast("bonjour à tous", sync_t());
        w.remove("w-1", sync_t());
    });
    auto la = [&] { return read_lines(g_dir + "/" + A); };
    wait_for([&] { return la().size() >= 5; }, 3000);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    auto a = la(), b = read_lines(g_dir + "/" + B), cc = read_lines(g_dir + "/" + C),
         d = read_lines(g_dir + "/" + D);

    bool kinds = a.size() == 5 && a[0].rfind("created w-1 camera", 0) == 0
              && a[1].rfind("updated w-1 camera", 0) == 0
              && a[2].find("color=rouge->bleu") != std::string::npos
              && a[3].rfind("broadcast - camera", 0) == 0
              && a[3].find("content=bonjour à tous") != std::string::npos
              && a[4].rfind("deleted w-1 camera", 0) == 0;
    CHECK(kinds, "created, updated (ancienne et nouvelle valeur), broadcast, deleted, avec l'auteur");
    if (!kinds) for (auto& l : a) std::cout << "      " << l << "\n";
    CHECK(a == b, "deux agents voient les mêmes événements dans le même ordre");
    bool increasing = true;
    for (std::size_t i = 1; i < a.size(); ++i) {
        auto ver = [](const std::string& l) {
            std::istringstream ss(l); std::string k, id, au; std::uint64_t v = 0;
            ss >> k >> id >> au >> v; return v;
        };
        increasing = increasing && ver(a[i]) > ver(a[i - 1]);
    }
    CHECK(increasing, "ordre du numéro de version global");
    CHECK(cc.size() == 4 && std::none_of(cc.begin(), cc.end(), [](const std::string& l) {
              return l.rfind("broadcast", 0) == 0; }),
          "un agent retiré du canal ne reçoit pas la diffusion");
    CHECK(d.size() == 1 && d[0].rfind("created w-1", 0) == 0,
          "mode « une fois » : un seul événement (" + std::to_string(d.size()) + ")");

    // Délai entre une écriture et le réveil du behaviour, en local.
    std::vector<std::int64_t> lat;
    for (int i = 0; i < 50; ++i) {
        c.merge("w-lat", {{"t", std::to_string(now_us())}}, EnvClient::Options{"object", -1, false, ""});
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    wait_for([&] { return la().size() >= 5 + 50; }, 3000);
    for (auto& l : la()) {
        auto p = l.find(" lat=");
        if (p != std::string::npos && l.find(" w-lat ") != std::string::npos)
            lat.push_back(std::atoll(l.c_str() + p + 5));
    }
    std::sort(lat.begin(), lat.end());
    if (lat.size() == 50) {
        std::int64_t med = lat[25], p95 = lat[47], mx = lat.back();
        std::cout << "      délai écriture -> réveil : médiane " << med / 1000.0
                  << " ms, p95 " << p95 / 1000.0 << " ms, max " << mx / 1000.0 << " ms\n";
        CHECK(med < 10000, "délai médian sous 10 ms");
        CHECK(p95 < 10000, "95 % des réveils sous 10 ms");
    } else {
        CHECK(false, "50 mesures de délai (" + std::to_string(lat.size()) + ")");
    }

    ::kill(-grp, SIGTERM);
    wait_for([&] { return ::waitpid(grp, nullptr, WNOHANG) == grp; }, 5000);
    ::kill(-grp, SIGKILL);
    while (::waitpid(-1, nullptr, WNOHANG) > 0) {}
    if (!std::getenv("KEEP")) {
        std::string cmd = "rm -rf '" + g_dir + "'";
        if (std::system(cmd.c_str()) != 0) std::cerr << "rm " << g_dir << "\n";
    }
}

// -- Points relevés par la relecture -------------------------------------------

/** Envoie un message brut sur le PULL de l'environnement (client quelconque). */
static void raw_push(const EnvAddress& a, const std::string& msg)
{
    void* ctx = zmq_ctx_new();
    void* s = zmq_socket(ctx, ZMQ_PUSH);
    int linger = 1000;
    zmq_setsockopt(s, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_connect(s, a.ipcWriteEndpoint().c_str());
    zmq_send(s, msg.data(), msg.size(), 0);
    zmq_close(s);
    zmq_ctx_term(ctx);
}

/** Envoie une ligne brute sur le socket de lecture, rend la réponse. */
static std::string raw_line(const EnvAddress& a, const std::string& line)
{
    int fd = connect_unix(a.socketPath());
    if (fd < 0) return "";
    std::string l = line + "\n";
    if (::send(fd, l.data(), l.size(), MSG_NOSIGNAL) < 0) { ::close(fd); return ""; }
    std::string r;
    char buf[4096];
    struct timeval tv{3, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ssize_t n;
    while ((n = ::recv(fd, buf, sizeof(buf), 0)) > 0) r.append(buf, static_cast<std::size_t>(n));
    ::close(fd);
    return r;
}

class OnceWatch : public EnvWatchBehaviour {
public:
    OnceWatch(Agent* ag, platform::EnvFilter f, EnvAddress a)
        : EnvWatchBehaviour(ag, std::move(f), Mode::Once, std::move(a)) {}
    void onEvent(const EnvEvent& ev) override { last = ev; }
    EnvEvent last;
};

// Un watcher « une fois » et, juste après, l'écriture qu'il attend.
class RaceAgent : public Agent {
public:
    void setup() override {
        platform::EnvFilter f;
        f.id = getAgentId().getAgentName() + "-porte";
        struct W : EnvWatchBehaviour {
            W(Agent* ag, platform::EnvFilter f) : EnvWatchBehaviour(ag, std::move(f), Mode::Once) {}
            void onEvent(const EnvEvent& ev) override {
                append_line(g_dir + "/" + this_agent->getAgentId().getAgentName(), ev.kind);
            }
        };
        addBehaviour(new W(this, f));
        struct Put : OneShotBehaviour {
            explicit Put(Agent* ag) : OneShotBehaviour(ag) {}
            void action() override {
                EnvClient::Options o;
                o.sync = true;
                EnvClient().put(this_agent->getAgentId().getAgentName() + "-porte", {{"etat", "ouverte"}}, o);
            }
        };
        addBehaviour(new Put(this));
    }
};

// Publie son entrée, puis migre vers le serveur de migration de la cible.
static int g_mig_port = 0;
class MovingAgent : public Agent {
public:
    void setup() override {
        addAttribut("id");
        setAttribut("id", getAgentId().getAgentName());
        attributUpdated();
        struct Move : Behaviour {
            explicit Move(Agent* ag) : Behaviour(ag) {}
            bool waited = false, moved = false;
            void action() override {
                if (!waited) { waited = true; block(std::chrono::milliseconds(300)); return; }
                this_agent->doMove(Agent::MigrationTarget{"127.0.0.1", g_mig_port});
                moved = true;
            }
            bool done() override { return moved; }
        };
        addBehaviour(new Move(this));
        addBehaviour(new IdleBehaviour(this));
    }
    std::string agentTypeName() const override { return "Mobile"; }
};

class CountEnd : public CyclicBehaviour {
public:
    explicit CountEnd(int* n) : CyclicBehaviour(nullptr), n_(n) {}
    void action() override { block(); }
    void onEnd() override { ++*n_; }
private:
    int* n_;
};

static void scenario_review(Environnement& env, EnvClient& c, const std::string& inst)
{
    std::cout << "\n-- points relevés par la relecture\n";
    EnvAddress addr = c.address();

    // Écriture mal formée : refusée, l'environnement continue.
    raw_push(addr, R"({"op":"delete","id":"x","if_author":1})");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    std::string w = raw_line(addr, R"(WRITE {"op":"delete","id":"x","if_author":"oui"})");
    CHECK(c.version() >= 0 && w.find("\"ok\":false") != std::string::npos,
          "if_author qui n'est pas un booléen : écriture refusée, l'environnement continue");

    // Profondeur : refusée sans risque pour la pile.
    std::string deep = std::string(200, '[') + std::string(200, ']');
    w = raw_line(addr, R"(WRITE {"op":"broadcast","content":)" + deep + "}");
    CHECK(w.find("\"ok\":false") != std::string::npos && c.version() >= 0,
          "JSON imbriqué sur 200 niveaux : refusé");

    // Message trop grand sur le PULL : l'environnement continue.
    raw_push(addr, std::string(200 * 1024, 'x'));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(c.version() >= 0, "message de 200 Ko sur le PULL : l'environnement continue");

    // L'effacement à l'arrêt vise ce que l'agent a créé, pas ce qu'il a modifié.
    as_process("robot1", [&] {
        EnvClient::Options o; o.type = "agent"; o.sync = true; o.default_id = "robot1";
        EnvClient(addr).put("", {{"x", "0"}}, o);
    });
    as_process("controleur", [&] {
        EnvClient e(addr);
        EnvClient::Options o; o.type = "agent"; o.sync = true; o.default_id = "controleur";
        e.put("", {{"x", "1"}}, o);
        e.merge("robot1", {{"x", "5"}}, sync_t());
        EnvClient::Options d; d.type = "agent"; d.sync = true; d.default_id = "controleur";
        e.remove("", d);
    });
    CHECK(!get_entry(c, "robot1").is_null() && get_entry(c, "controleur").is_null(),
          "l'arrêt de controleur efface son entrée, pas celle de robot1 qu'il a modifiée");
    as_process("robot1", [&] {
        EnvClient::Options d; d.type = "agent"; d.sync = true; d.default_id = "robot1";
        EnvClient(addr).remove("", d);
    });
    CHECK(get_entry(c, "robot1").is_null(), "... et l'arrêt de robot1 efface la sienne");

    // UTF-8 invalide : l'écriture arrive (octets remplacés).
    bool ok = c.put("utf", {{"v", std::string("caf\xe9")}}, sync_t());
    CHECK(ok && !get_entry(c, "utf").is_null(), "valeur en UTF-8 invalide : écrite (octets remplacés)");

    // Durée de vie énorme : pas d'expiration immédiate.
    EnvClient::Options big = sync_t();
    big.ttl_ms = std::numeric_limits<std::int64_t>::max();
    c.put("eternel", {{"k", "v"}}, big);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(!get_entry(c, "eternel").is_null(), "ttl_ms = INT64_MAX : l'entrée reste");

    // next(0) lit ce qui est déjà arrivé.
    {
        EnvSubscription sub(EnvSubscription::Filter(), addr);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));   // abonné relié
        c.put("n0", {{"k", "v"}}, sync_t());
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(!sub.next(0).empty(), "next(0) rend un événement déjà arrivé");
    }

    // Un abonnement « à partir de maintenant » ne rejoue pas le journal, même
    // si sa première requête échoue (lecteurs saturés).
    {
        std::vector<int> mutes;
        for (int i = 0; i < Environnement::MAX_READERS + 4; ++i) {
            int fd = connect_unix(addr.socketPath());
            if (fd >= 0) mutes.push_back(fd);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        EnvSubscription sub(EnvSubscription::Filter(), addr);
        for (int fd : mutes) ::close(fd);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        c.put("maintenant", {{"k", "v"}}, sync_t());
        json ev = next_event(sub, 3000);
        CHECK(ev.value("id", "") == "maintenant",
              "abonnement dont la 1re requête échoue : pas de vieux événements (" + ev.value("id", "?") + ")");
    }

    // Un client qui envoie un octet à la fois est coupé après le délai.
    {
        int fd = connect_unix(addr.socketPath());
        auto t0 = std::chrono::steady_clock::now();
        bool closed = false;
        while (fd >= 0 && ms_since(t0) < 9000) {
            if (::send(fd, "G", 1, MSG_NOSIGNAL) <= 0) { closed = true; break; }
            struct pollfd p{fd, POLLIN, 0};
            if (::poll(&p, 1, 500) > 0) {
                char b;
                if (::recv(fd, &b, 1, 0) <= 0) { closed = true; break; }
            }
        }
        if (fd >= 0) ::close(fd);
        CHECK(closed && ms_since(t0) < 8000,
              "client qui envoie un octet toutes les 500 ms : coupé en " + std::to_string(ms_since(t0)) + " ms");
    }

    // Un watcher « une fois » repris (FSM, séquence) attend un nouvel événement.
    {
        platform::EnvFilter f;
        f.id = "porte";
        OnceWatch wtch(nullptr, f, addr);
        wtch.onStart();
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        c.put("porte", {{"etat", "ouverte"}}, sync_t());
        bool got = false;
        auto t0 = std::chrono::steady_clock::now();
        while (!got && ms_since(t0) < 3000) {
            wtch.action();
            got = wtch.done();
            if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        wtch.onEnd();
        wtch.onStart();
        CHECK(got && !wtch.done(), "watcher « une fois » repris : n'est plus fini");
        wtch.onEnd();
    }

    // ParallelBehaviour(ANY) termine (onEnd) les enfants encore actifs.
    {
        int ends = 0;
        ParallelBehaviour par(ParallelBehaviour::WhenDone::ANY);
        par.addSubBehaviour(new OneShotBehaviour());
        par.addSubBehaviour(new CountEnd(&ends));
        par.onStart();
        par.action();
        bool d = par.done();
        par.onEnd();
        CHECK(d && ends == 1, "Parallel(ANY) fini : onEnd() des enfants encore actifs");
    }

    // Sous SimExecutor (pas de thread), un watcher est refusé.
    {
        bool refused = false;
        try {
            auto bus = std::make_shared<messaging::MockBus>();
            struct SimAgent : Agent {
                void setup() override {
                    addBehaviour(new OnceWatch(this, platform::EnvFilter(), EnvAddress::fromEnvironment()));
                }
            } ag;
            ag.setAgentName(inst + "-sim");
            ag.setTransport(std::make_shared<messaging::MockTransport>(bus));
            SimExecutor sim(SimExecutor::Options{1});
            sim.add(ag);
            sim.run();
        } catch (const std::logic_error&) { refused = true; }
        CHECK(refused, "EnvWatchBehaviour refusé par SimExecutor");
    }

    // Watcher « une fois » ajouté juste avant l'écriture qu'il attend.
    {
        char tmpl[] = "/tmp/gagent-environment-XXXXXX";
        if (::mkdtemp(tmpl)) {
            g_dir = tmpl;
            const std::string name = inst + "-course";
            pid_t grp = ::fork();
            if (grp == 0) {
                ::setpgid(0, 0);
                AgentCore::initAgentSystem();
                auto* a = new RaceAgent();
                a->setAgentName(name);
                a->init();
                AgentCore::syncAgentSystem();
                _exit(0);
            }
            ::setpgid(grp, grp);
            bool seen = wait_for([&] { return !read_lines(g_dir + "/" + name).empty(); }, 4000);
            CHECK(seen, "watcher « une fois » : voit l'écriture faite juste après son ajout");
            ::kill(-grp, SIGKILL);
            ::waitpid(grp, nullptr, 0);
            std::string cmd = "rm -rf '" + g_dir + "'";
            if (std::system(cmd.c_str()) != 0) {}
        }
    }

    // Migration vers une autre plateforme : l'entrée quitte l'environnement de départ.
    {
        g_mig_port = free_port();
        pid_t srv = ::fork();
        if (srv == 0) {
            ::setpgid(0, 0);
            ::setenv("GAGENT_INSTANCE", (inst + "_cible").c_str(), 1);
            AgentFactory::instance().registerType("Mobile", [] { return new PublishingAgent(); });
            AgentFactory::instance().startMigrationServer(g_mig_port);
            _exit(3);
        }
        ::setpgid(srv, srv);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const std::string name = inst + "-mobile";
        pid_t grp = ::fork();
        if (grp == 0) {
            ::setpgid(0, 0);
            AgentCore::initAgentSystem();
            auto* a = new MovingAgent();
            a->setAgentName(name);
            a->init();
            AgentCore::syncAgentSystem();
            _exit(0);
        }
        ::setpgid(grp, grp);
        bool there = wait_for([&] { return !get_entry(c, name).is_null(); }, 3000);
        bool gone  = there && wait_for([&] { return get_entry(c, name).is_null(); }, 5000);
        CHECK(there && gone, "agent migré vers une autre plateforme : son entrée quitte l'environnement de départ");
        ::kill(-grp, SIGKILL);
        ::kill(-srv, SIGKILL);
        ::waitpid(grp, nullptr, 0);
        ::waitpid(srv, nullptr, 0);
        while (::waitpid(-1, nullptr, WNOHANG) > 0) {}
    }

    // Id avec retour à la ligne : relisible par GET.
    c.put("ligne\nsuite", {{"k", "v"}}, sync_t());
    CHECK(!get_entry(c, "ligne\nsuite").is_null(), "id avec retour à la ligne : relu par GET");

    // forSpace() reste local même si GAGENT_ENV_HOST est posé.
    ::setenv("GAGENT_ENV_HOST", "192.0.2.1", 1);
    ::setenv("GAGENT_ENV_PORT", "47000", 1);
    bool local = !EnvAddress::forSpace("x").remote();
    ::unsetenv("GAGENT_ENV_HOST");
    ::unsetenv("GAGENT_ENV_PORT");
    CHECK(local, "forSpace() : adresse locale");

    // Files ACL : pas de collision entre instances.
    std::string a1, a2;
    ::setenv("GAGENT_INSTANCE", "a", 1);
    a1 = messaging::acl_endpoint_ipc("b");
    ::unsetenv("GAGENT_INSTANCE");
    a2 = messaging::acl_endpoint_ipc("a_b");
    ::setenv("GAGENT_INSTANCE", inst.c_str(), 1);
    CHECK(a1 != a2, "file ACL de l'agent b (instance a) différente de celle de a_b (" + a1 + ")");

    // Deux environnements ouverts en même temps sur un même espace : un seul.
    int both = 0;
    for (int i = 0; i < 10; ++i) {
        EnvAddress s = EnvAddress::forSpace(inst + "_duo" + std::to_string(i));
        Environnement e1, e2;
        std::atomic<int> opened{0};
        std::thread t1([&] { if (e1.open(s)) ++opened; });
        std::thread t2([&] { if (e2.open(s)) ++opened; });
        t1.join(); t2.join();
        if (opened == 2) ++both;
        e1.close(); e2.close();
    }
    CHECK(both == 0, "deux ouvertures simultanées : un seul environnement (" + std::to_string(both) + " doublons sur 10)");
    (void)env;
}

int main()
{
    std::cout.setf(std::ios::unitbuf);
    const std::string inst = "te" + std::to_string(::getpid());
    ::setenv("GAGENT_INSTANCE", inst.c_str(), 1);

    scenario_nonblocking(inst);

    Environnement env;
    bool up = env.open();
    CHECK(up, "environnement de l'instance " + inst);
    if (!up) return 1;
    EnvClient c;
    EnvClient::setDefaultAuthor("testeur");

    scenario_entries(env, c);
    scenario_author(c);
    scenario_journal(env, c);
    scenario_reads(env, c);
    scenario_events(env, c);
    scenario_readers(c);
    scenario_agent(c, inst + "-pub");
    scenario_agent_without_env(inst + "-seul");
    scenario_watch(c, inst);
    scenario_spaces(inst, c);
    scenario_review(env, c, inst);

    env.close();
    EnvClient::flush();
    std::cout << "\n" << passed << " OK, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}
