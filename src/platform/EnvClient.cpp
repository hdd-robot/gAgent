/*
 * EnvClient.cpp - Client de l'Environnement (voir EnvClient.hpp)
 */

#include <gagent/platform/EnvClient.hpp>
#include <gagent/platform/PlatformConfig.hpp>

#include <nlohmann/json.hpp>
#include <zmq.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <algorithm>
#include <mutex>
#include <thread>

using json = nlohmann::json;

namespace gagent {
namespace platform {

// -- EnvAddress ----------------------------------------------------------------

bool EnvAddress::validSpace(const std::string& s)
{
    if (s.size() > 64) return false;
    for (char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
               || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

// Espace local : n'hérite pas de GAGENT_ENV_HOST / GAGENT_ENV_PORT.
EnvAddress EnvAddress::forSpace(const std::string& space)
{
    EnvAddress a;
    a.space = space;
    if (const char* b = std::getenv("GAGENT_ENV_BIND"); b && *b) a.bind = b;
    return a;
}

EnvAddress EnvAddress::fromEnvironment()
{
    EnvAddress a;
    a.space = instance_name();
    if (const char* h = std::getenv("GAGENT_ENV_HOST")) a.host = h;
    if (const char* p = std::getenv("GAGENT_ENV_PORT")) a.port = std::atoi(p);
    if (const char* b = std::getenv("GAGENT_ENV_BIND"); b && *b) a.bind = b;
    if (a.port < 0 || a.port > 65533) a.port = 0;
    return a;
}

static std::string env_base(const std::string& space)
{
    return space.empty() ? "/tmp/gagent_env" : "/tmp/gagent_" + space + "_env";
}

std::string EnvAddress::socketPath()       const { return env_base(space) + ".sock"; }
std::string EnvAddress::ipcWriteEndpoint() const { return "ipc://" + env_base(space) + ".in"; }
std::string EnvAddress::ipcEventEndpoint() const { return "ipc://" + env_base(space) + ".pub"; }

std::string EnvAddress::writeEndpoint() const
{
    return remote() ? "tcp://" + host + ":" + std::to_string(port) : ipcWriteEndpoint();
}

std::string EnvAddress::eventEndpoint() const
{
    return remote() ? "tcp://" + host + ":" + std::to_string(port + 1) : ipcEventEndpoint();
}

// -- Écrivain du processus : un socket PUSH par adresse, non bloquant --------

namespace {

struct Writer {
    std::mutex mtx;
    void*      ctx = nullptr;
    pid_t      pid = 0;
    std::map<std::string, void*> socks;
    std::string author;
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<bool> warned{false};
};

// Jamais détruit : utilisable jusqu'au bout (atexit, _exit).
Writer& writer()
{
    static Writer* w = new Writer;
    return *w;
}

void flush_at_exit() { EnvClient::flush(); }

// Sous w.mtx. Après un fork, le contexte du père est abandonné (ses threads
// n'existent pas dans le fils) : on en crée un neuf.
void* writer_socket(Writer& w, const std::string& ep)
{
    if (w.pid != ::getpid()) {
        w.ctx = nullptr;
        w.socks.clear();
        w.pid = ::getpid();
    }
    if (!w.ctx) {
        w.ctx = zmq_ctx_new();
        if (!w.ctx) return nullptr;
        static std::once_flag once;
        std::call_once(once, [] { std::atexit(flush_at_exit); });
    }
    auto it = w.socks.find(ep);
    if (it != w.socks.end()) return it->second;

    void* s = zmq_socket(w.ctx, ZMQ_PUSH);
    if (!s) return nullptr;
    int hwm = 10000, linger = 300;
    zmq_setsockopt(s, ZMQ_SNDHWM, &hwm, sizeof(hwm));
    zmq_setsockopt(s, ZMQ_LINGER, &linger, sizeof(linger));
    if (zmq_connect(s, ep.c_str()) != 0) {
        zmq_close(s);
        return nullptr;
    }
    w.socks[ep] = s;
    return s;
}

void count_drop(Writer& w, const char* why)
{
    w.dropped++;
    if (!w.warned.exchange(true))
        std::cerr << "[gAgent] environnement : écriture perdue (" << why
                  << ") ; les suivantes sont comptées sans message "
                     "(EnvClient::droppedWrites)\n";
}

// -- Socket de lecture ---------------------------------------------------------

int connect_reader(const EnvAddress& a)
{
    int fd = -1;
    if (a.remote()) {
        struct addrinfo hints{}, *res = nullptr;
        hints.ai_family   = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        std::string port = std::to_string(a.port + 2);
        if (::getaddrinfo(a.host.c_str(), port.c_str(), &hints, &res) != 0) return -1;
        for (auto* p = res; p; p = p->ai_next) {
            fd = ::socket(p->ai_family, p->ai_socktype | SOCK_CLOEXEC, p->ai_protocol);
            if (fd < 0) continue;
            struct timeval tv{EnvClient::READ_TIMEOUT_MS / 1000, 0};
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (::connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
            ::close(fd);
            fd = -1;
        }
        ::freeaddrinfo(res);
        return fd;
    }

    std::string path = a.socketPath();
    struct sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) return -1;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct timeval tv{EnvClient::READ_TIMEOUT_MS / 1000, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// Une commande sur le socket de lecture, la réponse sans fin de ligne ("" :
// échec).
std::string raw_request(const EnvAddress& a, const std::string& cmd)
{
    int fd = connect_reader(a);
    if (fd < 0) return "";

    std::string msg = cmd + "\n";
    std::size_t off = 0;
    while (off < msg.size()) {
        ssize_t n = ::send(fd, msg.data() + off, msg.size() - off, MSG_NOSIGNAL);
        if (n <= 0) { ::close(fd); return ""; }
        off += static_cast<std::size_t>(n);
    }

    std::string response;
    char buf[8192];
    while (true) {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        response.append(buf, static_cast<std::size_t>(n));
        if (response.back() == '\n') break;
    }
    ::close(fd);

    while (!response.empty() && (response.back() == '\n' || response.back() == '\r'))
        response.pop_back();
    return response;
}

// Texte JSON d'une valeur ; un texte UTF-8 invalide est remplacé (U+FFFD),
// comme côté environnement, au lieu de faire échouer l'écriture.
std::string dump(const json& j)
{
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

// -- EnvClient -----------------------------------------------------------------

EnvClient::EnvClient() : addr_(EnvAddress::fromEnvironment()) {}
EnvClient::EnvClient(EnvAddress addr) : addr_(std::move(addr)) {}

void EnvClient::setDefaultAuthor(const std::string& name)
{
    Writer& w = writer();
    std::lock_guard<std::mutex> lk(w.mtx);
    w.author = name;
}

std::string EnvClient::defaultAuthor()
{
    Writer& w = writer();
    std::lock_guard<std::mutex> lk(w.mtx);
    return w.author;
}

std::uint64_t EnvClient::droppedWrites() { return writer().dropped.load(); }

void EnvClient::flush()
{
    Writer& w = writer();
    std::lock_guard<std::mutex> lk(w.mtx);
    if (w.pid != ::getpid() || !w.ctx) return;
    for (auto& [ep, s] : w.socks) zmq_close(s);
    w.socks.clear();
    // Respecte le linger (300 ms) : livre ce qui attend encore.
    while (zmq_ctx_term(w.ctx) != 0 && zmq_errno() == EINTR) {}
    w.ctx = nullptr;
}

std::string EnvClient::request(const std::string& cmd)
{
    return raw_request(addr_, cmd);
}

std::string EnvClient::getAgents()                 { return request("GET_AGENTS"); }
std::string EnvClient::getNsap()                   { return request("GET_NSAP"); }
// Id en chaîne JSON : il peut contenir un retour à la ligne.
std::string EnvClient::get(const std::string& id)  { return request("GET " + dump(json(id))); }
std::string EnvClient::stats()                     { return request("STATS"); }
std::string EnvClient::peekNsap(int seq)           { return request("PEEK_NSAP " + std::to_string(seq)); }
std::string EnvClient::since(std::uint64_t v)      { return request("SINCE " + std::to_string(v)); }
std::string EnvClient::journal(std::size_t n)      { return request(n ? "JOURNAL " + std::to_string(n) : "JOURNAL"); }

std::string EnvClient::query(const std::string& filter_json)
{
    // Une seule ligne : le filtre est réécrit sans retour à la ligne.
    json f = json::parse(filter_json.empty() ? "{}" : filter_json, nullptr, false);
    if (f.is_discarded() || !f.is_object()) return "";
    return request("QUERY " + dump(f));
}

std::int64_t EnvClient::version()
{
    json r = json::parse(request("VERSION"), nullptr, false);
    if (r.is_discarded() || !r.contains("version")) return -1;
    return r["version"].get<std::int64_t>();
}

bool EnvClient::send(const std::string& op, const std::string& id,
                     const std::string& attrs_json,
                     const std::vector<std::string>& keys, const Options& o,
                     const std::string& content_json)
{
    json w;
    w["op"] = op;
    if (!id.empty()) w["id"] = id;
    if (!o.type.empty()) w["type"] = o.type;
    if (!o.default_id.empty()) w["default_id"] = o.default_id;
    // Nom proposé par ce processus : l'environnement ne le retient qu'à la
    // première écriture du processus, et s'il n'est pas déjà pris.
    std::string me = defaultAuthor();
    if (!me.empty()) w["author"] = me;
    if (!content_json.empty()) {
        json c = json::parse(content_json, nullptr, false);
        if (c.is_discarded()) return false;
        w["content"] = std::move(c);
    }
    if (o.ttl_ms >= 0) w["ttl_ms"] = o.ttl_ms;
    if (!attrs_json.empty()) {
        json a = json::parse(attrs_json, nullptr, false);
        if (a.is_discarded() || !a.is_object()) return false;
        w["attrs"] = std::move(a);
    }
    if (!keys.empty()) w["keys"] = keys;
    if (op == "delete" && id.empty()) w["if_author"] = true;

    std::string line = dump(w);
    if (line.size() > MAX_WRITE) {
        Writer& wr = writer();
        count_drop(wr, "écriture de plus de 64 Ko");
        return false;
    }

    if (o.sync) {
        json r = json::parse(request("WRITE " + line), nullptr, false);
        return !r.is_discarded() && r.value("ok", false);
    }

    Writer& wr = writer();
    std::lock_guard<std::mutex> lk(wr.mtx);
    void* s = writer_socket(wr, addr_.writeEndpoint());
    if (!s) { count_drop(wr, "socket"); return false; }
    if (zmq_send(s, line.data(), line.size(), ZMQ_DONTWAIT) < 0) {
        count_drop(wr, "file pleine ou environnement absent");
        return false;
    }
    return true;
}

static std::string map_to_json(const std::map<std::string, std::string>& attrs)
{
    json a = json::object();
    for (auto& [k, v] : attrs) a[k] = v;
    return dump(a);
}

bool EnvClient::put(const std::string& id, const std::map<std::string, std::string>& attrs,
                    const Options& o)
{
    std::string j = map_to_json(attrs);
    return !j.empty() && send("put", id, j, {}, o);
}

bool EnvClient::putJson(const std::string& id, const std::string& attrs_json, const Options& o)
{
    return send("put", id, attrs_json.empty() ? "{}" : attrs_json, {}, o);
}

bool EnvClient::merge(const std::string& id, const std::map<std::string, std::string>& attrs,
                      const Options& o)
{
    std::string j = map_to_json(attrs);
    return !j.empty() && send("merge", id, j, {}, o);
}

bool EnvClient::mergeJson(const std::string& id, const std::string& attrs_json, const Options& o)
{
    return send("merge", id, attrs_json.empty() ? "{}" : attrs_json, {}, o);
}

bool EnvClient::unset(const std::string& id, const std::vector<std::string>& keys,
                      const Options& o)
{
    if (id.empty() || keys.empty()) return false;
    return send("unset", id, "", keys, o);
}

bool EnvClient::remove(const std::string& id, const Options& o)
{
    return send("delete", id, "", {}, o);
}

bool EnvClient::broadcast(const std::string& text, const Options& o)
{
    std::string c;
    c = dump(json(text));
    return send("broadcast", "", "", {}, o, c);
}

bool EnvClient::broadcastJson(const std::string& content_json, const Options& o)
{
    if (content_json.empty()) return false;
    return send("broadcast", "", "", {}, o, content_json);
}

// -- EnvSubscription -----------------------------------------------------------

struct EnvSubscription::Impl {
    Filter        filter;
    EnvClient     client;
    void*         ctx = nullptr;
    void*         sub = nullptr;
    std::uint64_t last = 0;
    std::uint64_t epoch = 0;
    bool          known = false;      // epoch et last connus
    std::uint64_t resyncs = 0;
    std::int64_t  last_check = 0;
    std::deque<std::string> pending;

    explicit Impl(Filter f, EnvAddress a) : filter(std::move(f)), client(std::move(a)) {}

    bool match_entry(const json& e) const
    {
        if (!filter.type.empty() && e.value("type", "") != filter.type) return false;
        if (!filter.id.empty() && e.value("id", "") != filter.id) return false;
        if (!filter.id_prefix.empty()
            && e.value("id", "").rfind(filter.id_prefix, 0) != 0) return false;
        return true;
    }

    bool match(const json& ev) const
    {
        if (ev.value("event", "") == "broadcast") return filter.broadcasts;
        if (!match_entry(ev)) return false;
        if (ev.value("event", "") == "updated" && !filter.keys.empty()) {
            auto ch = ev.find("changed");
            if (ch == ev.end() || !ch->is_array()) return false;
            for (auto& k : *ch)
                for (auto& want : filter.keys)
                    if (k.is_string() && k.get<std::string>() == want) return true;
            return false;
        }
        return true;
    }

    // Toutes les entrées (filtrées) : un événement "reset".
    // Version courante et époque de l'environnement (VERSION).
    bool current(std::uint64_t& e, std::uint64_t& v)
    {
        json r = json::parse(raw_request(client.address(), "VERSION"), nullptr, false);
        if (r.is_discarded() || !r.contains("version") || !r["version"].is_number_unsigned())
            return false;
        e = r.value("epoch", std::uint64_t{0});
        v = r["version"].get<std::uint64_t>();
        return true;
    }

    // Point de départ « maintenant » : rien de ce qui précède n'est livré.
    bool start_now()
    {
        std::uint64_t e = 0, v = 0;
        if (!current(e, v)) return false;
        epoch = e;
        last  = v;
        known = true;
        return true;
    }

    void full_reset()
    {
        json r = json::parse(client.query("{}"), nullptr, false);
        if (r.is_discarded() || !r.contains("version")) return;
        json out;
        out["event"]   = "reset";
        out["epoch"]   = r.value("epoch", std::uint64_t{0});
        out["version"] = r["version"];
        out["entries"] = json::array();
        for (auto& e : r["entries"]) if (match_entry(e)) out["entries"].push_back(e);
        epoch = out["epoch"].get<std::uint64_t>();
        last  = r["version"].get<std::uint64_t>();
        known = true;
        pending.push_back(out.dump());
    }

    // Événements manqués depuis last (ou reset complet).
    void catch_up(bool count = true)
    {
        // Point de départ encore inconnu (environnement absent ou occupé au
        // début) : on part de maintenant, sans rejouer le journal.
        if (!known) { start_now(); return; }
        if (count) resyncs++;
        json r = json::parse(client.since(last), nullptr, false);
        if (r.is_discarded() || !r.contains("version")) return;
        std::uint64_t e = r.value("epoch", std::uint64_t{0});
        if (e != epoch || r.value("reset", false)) {
            full_reset();
            return;
        }
        epoch = e;
        known = true;
        for (auto& ev : r["events"]) {
            std::uint64_t v = ev.value("version", std::uint64_t{0});
            if (v <= last) continue;
            last = v;
            if (match(ev)) pending.push_back(ev.dump());
        }
        std::uint64_t v = r["version"].get<std::uint64_t>();
        if (v > last) last = v;
    }

    void handle(const std::string& msg)
    {
        json ev = json::parse(msg, nullptr, false);
        if (ev.is_discarded()) return;
        std::uint64_t e = ev.value("epoch", std::uint64_t{0});
        std::uint64_t v = ev.value("version", std::uint64_t{0});
        if (!known) {
            // Départ encore inconnu : il est pris juste avant ce premier
            // événement reçu (postérieur à l'abonnement), puis rattrapé.
            if (!start_now()) return;
            if (e == epoch && v > 0 && v - 1 < last) {
                last = v - 1;
                catch_up(false);
            }
            return;
        }
        if (e != epoch) { catch_up(); return; }
        if (v <= last) return;
        if (v != last + 1) { catch_up(); return; }
        if (ev.value("event", "") == "reset") { full_reset(); return; }
        last = v;
        if (match(ev)) pending.push_back(msg);
    }

    // Sans événement depuis un moment : vérifie qu'on n'a rien manqué
    // (événement perdu, environnement lancé ou relancé entre-temps).
    void check()
    {
        last_check = now_ms();
        std::int64_t v = client.version();
        if (v < 0) return;
        if (!known || static_cast<std::uint64_t>(v) != last) catch_up();
    }
};

EnvSubscription::EnvSubscription(Filter f, EnvAddress addr, std::int64_t from_version)
    : impl_(new Impl(std::move(f), addr))
{
    Impl& m = *impl_;
    m.ctx = zmq_ctx_new();
    if (m.ctx) m.sub = zmq_socket(m.ctx, ZMQ_SUB);
    if (m.sub) {
        int hwm = 10000, linger = 0;
        zmq_setsockopt(m.sub, ZMQ_RCVHWM, &hwm, sizeof(hwm));
        zmq_setsockopt(m.sub, ZMQ_LINGER, &linger, sizeof(linger));
        zmq_setsockopt(m.sub, ZMQ_SUBSCRIBE, "", 0);
        zmq_connect(m.sub, addr.eventEndpoint().c_str());
    }
    // Point de départ : maintenant, ou la version demandée. VERSION est
    // retenté quelques fois (environnement occupé) ; sinon, le départ est
    // fixé plus tard, à la première réponse, sans rejouer le journal.
    std::uint64_t e = 0, cur = 0;
    bool ok = false;
    for (int i = 0; i < 5 && !(ok = m.current(e, cur)); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20 << i));
    if (ok) {
        m.epoch = e;
        m.known = true;
        m.last  = from_version < 0 ? cur
                : std::min<std::uint64_t>(static_cast<std::uint64_t>(from_version), cur);
        if (m.last < cur) m.catch_up(false);
    }
    m.last_check = now_ms();
}

EnvSubscription::~EnvSubscription()
{
    if (impl_->sub) zmq_close(impl_->sub);
    if (impl_->ctx) zmq_ctx_term(impl_->ctx);
}

std::string EnvSubscription::next(int timeout_ms)
{
    Impl& m = *impl_;
    const std::int64_t deadline = now_ms() + (timeout_ms < 0 ? 0 : timeout_ms);
    bool polled = false, more = false;   // more : un message vient d'être lu
    while (true) {
        if (!m.pending.empty()) {
            std::string ev = std::move(m.pending.front());
            m.pending.pop_front();
            return ev;
        }
        if (!m.sub) return "";
        // Au moins un passage, même avec timeout_ms <= 0 (lecture sans attente).
        std::int64_t left = std::max<std::int64_t>(deadline - now_ms(), 0);
        if (polled && left == 0 && !more) return "";
        polled = true;
        more   = false;

        zmq_pollitem_t item{m.sub, 0, ZMQ_POLLIN, 0};
        int rc = zmq_poll(&item, 1, static_cast<long>(std::min<std::int64_t>(left, 1000)));
        if (rc > 0 && (item.revents & ZMQ_POLLIN)) {
            zmq_msg_t msg;
            zmq_msg_init(&msg);
            if (zmq_msg_recv(&msg, m.sub, ZMQ_DONTWAIT) >= 0) {
                more = true;
                m.handle(std::string(static_cast<char*>(zmq_msg_data(&msg)), zmq_msg_size(&msg)));
            }
            zmq_msg_close(&msg);
        } else if (now_ms() - m.last_check >= 1000) {
            m.check();
        }
    }
}

void EnvSubscription::resync()
{
    impl_->pending.clear();
    impl_->resyncs++;
    impl_->full_reset();
}

std::uint64_t EnvSubscription::lastVersion() const { return impl_->last; }
std::uint64_t EnvSubscription::resyncs()     const { return impl_->resyncs; }

} // namespace platform
} // namespace gagent
