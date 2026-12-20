/*
 * Environnement.cpp - le tableau blanc partagé des agents
 *
 * Voir Environnement.hpp (les entrées) et platform/EnvClient.hpp (le
 * protocole). Trois sortes de threads :
 *   - réception des écritures (PULL) et effacement des entrées échues ;
 *   - acceptation des clients de lecture (socket Unix, et TCP si demandé) ;
 *   - un thread par client de lecture, avec délai et ligne bornée.
 * Toutes les données sont sous Impl::mtx ; le socket PUB n'est utilisé que
 * sous ce verrou.
 */

#include <algorithm>
#include <gagent/env/Environnement.hpp>
#include "../utils/udp_client_server.hpp"

#include <nlohmann/json.hpp>
#include <zmq.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <functional>
#include <iomanip>
#include <fcntl.h>
#include <iostream>
#include <list>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

using json = nlohmann::json;

namespace gagent {

namespace {

constexpr int READ_TIMEOUT_S = 5;
constexpr std::size_t MAX_LINE = platform::EnvClient::MAX_WRITE + 64;
// Profondeur d'imbrication JSON acceptée (au-delà : copies récursives).
constexpr int MAX_DEPTH = 32;
// Durée de vie au plus : 100 ans (évite le débordement de now + ttl).
constexpr std::int64_t MAX_TTL_MS = 100LL * 365 * 24 * 3600 * 1000;

// Horloge monotone : les échéances (ttl) ne bougent pas si l'heure change.
std::int64_t steady_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Vrai si le texte JSON s'imbrique sur plus de max niveaux ([ et { hors
// chaînes). Vérifié avant l'analyse.
bool too_deep(const char* p, std::size_t n, int max)
{
    int depth = 0;
    bool in_str = false, esc = false;
    for (std::size_t i = 0; i < n; ++i) {
        char c = p[i];
        if (in_str) {
            if (esc)              esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"')    in_str = false;
            continue;
        }
        if (c == '"') in_str = true;
        else if (c == '[' || c == '{') { if (++depth > max) return true; }
        else if (c == ']' || c == '}') --depth;
    }
    return false;
}

std::int64_t wall_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string current_timestamp()
{
    auto now = std::chrono::system_clock::now();
    auto t   = std::chrono::system_clock::to_time_t(now);
    auto ms  = std::chrono::duration_cast<std::chrono::milliseconds>(
                   now.time_since_epoch()) % 1000;
    std::tm tm{};
    localtime_r(&t, &tm);
    std::ostringstream ss;
    ss << std::put_time(&tm, "%Y-%m-%dT%H:%M:%S")
       << '.' << std::setfill('0') << std::setw(3) << ms.count();
    return ss.str();
}

bool valid_type(const std::string& t)
{
    if (t.empty() || t.size() > 64) return false;
    for (char c : t) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
               || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

std::string as_text(const json& v)
{
    return v.is_string() ? v.get<std::string>() : v.dump();
}

// Réponse sur une ligne ; un texte UTF-8 invalide est remplacé, pas rejeté.
std::string dump(const json& j)
{
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

bool send_all(int fd, const std::string& s)
{
    std::size_t off = 0;
    while (off < s.size()) {
        ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        off += static_cast<std::size_t>(n);
    }
    return true;
}

// Lecture par lignes avec tampon ; échoue sur délai, fin ou ligne trop longue.
struct LineReader {
    int fd;
    std::string buf;
    // Échéance de toute la ligne (pas de chaque recv) : un client qui envoie
    // un octet à la fois ne garde pas sa place au-delà.
    std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(READ_TIMEOUT_S);

    bool next(std::string& line)
    {
        while (true) {
            auto nl = buf.find('\n');
            if (nl != std::string::npos) {
                line.assign(buf, 0, nl);
                buf.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                return true;
            }
            if (buf.size() > MAX_LINE) return false;
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) return false;
            struct pollfd p{fd, POLLIN, 0};
            int pr = ::poll(&p, 1, static_cast<int>(left));
            if (pr < 0 && errno == EINTR) continue;
            if (pr <= 0) return false;
            char tmp[8192];
            ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            buf.append(tmp, static_cast<std::size_t>(n));
        }
    }
};

bool unix_socket_live(const std::string& path)
{
    struct sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) return false;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    bool live = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    ::close(fd);
    return live;
}

int listen_unix(const std::string& path)
{
    struct sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) return -1;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    ::unlink(path.c_str());
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0
        || ::listen(fd, 32) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

int listen_tcp(const std::string& bind_addr, int port)
{
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(static_cast<uint16_t>(port));
    if (::inet_pton(AF_INET, bind_addr.c_str(), &addr.sin_addr) != 1
        || ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0
        || ::listen(fd, 32) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// Date de démarrage d'un processus (champ 22 de /proc/<pid>/stat) : avec le
// pid, elle identifie un processus même si le pid est réutilisé. 0 : mort.
unsigned long long proc_start(pid_t pid)
{
    std::ifstream f("/proc/" + std::to_string(pid) + "/stat");
    std::string stat;
    if (!f || !std::getline(f, stat)) return 0;
    auto rp = stat.rfind(')');
    if (rp == std::string::npos || rp + 2 > stat.size()) return 0;
    std::istringstream ss(stat.substr(rp + 2));
    std::string field;
    for (int i = 3; i <= 22 && ss >> field; ++i)
        if (i == 22) return std::strtoull(field.c_str(), nullptr, 10);
    return 0;
}

struct Entry {
    std::string   id, type, author, created_by;
    std::int64_t  created_ms = 0, modified_ms = 0, expires_ms = 0;
    std::int64_t  expires_at = 0;   // échéance sur steady_ms() ; 0 : aucune
    std::uint64_t version = 0;
    json          attrs = json::object();

    json to_json() const
    {
        json j;
        j["id"]          = id;
        j["type"]        = type;
        j["author"]      = author;
        j["created_by"]  = created_by;
        j["created_ms"]  = created_ms;
        j["modified_ms"] = modified_ms;
        j["version"]     = version;
        if (expires_ms) j["expires_ms"] = expires_ms;
        j["attrs"]       = attrs;
        return j;
    }
};

struct Snap {
    std::uint64_t version = 0;
    std::int64_t  time_ms = 0;
    std::map<std::string, Entry> entries;
};

// Clés dont la valeur diffère entre deux objets JSON.
json changed_keys(const json& a, const json& b)
{
    json out = json::array();
    for (auto it = a.begin(); it != a.end(); ++it) {
        auto jt = b.find(it.key());
        if (jt == b.end() || *jt != it.value()) out.push_back(it.key());
    }
    for (auto it = b.begin(); it != b.end(); ++it)
        if (!a.contains(it.key())) out.push_back(it.key());
    return out;
}

} // namespace

// -- État et serveurs ----------------------------------------------------------

struct Environnement::Impl {
    Environnement* owner;

    mutable std::mutex mtx;
    std::map<std::string, Entry> entries;
    std::uint64_t version = 0;
    std::uint64_t floor   = 0;     // SINCE n répond pour n >= floor
    std::uint64_t epoch   = 0;
    std::deque<json> journal;
    std::deque<std::size_t> journal_sz;   // taille (octets) de chaque événement
    std::size_t journal_bytes = 0;
    std::size_t journal_max = JOURNAL_SIZE;
    std::map<int, Snap> snaps;
    std::map<int, std::string> nsap_index;
    int nsap_seq = 0;
    std::uint64_t applied = 0, rejected = 0;
    int errors_shown = 0;

    // Auteurs : processus -> nom de son agent (et l'inverse).
    struct Binding { std::string name; unsigned long long start; };
    std::map<pid_t, Binding> by_pid;
    std::map<std::string, pid_t> by_name;

    platform::EnvAddress addr;
    void* ctx  = nullptr;
    void* pull = nullptr;       // ipc : l'envoyeur est connu par son pid
    void* tcp_pull = nullptr;   // tcp : seulement par son adresse
    void* pub  = nullptr;
    int unix_srv = -1, tcp_srv = -1;
    std::string unix_path;
    bool ipc_bound = false;
    std::atomic<bool> running{false};
    std::thread intake_thr, unix_thr, tcp_thr;

    std::mutex conn_mtx;
    std::condition_variable conn_cv;
    std::set<int> conns;
    // Threads des lecteurs : joints à la fermeture (et au fil de l'eau).
    struct Worker { std::thread thr; std::shared_ptr<std::atomic<bool>> done; };
    std::list<Worker> workers;
    int lock_fd = -1;
    std::string lock_path;

    explicit Impl(Environnement* o) : owner(o) {}

    // -- Sous mtx ------------------------------------------------------------

    void emit(json ev, bool keep = true)
    {
        ev["epoch"]   = epoch;
        ev["version"] = version;
        ev["time_ms"] = wall_ms();
        std::string s = dump(ev);
        if (keep) {
            journal.push_back(std::move(ev));
            journal_sz.push_back(s.size());
            journal_bytes += s.size();
            trim_journal();
        }
        if (pub) zmq_send(pub, s.data(), s.size(), ZMQ_DONTWAIT);
    }

    // Journal borné en nombre d'événements et en octets (JOURNAL_BYTES).
    void trim_journal()
    {
        while (!journal.empty()
               && (journal.size() > journal_max || journal_bytes > JOURNAL_BYTES)) {
            floor = journal.front()["version"].get<std::uint64_t>();
            journal_bytes -= journal_sz.front();
            journal.pop_front();
            journal_sz.pop_front();
        }
    }

    // Événement d'une entrée : author est celui qui a causé le changement
    // ("env" pour une expiration). old et new : valeurs des clés changées
    // avant et après (une clé absente d'un côté n'y figure pas).
    void emit_entry(const char* kind, const Entry& e, const std::string& author,
                    const json& before, const json& after)
    {
        json changed = changed_keys(before, after);
        json old_v = json::object(), new_v = json::object();
        for (auto& k : changed) {
            const std::string key = k.get<std::string>();
            if (before.contains(key)) old_v[key] = before[key];
            if (after.contains(key))  new_v[key] = after[key];
        }
        json ev;
        ev["event"]   = kind;
        ev["id"]      = e.id;
        ev["type"]    = e.type;
        ev["author"]  = author;
        ev["changed"] = std::move(changed);
        ev["old"]     = std::move(old_v);
        ev["new"]     = std::move(new_v);
        ev["entry"]   = e.to_json();
        emit(std::move(ev));
    }

    void sweep(std::int64_t now)
    {
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->second.expires_at && it->second.expires_at <= now) {
                Entry e = std::move(it->second);
                it = entries.erase(it);
                ++version;
                emit_entry("expired", e, "env", e.attrs, json::object());
            } else {
                ++it;
            }
        }
    }

