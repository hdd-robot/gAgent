/*
 * AclMQ.cpp - Définitions des singletons de transport ZeroMQ
 *
 * Ces symboles sont volontairement définis ici (dans libgagent.so) et non
 * dans le header, afin qu'il n'existe qu'une seule instance de PullCache,
 * PushCache et zmq_ctx() par processus, même quand le header est inclus
 * à la fois par libgagent.so et par le binaire appelant.
 */

#include <gagent/messaging/AclMQ.hpp>
#include <gagent/utils/CvWait.hpp>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <cstring>
#include <cerrno>
#include <mutex>
#include <condition_variable>
#include <map>
#include <memory>
#include <thread>
#include <vector>
#include <pthread.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <charconv>
#include <random>

namespace gagent {
namespace messaging {

namespace {
std::mutex g_ctx_mtx;
void*      g_ctx     = nullptr;
pid_t      g_ctx_pid = 0;
} // namespace

void* zmq_ctx()
{
    std::lock_guard<std::mutex> lock(g_ctx_mtx);
    pid_t cur = ::getpid();
    if (g_ctx_pid != cur) {
        if (g_ctx) zmq_ctx_destroy(g_ctx);
        g_ctx     = zmq_ctx_new();
        g_ctx_pid = cur;
    }
    return g_ctx;
}

void zmq_ctx_terminate()
{
    std::lock_guard<std::mutex> lock(g_ctx_mtx);
    if (!g_ctx || g_ctx_pid != ::getpid()) return;
    while (zmq_ctx_term(g_ctx) != 0 && zmq_errno() == EINTR) {}
    g_ctx     = nullptr;
    g_ctx_pid = 0;
}

bool acl_endpoint_in_use(const std::string& name)
{
    std::string ep = acl_endpoint_ipc(name);
    if (ep.rfind("ipc://", 0) != 0) return false;
    std::string path = ep.substr(6);

    struct sockaddr_un addr{};
    if (path.empty() || path.size() >= sizeof(addr.sun_path)) return false;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    // Un socket qui écoute accepte la connexion ; un fichier resté d'un
    // processus terminé la refuse (ECONNREFUSED), un fichier absent aussi.
    bool live = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    ::close(fd);
    return live;
}

PullCache& PullCache::instance()
{
    static PullCache inst;
    return inst;
}

PushCache& PushCache::instance()
{
    static PushCache inst;
    return inst;
}

// -- Identifiant des messages ---------------------------------------------------

std::string acl_new_message_id()
{
    // "m<pid>-<aléa>-<numéro>", en base 36 : une quinzaine d'octets. Le pid
    // distingue les processus d'une machine, l'aléa ceux de même pid (autre
    // machine, pid repris plus tard). Après fork(), le fils a un autre pid :
    // il tire son propre aléa et repart de 1.
    static std::mutex    m;
    static pid_t         owner = 0;
    static std::uint32_t nonce = 0;
    static std::uint64_t next  = 0;

    auto base36 = [](std::uint64_t v, std::string& out) {
        char buf[16];
        const auto r = std::to_chars(buf, buf + sizeof(buf), v, 36);
        out.append(buf, r.ptr);
    };

    const pid_t pid = ::getpid();
    std::uint64_t n;
    std::uint32_t salt;
    {
        std::lock_guard<std::mutex> lk(m);
        if (owner != pid) {
            owner = pid;
            nonce = std::random_device{}();
            next  = 0;
        }
        n    = ++next;
        salt = nonce;
    }
    std::string id = "m";
    base36(static_cast<std::uint64_t>(pid), id);
    id += '-';
    base36(salt, id);
    id += '-';
    base36(n, id);
    return id;
}

// -- ZmqReader ----------------------------------------------------------------

struct ZmqReader::Impl {
    std::mutex                       m;
    std::condition_variable          cv;
    std::map<std::string, Delivery>  entries;
    std::unique_ptr<std::thread>     th;
    pid_t                            pid      = 0;
    bool                             stopping = false;
    bool                             polling  = false;   // tour de lecture en cours
};

ZmqReader& ZmqReader::instance()
{
    static ZmqReader inst;
    return inst;
}

ZmqReader::Impl* ZmqReader::impl()
{
    // Jamais détruit : un thread joignable détruit à la sortie du processus
    // provoquerait std::terminate.
    static Impl* p = new Impl;
    return p;
}

namespace {

std::optional<ACLMessage> parse_and_log(const std::string& name, const std::string& raw)
{
    std::string error;
    auto result = ACLMessage::parse(raw, &error);
    if (!result) {
        // Un message illisible est perdu : il laisse au moins une trace.
        LOG_JSON_ERROR("acl_parse_error",
            {"to",    name},
            {"size",  raw.size()},
            {"error", error}
        );
    }
    if (result) {
        LOG_JSON("acl_recv",
            {"to",      name},
            {"from",    result->getSender().name},
            {"perf",    ACLMessage::performativeToString(result->getPerformative())},
            {"conv",    result->getConversationId()},
            {"msg",     result->getMessageId()},
            LogField::ifSet("reply_with",  result->getReplyWith()),
            LogField::ifSet("in_reply_to", result->getInReplyTo()),
            {"content", result->getContent()}
        );
    }
    return result;
}

} // namespace

std::string ZmqReader::add(const std::string& name, Delivery d)
{
    std::string ep = acl_bind_direct(name);   // socket PULL + endpoint AMS

    Impl* I = impl();
    std::lock_guard<std::mutex> lk(I->m);
    if (I->pid != ::getpid()) {
        I->th.release();          // thread du parent : inexistant ici
        I->entries.clear();
        I->stopping = false;
        I->pid      = ::getpid();
    }
    I->entries[name] = std::move(d);
    if (!I->th) {
        I->stopping = false;
        I->th = std::make_unique<std::thread>(&ZmqReader::loop, this);
#ifdef __linux__
        pthread_setname_np(I->th->native_handle(), "gagent-reader");
#endif
    }
    I->cv.notify_all();
    return ep;
}

void ZmqReader::remove(const std::string& name)
{
    Impl* I = impl();
    std::unique_lock<std::mutex> lk(I->m);
    if (I->pid != ::getpid()) return;
    I->entries.erase(name);
    // Attendre la fin du tour en cours : ensuite, le lecteur ne touche plus
    // au socket de <name>, que l'appelant peut fermer.
    I->cv.wait(lk, [I] { return !I->polling; });
}

bool ZmqReader::owns(const std::string& name)
{
    Impl* I = impl();
    std::lock_guard<std::mutex> lk(I->m);
    return I->pid == ::getpid() && I->entries.count(name) > 0;
}

void ZmqReader::stop()
{
    Impl* I = impl();
    std::unique_ptr<std::thread> th;
    {
        std::lock_guard<std::mutex> lk(I->m);
        if (I->pid != ::getpid() || !I->th) return;
        I->stopping = true;
        th = std::move(I->th);
        I->cv.notify_all();
    }
    // Le thread termine son tour (poll de 50 ms au plus) puis sort.
    if (th->joinable()) th->join();
    std::lock_guard<std::mutex> lk(I->m);
    I->entries.clear();
    I->stopping = false;
}

void ZmqReader::loop()
{
    Impl* I = impl();
    for (;;) {
        std::vector<zmq_pollitem_t>  items;
        std::vector<std::string>     names;
        std::vector<Delivery>        delivs;
        {
            std::unique_lock<std::mutex> lk(I->m);
            if (I->stopping) return;
            for (auto& [n, d] : I->entries) {
                if (void* sock = PullCache::instance().find(n)) {
                    items.push_back(zmq_pollitem_t{sock, 0, ZMQ_POLLIN, 0});
                    names.push_back(n);
                    delivs.push_back(d);
                }
            }
            if (items.empty()) {
                detail::cvWaitFor(I->cv, lk, std::chrono::milliseconds(50),
                                  [I] { return I->stopping; });
                continue;
            }
            // Le verrou n'est PAS tenu pendant le poll (sinon add/remove
            // seraient affamés) ; remove() attend que polling repasse à faux
            // avant de rendre la main, donc aucun socket n'est fermé pendant
            // ce tour.
            I->polling = true;
        }

        std::vector<std::pair<std::size_t, ACLMessage>> out;
        int rc = zmq_poll(items.data(), static_cast<int>(items.size()), 50);
        if (rc > 0) {
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (!(items[i].revents & ZMQ_POLLIN)) continue;
                // Lot borné : sous un afflux, livrer régulièrement plutôt
                // que de vider tout l'arriéré avant la première livraison.
                for (int batch = 0; batch < 64; ++batch) {
                    zmq_msg_t zmsg;
                    zmq_msg_init(&zmsg);
                    int n = zmq_msg_recv(&zmsg, items[i].socket, ZMQ_DONTWAIT);
                    if (n < 0) { zmq_msg_close(&zmsg); break; }   // EAGAIN : vidé
                    std::string raw(static_cast<char*>(zmq_msg_data(&zmsg)),
                                    zmq_msg_size(&zmsg));
                    zmq_msg_close(&zmsg);
                    if (auto msg = parse_and_log(names[i], raw))
                        out.emplace_back(i, std::move(*msg));
                }
            }
        }

        {
            std::lock_guard<std::mutex> lk(I->m);
            I->polling = false;
            I->cv.notify_all();
        }
        // Livraison hors verrou : le rappel prend le verrou de la boîte.
        // Un message lu juste avant un remove() est quand même livré : la
        // boîte débranchée le garde (rien n'est jeté).
        for (auto& [i, msg] : out) if (delivs[i]) delivs[i](std::move(msg));
    }
}

// -- Redirection de l'API libre -----------------------------------------------

namespace {
std::mutex                    g_redirect_mtx;
std::shared_ptr<AclRedirect>  g_redirect;
pid_t                         g_redirect_pid = 0;
} // namespace

void setAclRedirect(std::shared_ptr<AclRedirect> r)
{
    std::lock_guard<std::mutex> lk(g_redirect_mtx);
    g_redirect     = std::move(r);
    g_redirect_pid = ::getpid();
}

std::shared_ptr<AclRedirect> aclRedirect()
{
    std::lock_guard<std::mutex> lk(g_redirect_mtx);
    if (g_redirect_pid != ::getpid()) return nullptr;
    return g_redirect;
}

} // namespace messaging
} // namespace gagent