    // Nom de l'auteur d'une écriture venue du processus <pid>. Le nom
    // proposé (claim, le nom de l'agent du processus) n'est retenu qu'à la
    // première écriture de ce processus, et seulement si aucun autre
    // processus vivant ne le porte. Ensuite, le processus garde ce nom
    // quoi qu'il propose. Sans nom retenu : "pid:<pid>".
    std::string resolve_author(pid_t pid, const std::string& claim)
    {
        const unsigned long long st = proc_start(pid);
        auto it = by_pid.find(pid);
        if (it != by_pid.end()) {
            // st == 0 : le processus s'est terminé depuis l'envoi (sa dernière
            // écriture, souvent l'effacement de son entrée) : c'est bien lui.
            if (st == 0 || it->second.start == st) return it->second.name;
            by_name.erase(it->second.name);     // pid réutilisé par un autre processus
            by_pid.erase(it);
        }
        if (!claim.empty()) {
            auto n = by_name.find(claim);
            bool free = n == by_name.end();
            if (!free) {
                pid_t q = n->second;
                auto b  = by_pid.find(q);
                bool alive = b != by_pid.end() && b->second.start != 0
                          && proc_start(q) == b->second.start;
                if (!alive) {
                    if (b != by_pid.end()) by_pid.erase(b);
                    by_name.erase(n);
                    free = true;
                }
            }
            if (free) {
                by_pid[pid]    = Binding{claim, st};
                by_name[claim] = pid;
                return claim;
            }
            log_rejected("nom " + claim + " déjà porté par le processus "
                         + std::to_string(by_name[claim]) + " : écriture du processus "
                         + std::to_string(pid) + " notée pid:" + std::to_string(pid));
        }
        return "pid:" + std::to_string(pid);
    }

    static std::string claim_of(const json& w)
    {
        auto it = w.find("author");
        return it != w.end() && it->is_string() ? it->get<std::string>() : "";
    }

    void set_journal_size(std::size_t n)
    {
        journal_max = n;
        trim_journal();
    }

    bool fail(std::string& err, const std::string& why)
    {
        err = why;
        ++rejected;
        return false;
    }

    // author : le nom noté par l'environnement pour l'envoyeur (voir
    // resolve_author), jamais le champ "author" de l'écriture.
    bool apply(const json& w, const std::string& author, std::string& err)
    {
        if (!w.is_object()) return fail(err, "not an object");
        auto str = [&](const char* k, std::string& out) {
            auto it = w.find(k);
            if (it == w.end()) return true;
            if (!it->is_string()) return false;
            out = it->get<std::string>();
            return true;
        };
        std::string op, id, type, default_id;
        if (!str("op", op) || !str("id", id) || !str("type", type)
            || !str("default_id", default_id))
            return fail(err, "bad field");
        if (!type.empty() && !valid_type(type)) return fail(err, "bad type");
        if (id.size() > 1024) return fail(err, "id too long");

        bool has_ttl = w.contains("ttl_ms");
        std::int64_t ttl = 0;
        if (has_ttl) {
            if (!w["ttl_ms"].is_number_integer() || w["ttl_ms"].get<std::int64_t>() < 0)
                return fail(err, "bad ttl_ms");
            ttl = std::min(w["ttl_ms"].get<std::int64_t>(), MAX_TTL_MS);
        }
        bool if_author = false;
        if (auto ia = w.find("if_author"); ia != w.end()) {
            if (!ia->is_boolean()) return fail(err, "bad if_author");
            if_author = ia->get<bool>();
        }

        const std::int64_t now  = wall_ms();     // dates affichées
        const std::int64_t mono = steady_ms();   // échéances
        sweep(mono);
        auto set_ttl = [&](Entry& e) {
            e.expires_ms = ttl > 0 ? now + ttl : 0;
            e.expires_at = ttl > 0 ? mono + ttl : 0;
        };

        if (op == "put" || op == "merge") {
            json attrs = w.contains("attrs") ? w["attrs"] : json::object();
            if (!attrs.is_object()) return fail(err, "attrs not an object");
            if (id.empty()) {
                if (op != "put") return fail(err, "missing id");
                auto k = attrs.find(owner->id);
                if (k != attrs.end() && k->is_string() && !k->get<std::string>().empty())
                    id = k->get<std::string>();
                else if (!default_id.empty())
                    id = default_id;
                else
                    id = author;
                if (id.empty()) return fail(err, "missing id");
            }
            auto it = entries.find(id);
            bool existed = it != entries.end();
            Entry e = existed ? it->second : Entry{};
            json before = e.attrs;
            if (!existed) {
                e.id         = id;
                e.created_ms = now;
                e.created_by = author;
            }
            if (op == "put") e.attrs = attrs;
            else             e.attrs.merge_patch(attrs);
            if (!e.attrs.is_object()) e.attrs = json::object();
            if (op == "merge" && dump(e.attrs).size() > platform::EnvClient::MAX_WRITE)
                return fail(err, "entry too large");
            e.type        = !type.empty() ? type : existed ? e.type : "object";
            e.author      = author;
            e.modified_ms = now;
            if (has_ttl)          set_ttl(e);
            else if (op == "put") e.expires_ms = e.expires_at = 0;
            e.version = ++version;
            entries[id] = e;
            emit_entry(existed ? "updated" : "created", e, author, before, e.attrs);
        }
        else if (op == "unset") {
            auto it = entries.find(id);
            if (it == entries.end()) return fail(err, "unknown id");
            if (!w.contains("keys") || !w["keys"].is_array()) return fail(err, "missing keys");
            Entry& e = it->second;
            json before = e.attrs;
            for (auto& k : w["keys"])
                if (k.is_string()) e.attrs.erase(k.get<std::string>());
            if (has_ttl) set_ttl(e);
            e.author      = author;
            e.modified_ms = now;
            e.version     = ++version;
            emit_entry("updated", e, author, before, e.attrs);
        }
        else if (op == "delete") {
            // if_author : seulement les entrées créées par l'envoyeur
            // (created_by), pas celles qu'il a seulement modifiées.
            if (!id.empty()) {
                auto it = entries.find(id);
                if (it != entries.end() && (!if_author || it->second.created_by == author)) {
                    Entry e = std::move(it->second);
                    entries.erase(it);
                    ++version;
                    emit_entry("deleted", e, author, e.attrs, json::object());
                }
            } else {
                if (author.empty()) return fail(err, "missing id");
                const std::string t = type.empty() ? "agent" : type;
                for (auto it = entries.begin(); it != entries.end();) {
                    if (it->second.type == t && it->second.created_by == author) {
                        Entry e = std::move(it->second);
                        it = entries.erase(it);
                        ++version;
                        emit_entry("deleted", e, author, e.attrs, json::object());
                    } else {
                        ++it;
                    }
                }
            }
        }
        else if (op == "broadcast") {
            if (!w.contains("content")) return fail(err, "missing content");
            ++version;
            json ev;
            ev["event"]   = "broadcast";
            ev["author"]  = author;
            ev["content"] = w["content"];
            emit(std::move(ev));
        }
        else {
            return fail(err, "unknown op");
        }
        ++applied;
        return true;
    }

    json entries_json(const std::map<std::string, Entry>& m) const
    {
        json a = json::array();
        for (auto& [k, e] : m) a.push_back(e.to_json());
        return a;
    }

    json agents_json() const
    {
        const Environnement& o = *owner;
        json agents = json::array();
        for (auto& [eid, e] : entries) {
            auto get = [&](const std::string& key) -> std::string {
                auto it = e.attrs.find(key);
                return it != e.attrs.end() ? as_text(*it) : "";
            };
            auto getf = [&](const std::string& key, float def) -> float {
                auto it = e.attrs.find(key);
                if (it == e.attrs.end()) return def;
                if (it->is_number()) return it->get<float>();
                try { return std::stof(as_text(*it)); } catch (...) { return def; }
            };
            json a;
            a["id"]      = e.id;
            a["name"]    = get(o.name);
            a["shape"]   = get(o.shape);
            a["color"]   = get(o.color);
            a["pattern"] = get(o.pattern);
            a["x"]       = getf(o.pos_x,  0.0f);
            a["y"]       = getf(o.pos_y,  0.0f);
            a["size_x"]  = getf(o.size_x, 1.0f);
            a["size_y"]  = getf(o.size_y, 1.0f);
            a["size_z"]  = getf(o.size_z, 1.0f);
            a["size"]    = getf(o.size,   1.0f);
            a["val"]     = get(o.val);
            a["type"]    = e.type;
            a["attrs"]   = e.attrs;
            agents.push_back(std::move(a));
        }
        json r;
        r["width"]  = o.map_width;
        r["height"] = o.map_height;
        r["agents"] = std::move(agents);
        return r;
    }

    bool match(const Entry& e, const json& f) const
    {
        if (f.contains("type") && f["type"].is_string()
            && e.type != f["type"].get<std::string>()) return false;
        if (f.contains("id_prefix") && f["id_prefix"].is_string()
            && e.id.rfind(f["id_prefix"].get<std::string>(), 0) != 0) return false;
        if (f.contains("where") && f["where"].is_object()) {
            for (auto it = f["where"].begin(); it != f["where"].end(); ++it) {
                auto jt = e.attrs.find(it.key());
                if (jt == e.attrs.end() || *jt != it.value()) return false;
            }
        }
        return true;
    }

    // peer : l'auteur des écritures (WRITE) faites sur cette connexion,
    // calculé d'après le pid ou l'adresse de l'envoyeur.
    std::string command(const std::string& line,
                        const std::function<std::string(const json&)>& peer)
    {
        auto sp = line.find(' ');
        std::string cmd = line.substr(0, sp);
        std::string arg = sp == std::string::npos ? "" : line.substr(sp + 1);

        std::lock_guard<std::mutex> lk(mtx);
        sweep(steady_ms());
        json r;

        if (cmd == "GET_AGENTS") {
            r = agents_json();
        }
        else if (cmd == "GET_NSAP") {
            r["count"] = nsap_index.size();
            r["snaps"] = json::array();
            for (auto& [seq, ts] : nsap_index)
                r["snaps"].push_back({{"seq", seq}, {"timestamp", ts}});
        }
        else if (cmd == "GET") {
            // Id en chaîne JSON ("...") : peut contenir un retour à la ligne.
            if (!arg.empty() && arg.front() == '"') {
                json q = json::parse(arg, nullptr, false);
                if (q.is_string()) arg = q.get<std::string>();
            }
            auto it = entries.find(arg);
            r["found"]   = it != entries.end();
            r["version"] = version;
            if (it != entries.end()) r["entry"] = it->second.to_json();
        }
        else if (cmd == "QUERY") {
            json f = too_deep(arg.data(), arg.size(), MAX_DEPTH) ? json(nullptr)
                   : json::parse(arg.empty() ? "{}" : arg, nullptr, false);
            if (f.is_discarded() || !f.is_object()) {
                r["error"] = "bad filter";
            } else {
                r["epoch"]   = epoch;
                r["version"] = version;
                r["entries"] = json::array();
                for (auto& [k, e] : entries)
                    if (match(e, f)) r["entries"].push_back(e.to_json());
            }
        }
        else if (cmd == "SINCE") {
            std::uint64_t n = 0;
            try { n = std::stoull(arg); } catch (...) { n = 0; }
            r["epoch"]   = epoch;
            r["version"] = version;
            if (n < floor || n > version) {
                r["reset"]   = true;
                r["entries"] = entries_json(entries);
            } else {
                r["reset"]  = false;
                r["events"] = json::array();
                auto it = journal.end();
                while (it != journal.begin()
                       && (it - 1)->at("version").get<std::uint64_t>() > n) --it;
                for (; it != journal.end(); ++it) r["events"].push_back(*it);
            }
        }
        else if (cmd == "JOURNAL") {
            std::size_t n = journal.size();
            if (!arg.empty()) {
                try { n = std::min<std::size_t>(std::stoull(arg), journal.size()); }
                catch (...) {}
            }
            r["epoch"]   = epoch;
            r["version"] = version;
            r["size"]    = journal_max;
            r["events"]  = json::array();
            for (auto it = journal.end() - static_cast<std::ptrdiff_t>(n); it != journal.end(); ++it)
                r["events"].push_back(*it);
        }
        else if (cmd == "VERSION") {
            r["epoch"]   = epoch;
            r["version"] = version;
        }
        else if (cmd == "PEEK_NSAP") {
            int seq = -1;
            try { seq = std::stoi(arg); } catch (...) {}
            r = peek_locked(seq);
            if (r.is_null()) r = {{"error", "unknown snapshot"}};
        }
        else if (cmd == "STATS") {
            r["epoch"]    = epoch;
            r["version"]  = version;
            r["entries"]  = entries.size();
            r["journal"]  = journal.size();
            r["floor"]    = floor;
            r["applied"]  = applied;
            r["rejected"] = rejected;
            r["space"]    = addr.space;
            r["journal_size"] = journal_max;
            r["snaps"]    = snaps.size();
        }
        else if (cmd == "WRITE") {
            std::string err;
            if (arg.size() > platform::EnvClient::MAX_WRITE) {
                ++rejected;
                err = "too large";
            } else if (too_deep(arg.data(), arg.size(), MAX_DEPTH)) {
                ++rejected;
                err = "too deep";
            } else {
                json w = json::parse(arg, nullptr, false);
                if (w.is_discarded()) { ++rejected; err = "bad json"; }
                else                  safe_apply(w, peer, err);
            }
            r["ok"]      = err.empty();
            r["version"] = version;
            if (!err.empty()) r["error"] = err;
        }
        else {
            r["error"] = "unknown command";
        }
        return dump(r);
    }

    // apply() sans exception : une écriture mal formée est refusée, jamais
    // fatale pour l'environnement.
    template <class Peer>
    void safe_apply(const json& w, const Peer& peer, std::string& err)
    {
        try {
            apply(w, peer(w), err);
        } catch (const std::exception& ex) {
            ++rejected;
            err = std::string("bad write: ") + ex.what();
        }
    }

    json peek_locked(int seq) const
    {
        auto it = snaps.find(seq);
        if (it == snaps.end()) return json();
        json r;
        r["seq"]       = seq;
        r["timestamp"] = nsap_index.at(seq);
        r["time_ms"]   = it->second.time_ms;
        r["version"]   = it->second.version;
        r["entries"]   = entries_json(it->second.entries);
        return r;
    }

    // -- Threads ---------------------------------------------------------------

    void log_rejected(const std::string& why)
    {
        if (errors_shown < 10) {
            ++errors_shown;
            std::cerr << "[Environnement] " << why
                      << (errors_shown == 10 ? " (suite sans message)" : "")
                      << "\n";
        }
    }

    // Auteur d'un message reçu par ZeroMQ. En ipc, ZeroMQ donne le pid de
    // l'envoyeur (Peer-Address "localhost:uid:gid:pid", lu par le noyau) ;
    // en tcp, seulement son adresse.
    std::string author_of_msg(zmq_msg_t& msg, bool ipc, const json& w)
    {
        const char* pa = zmq_msg_gets(&msg, "Peer-Address");
        std::string peer = pa ? pa : "";
        std::string claim = claim_of(w);
        if (ipc) {
            auto colon = peer.rfind(':');
            pid_t pid = colon == std::string::npos ? 0
                      : static_cast<pid_t>(std::atoi(peer.c_str() + colon + 1));
            if (pid > 0) return resolve_author(pid, claim);
            return "unknown";
        }
        return (claim.empty() ? "?" : claim) + "@" + (peer.empty() ? "tcp" : peer);
    }

    void drain(void* sock, bool ipc)
    {
        for (int i = 0; i < 1000; ++i) {
            zmq_msg_t msg;
            zmq_msg_init(&msg);
            if (zmq_msg_recv(&msg, sock, ZMQ_DONTWAIT) < 0) {
                zmq_msg_close(&msg);
                break;
            }
            std::size_t n = zmq_msg_size(&msg);
            std::string err;
            {
                std::lock_guard<std::mutex> lk(mtx);
                const char* data = static_cast<char*>(zmq_msg_data(&msg));
                if (n > platform::EnvClient::MAX_WRITE) {
                    ++rejected;
                    err = "too large";
                } else if (too_deep(data, n, MAX_DEPTH)) {
                    ++rejected;
                    err = "too deep";
                } else {
                    json w = json::parse(data, data + n, nullptr, false);
                    if (w.is_discarded()) { ++rejected; err = "bad json"; }
                    else safe_apply(w, [&](const json& x) { return author_of_msg(msg, ipc, x); }, err);
                }
                if (!err.empty()) log_rejected("écriture refusée : " + err);
            }
            zmq_msg_close(&msg);
        }
    }

    void intake_loop()
    {
        while (running) {
            zmq_pollitem_t items[2] = {{pull, 0, ZMQ_POLLIN, 0}, {tcp_pull, 0, ZMQ_POLLIN, 0}};
            int rc = zmq_poll(items, tcp_pull ? 2 : 1, 50);
            if (rc > 0) {
                if (items[0].revents & ZMQ_POLLIN) drain(pull, true);
                if (tcp_pull && (items[1].revents & ZMQ_POLLIN)) drain(tcp_pull, false);
            }
            std::lock_guard<std::mutex> lk(mtx);
            sweep(steady_ms());
        }
    }

    void accept_loop(int srv, bool local)
    {
        while (running) {
            struct pollfd p{srv, POLLIN, 0};
            if (::poll(&p, 1, 200) <= 0) continue;
            int cli = ::accept4(srv, nullptr, nullptr, SOCK_CLOEXEC);
            if (cli < 0) {
                if (errno == EMFILE || errno == ENFILE)
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            {
                std::lock_guard<std::mutex> lk(conn_mtx);
                if (static_cast<int>(conns.size()) >= MAX_READERS) {
                    send_all(cli, "{\"error\":\"busy\"}\n");
                    ::close(cli);
                    continue;
                }
                conns.insert(cli);
            }
            std::lock_guard<std::mutex> lk(conn_mtx);
            // Threads finis : joints ici, sans attendre la fermeture.
            for (auto it = workers.begin(); it != workers.end();) {
                if (it->done->load()) { it->thr.join(); it = workers.erase(it); }
                else ++it;
            }
            try {
                auto done = std::make_shared<std::atomic<bool>>(false);
                workers.push_back(Worker{std::thread([this, cli, local, done] {
                    serve_client(cli, local);
                    done->store(true);
                }), done});
            } catch (const std::system_error&) {
                send_all(cli, "{\"error\":\"busy\"}\n");
                conns.erase(cli);
                ::close(cli);
            }
        }
    }

    void serve_client(int fd, bool local)
    {
        struct timeval tv{READ_TIMEOUT_S, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        // Une commande par connexion, puis fermeture : les clients qui lisent
        // jusqu'à la fin de la connexion (comme avant) restent valables.
        LineReader rd{fd, {}};
        std::string line;
        // Auteur des écritures de cette connexion : le pid de l'envoyeur
        // (socket Unix, donné par le noyau), sinon son adresse.
        auto peer = [&](const json& w) -> std::string {
            if (local) {
                struct ucred cr{};
                socklen_t len = sizeof(cr);
                if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &len) == 0 && cr.pid > 0)
                    return resolve_author(cr.pid, claim_of(w));
                return "unknown";
            }
            struct sockaddr_in sa{};
            socklen_t len = sizeof(sa);
            char ip[INET_ADDRSTRLEN] = "tcp";
            if (::getpeername(fd, reinterpret_cast<sockaddr*>(&sa), &len) == 0)
                ::inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof(ip));
            std::string claim = claim_of(w);
            return (claim.empty() ? "?" : claim) + "@" + ip;
        };
        if (running && rd.next(line)) {
            std::string reply;
            try {
                reply = command(line, peer);
            } catch (const std::exception& ex) {
                json r;
                r["error"] = std::string("internal: ") + ex.what();
                reply = dump(r);
            }
            send_all(fd, reply + "\n");
        }
        std::lock_guard<std::mutex> lk(conn_mtx);
        conns.erase(fd);
        ::close(fd);
        conn_cv.notify_all();
    }

    // Verrou exclusif (flock) sur <path>. Le fichier peut avoir été retiré
    // et recréé entre open et flock : on vérifie qu'on tient bien celui du
    // chemin.
    bool take_lock(const std::string& path)
    {
        for (int i = 0; i < 5; ++i) {
            int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
            if (fd < 0) return false;
            if (::flock(fd, LOCK_EX | LOCK_NB) != 0) { ::close(fd); return false; }
            struct stat a{}, b{};
            if (::fstat(fd, &a) == 0 && ::stat(path.c_str(), &b) == 0
                && a.st_ino == b.st_ino && a.st_dev == b.st_dev) {
                lock_fd   = fd;
                lock_path = path;
                return true;
            }
            ::close(fd);
        }
        return false;
    }

    bool open(const platform::EnvAddress& a)
    {
        addr      = a;
        unix_path = a.socketPath();
        // Verrou de l'espace : deux environnements lancés au même moment
        // ne peuvent pas tous deux le servir.
        if (!take_lock(unix_path + ".lock")) {
            std::cerr << "[Environnement] " << unix_path
                      << " : un environnement sert déjà cet espace\n";
            return false;
        }
        if (unix_socket_live(unix_path)) {
            std::cerr << "[Environnement] " << unix_path
                      << " : un environnement sert déjà cet espace\n";
            return false;
        }
        unix_srv = listen_unix(unix_path);
        if (unix_srv < 0) {
            std::cerr << "[Environnement] socket " << unix_path << " : "
                      << std::strerror(errno) << "\n";
            return false;
        }

        ctx  = zmq_ctx_new();
        pull = ctx ? zmq_socket(ctx, ZMQ_PULL) : nullptr;
        pub  = ctx ? zmq_socket(ctx, ZMQ_PUB)  : nullptr;
        if (!pull || !pub) return false;
        int rhwm = 10000, shwm = 10000, linger = 0;
        std::int64_t maxmsg = static_cast<std::int64_t>(platform::EnvClient::MAX_WRITE);
        zmq_setsockopt(pull, ZMQ_RCVHWM, &rhwm, sizeof(rhwm));
        zmq_setsockopt(pull, ZMQ_LINGER, &linger, sizeof(linger));
        zmq_setsockopt(pull, ZMQ_MAXMSGSIZE, &maxmsg, sizeof(maxmsg));
        zmq_setsockopt(pub,  ZMQ_SNDHWM, &shwm, sizeof(shwm));
        zmq_setsockopt(pub,  ZMQ_LINGER, &linger, sizeof(linger));
        auto bind = [](void* s, const std::string& ep) {
            if (zmq_bind(s, ep.c_str()) == 0) return true;
            std::cerr << "[Environnement] " << ep << " : " << zmq_strerror(zmq_errno()) << "\n";
            return false;
        };
        if (!bind(pull, a.ipcWriteEndpoint()) || !bind(pub, a.ipcEventEndpoint()))
            return false;
        ipc_bound = true;
        if (a.port > 0) {
            std::string host = "tcp://" + a.bind + ":";
            tcp_pull = zmq_socket(ctx, ZMQ_PULL);
            if (!tcp_pull) return false;
            zmq_setsockopt(tcp_pull, ZMQ_RCVHWM, &rhwm, sizeof(rhwm));
            zmq_setsockopt(tcp_pull, ZMQ_LINGER, &linger, sizeof(linger));
            zmq_setsockopt(tcp_pull, ZMQ_MAXMSGSIZE, &maxmsg, sizeof(maxmsg));
            if (!bind(tcp_pull, host + std::to_string(a.port))
                || !bind(pub, host + std::to_string(a.port + 1)))
                return false;
            tcp_srv = listen_tcp(a.bind, a.port + 2);
            if (tcp_srv < 0) {
                std::cerr << "[Environnement] tcp " << a.bind << ":" << a.port + 2
                          << " : " << std::strerror(errno) << "\n";
                return false;
            }
        }

        {
            std::lock_guard<std::mutex> lk(mtx);
            epoch = static_cast<std::uint64_t>(wall_ms());
            if (const char* j = std::getenv("GAGENT_ENV_JOURNAL")) {
                long long n = std::atoll(j);
                if (n > 0) set_journal_size(static_cast<std::size_t>(n));
            }
        }
        running    = true;
        intake_thr = std::thread(&Impl::intake_loop, this);
        unix_thr   = std::thread(&Impl::accept_loop, this, unix_srv, true);
        if (tcp_srv >= 0) tcp_thr = std::thread(&Impl::accept_loop, this, tcp_srv, false);
        return true;
    }

    void close()
    {
        running = false;
        for (auto* t : {&intake_thr, &unix_thr, &tcp_thr})
            if (t->joinable()) t->join();
        {
            std::unique_lock<std::mutex> lk(conn_mtx);
            for (int fd : conns) ::shutdown(fd, SHUT_RDWR);
        }
        // Chaque lecteur a une échéance (READ_TIMEOUT_S) : la jointure est bornée.
        std::list<Worker> ws;
        {
            std::lock_guard<std::mutex> lk(conn_mtx);
            ws.swap(workers);
        }
        for (auto& w : ws) if (w.thr.joinable()) w.thr.join();
        if (unix_srv >= 0) {
            ::close(unix_srv);
            ::unlink(unix_path.c_str());
            unix_srv = -1;
        }
        if (tcp_srv >= 0) { ::close(tcp_srv); tcp_srv = -1; }
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (pull)     zmq_close(pull);
            if (tcp_pull) zmq_close(tcp_pull);
            if (pub)      zmq_close(pub);
            pull = tcp_pull = pub = nullptr;
        }
        if (ctx) {
            while (zmq_ctx_term(ctx) != 0 && zmq_errno() == EINTR) {}
            ctx = nullptr;
        }
        // ZeroMQ laisse les fichiers ipc : on les retire.
        if (ipc_bound) {
            for (const std::string& ep : {addr.ipcWriteEndpoint(), addr.ipcEventEndpoint()})
                ::unlink(ep.substr(6).c_str());   // après "ipc://"
            ipc_bound = false;
        }
        if (lock_fd >= 0) {
            ::unlink(lock_path.c_str());   // retiré avant d'être relâché
            ::close(lock_fd);
            lock_fd = -1;
        }
    }
};

// -- Environnement ---------------------------------------------------------------

Environnement::Environnement() : impl_(new Impl(this))
{
    udpMonitor = new udp_client_server::udp_client("127.0.0.1", 40013);
}

Environnement::~Environnement()
{
    close();
    delete udpMonitor;
}

bool Environnement::open()
{
    return open(platform::EnvAddress::fromEnvironment());
}

bool Environnement::open(const platform::EnvAddress& addr)
{
    if (isOpen()) return true;
    if (!impl_->open(addr)) {
        impl_->close();
        return false;
    }
    return true;
}

void Environnement::close()
{
    impl_->close();
}

bool Environnement::isOpen() const
{
    return impl_->running;
}

void Environnement::setJournalSize(std::size_t n)
{
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->set_journal_size(n);
}

std::size_t Environnement::journalSize() const
{
    std::lock_guard<std::mutex> lk(impl_->mtx);
    return impl_->journal_max;
}

std::uint64_t Environnement::version() const
{
    std::lock_guard<std::mutex> lk(impl_->mtx);
    return impl_->version;
}

void Environnement::start()
{
    init_env();
    link_attribut();
    if (!open()) {
        std::cerr << "[Environnement] non démarré\n";
        return;
    }
    event_loop();   // bloquant - garde le processus de l'environnement en vie
    close();
}

// -- NSAP - pile d'instantanés -------------------------------------------------

/**
 * Empile l'état courant de toutes les entrées.
 * @return numéro de séquence du snapshot créé + 1
 */
int Environnement::push_nsap()
{
    std::lock_guard<std::mutex> lk(impl_->mtx);
    Impl& m = *impl_;
    int seq = m.nsap_seq++;
    m.snaps[seq] = Snap{m.version, wall_ms(), m.entries};
    m.nsap_index[seq] = current_timestamp();
    std::cout << "[nsap] push #" << seq
              << " (" << m.entries.size() << " entrées) @ "
              << m.nsap_index[seq] << "\n";
    return seq + 1;
}

/**
 * Restaure le snapshot le plus récent (LIFO) et le retire de la pile. Les
 * abonnés reçoivent un événement "reset".
 * @return taille restante de la pile, -1 si la pile était vide
 */
int Environnement::pull_nsap()
{
    std::lock_guard<std::mutex> lk(impl_->mtx);
    Impl& m = *impl_;
    if (m.snaps.empty()) {
        std::cerr << "[nsap] pull : pile vide\n";
        return -1;
    }
    auto it  = std::prev(m.snaps.end());
    int  seq = it->first;
    m.entries = it->second.entries;
    m.snaps.erase(it);
    m.nsap_index.erase(seq);

    // L'état saute : le journal ne permet plus de rattraper.
    ++m.version;
    m.journal.clear();
    m.floor = m.version;
    json ev;
    ev["event"]  = "reset";
    ev["author"] = "env";
    ev["reason"] = "nsap_pull";
    ev["seq"]    = seq;
    m.emit(std::move(ev), false);

    std::cout << "[nsap] pull #" << seq
              << " restauré (" << m.entries.size() << " entrées)"
              << ", reste " << m.snaps.size() << " snap(s)\n";
    return static_cast<int>(m.snaps.size());
}

/**
 * Vide toute la pile de snapshots sans modifier l'état courant.
 */
void Environnement::clear_nsap()
{
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->snaps.clear();
    impl_->nsap_index.clear();
    impl_->nsap_seq = 0;
    std::cout << "[nsap] pile vidée\n";
}

/**
 * Retourne l'index de la pile : { numéro_séquence -> timestamp }.
 * Le pointeur est valide jusqu'au prochain push/pull/clear.
 */
std::map<int, std::string>* Environnement::get_nsaps()
{
    return &impl_->nsap_index;
}

std::string Environnement::peek_nsap(int seq)
{
    std::lock_guard<std::mutex> lk(impl_->mtx);
    json r = impl_->peek_locked(seq);
    return r.is_null() ? "" : dump(r);
}

void Environnement::make_agent()
{
    for (size_t i = 0; i < list_visual_agents.size(); i++)
        delete list_visual_agents[i];
    list_visual_agents.clear();

    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->sweep(steady_ms());
    for (auto& [eid, e] : impl_->entries) {
        auto* v = new VisualAgent();
        v->id   = e.id;
        for (auto it = e.attrs.begin(); it != e.attrs.end(); ++it) {
            const std::string& k = it.key();
            std::string val_str  = as_text(it.value());
            if      (k == id)     { /* l'id de l'entrée fait foi */ }
            else if (k == name)   { v->name    = val_str; }
            else if (k == pos_x)  { try { v->pos_x  = std::stof(val_str); } catch (...) {} }
            else if (k == pos_y)  { try { v->pos_y  = std::stof(val_str); } catch (...) {} }
            else if (k == val)    { v->val     = val_str; }
            else if (k == shape)  { v->shape   = val_str; }
            else if (k == color)  { v->color   = val_str; }
            else if (k == pattern){ v->pattern = val_str; }
            else if (k == size)   { try { v->size   = std::stof(val_str); } catch (...) {} }
            else if (k == size_x) { try { v->size_x = std::stof(val_str); } catch (...) {} }
            else if (k == size_y) { try { v->size_y = std::stof(val_str); } catch (...) {} }
            else if (k == size_z) { try { v->size_z = std::stof(val_str); } catch (...) {} }
            else                  { v->vals.push_back(val_str); }
        }
        if (v->shape.empty()) v->shape = "circle";
        if (v->size  == 0)    v->size  = 5.0f;
        list_visual_agents.push_back(v);
    }
}

int Environnement::sendMsgMonitor(std::string msg)
{
    msg = "Environnement -> " + msg;
    // Le texte et son zéro final, sans lire au-delà de la chaîne.
    // Au plus un datagramme UDP entier (65507 octets de charge utile).
    udpMonitor->send(msg.c_str(), std::min<std::size_t>(msg.size() + 1, 65507));
    return 0;
}

} // namespace gagent
