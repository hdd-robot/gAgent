#include <gagent/fipa/Directory.hpp>
#include <gagent/platform/PlatformConfig.hpp>

#include <gagent/core/Agent.hpp>
#include <gagent/utils/Logger.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>

#include "../../platform/common/process.hpp"
#include "../../platform/common/properties.hpp"
#include "../../platform/common/socket_utils.hpp"
#include "../platform/PlatformSocket.hpp"

namespace gagent {
namespace fipa {

using platform::ServiceInfo;

namespace {

const char* const ENTRY_NAME = "df-entry";
const std::string K_LANGUAGES  = std::string(RESERVED_PREFIX) + "languages";
const std::string K_ONTOLOGIES = std::string(RESERVED_PREFIX) + "ontologies";
const std::string K_PROTOCOLS  = std::string(RESERVED_PREFIX) + "protocols";
const std::string K_NAME       = std::string(RESERVED_PREFIX) + "name";
const std::string K_TYPE       = std::string(RESERVED_PREFIX) + "type";
const std::string K_OWNERSHIP  = std::string(RESERVED_PREFIX) + "ownership";

/** Vrai si `v` tient tel quel dans un mot du protocole texte. */
bool isToken(const std::string& v)
{
    if (v.empty() || v == "-" || v == "*") return false;
    for (unsigned char c : v)
        if (c <= ' ' || c == 0x7f) return false;
    return true;
}

/** Un mot du protocole texte qui tient lieu de `v`. */
std::string token(const std::string& v)
{
    if (v.empty()) return "-";
    if (isToken(v)) return v;
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : v) {
        if (c <= ' ' || c == 0x7f || c == '%' || c == '*' || c == '-') {
            out += '%'; out += hex[c >> 4]; out += hex[c & 15];
        } else {
            out += char(c);
        }
    }
    return out;
}

std::string plain(const std::string& word) { return word == "-" ? "" : word; }

std::string firstToken(const std::vector<std::string>& list)
{
    return !list.empty() && isToken(list.front()) ? list.front() : "";
}

std::string listText(const std::vector<std::string>& list)
{
    std::vector<sl::Node> e;
    for (const auto& v : list) e.push_back(sl::isWord(v) ? sl::symbol(v) : sl::string(v));
    return sl::print(sl::set(std::move(e)));
}

/** Le terme SL écrit dans `text`, ou nullopt. */
std::optional<sl::Node> termOf(const std::string& text)
{
    // Lu comme l'argument d'un prédicat : seul, il serait pris pour une formule.
    auto e = sl::single("((v " + text + "))");
    if (!e || e->children.size() != 1) return std::nullopt;
    return std::move(e->children[0]);
}

std::vector<std::string> listOf(const std::string& text)
{
    std::vector<std::string> out;
    const auto e = termOf(text);
    if (!e || e->kind != sl::Node::Kind::Set) return out;
    for (const auto& c : e->children)
        if (std::find(out.begin(), out.end(), c.text) == out.end()) out.push_back(c.text);
    return out;
}

/** La valeur d'une propriété relue : un nombre s'il en a la forme, sinon une chaîne. */
sl::Node valueOf(const std::string& text)
{
    if (!text.empty() && (std::isdigit(static_cast<unsigned char>(text[0])) ||
                          text[0] == '+' || text[0] == '-' || text[0] == '.')) {
        const auto e = termOf(text);
        if (e && (e->kind == sl::Node::Kind::Integer || e->kind == sl::Node::Kind::Float) &&
            e->text == text) return *e;
    }
    return sl::string(text);
}

void addOnce(std::vector<std::string>& list, const std::string& v)
{
    if (!v.empty() && std::find(list.begin(), list.end(), v) == list.end()) list.push_back(v);
}

bool sameRow(const ServiceInfo& a, const ServiceInfo& b)
{
    return a.agentName == b.agentName && a.type == b.type && a.serviceName == b.serviceName &&
           plain(a.language) == plain(b.language) && plain(a.ontology) == plain(b.ontology) &&
           plain(a.interactionProtocol) == plain(b.interactionProtocol) &&
           plain(a.ownership) == plain(b.ownership);
}

} // namespace

// -- Correspondance avec les lignes ------------------------------------------------------

std::vector<ServiceInfo> toRows(const DfAgentDescription& d)
{
    std::vector<ServiceInfo> rows;
    for (const auto& s : d.services) {
        ServiceInfo r;
        r.agentName   = d.name.name;
        r.type        = token(s.type);
        r.serviceName = token(s.name);
        r.language            = firstToken(s.languages);
        r.ontology            = firstToken(s.ontologies);
        r.interactionProtocol = firstToken(s.protocols);
        r.ownership           = isToken(s.ownership) ? s.ownership : "";
        for (const auto& p : s.properties) r.properties[p.name] = propertyText(p.value);
        r.properties[K_LANGUAGES]  = listText(s.languages);
        r.properties[K_ONTOLOGIES] = listText(s.ontologies);
        r.properties[K_PROTOCOLS]  = listText(s.protocols);
        if (r.type != s.type)             r.properties[K_TYPE] = s.type;
        if (r.serviceName != s.name)      r.properties[K_NAME] = s.name;
        if (r.ownership != s.ownership)   r.properties[K_OWNERSHIP] = s.ownership;
        rows.push_back(std::move(r));
    }
    ServiceInfo entry;
    entry.agentName   = d.name.name;
    entry.type        = ENTRY_TYPE;
    entry.serviceName = ENTRY_NAME;
    if (!d.languages.empty())  entry.properties["languages"]  = listText(d.languages);
    if (!d.ontologies.empty()) entry.properties["ontologies"] = listText(d.ontologies);
    if (!d.protocols.empty())  entry.properties["protocols"]  = listText(d.protocols);
    if (!d.scope.empty())      entry.properties["scope"]      = listText(d.scope);
    if (!d.lease_time.empty()) entry.properties["lease-time"] = d.lease_time;
    rows.push_back(std::move(entry));
    return rows;
}

std::map<std::string, DfEntry> fromRows(const std::vector<ServiceInfo>& rows)
{
    std::map<std::string, DfEntry> out;
    for (const auto& r : rows) {
        DfEntry& e = out[r.agentName];
        DfAgentDescription& d = e.description;
        d.name = AgentIdentifier(r.agentName);
        auto prop = [&](const std::string& k) -> const std::string* {
            auto it = r.properties.find(k);
            return it == r.properties.end() ? nullptr : &it->second;
        };
        if (r.type == ENTRY_TYPE) {
            e.registered = true;
            e.own_rows.push_back(r);
            if (auto* v = prop("languages"))  for (auto& x : listOf(*v)) addOnce(d.languages, x);
            if (auto* v = prop("ontologies")) for (auto& x : listOf(*v)) addOnce(d.ontologies, x);
            if (auto* v = prop("protocols"))  for (auto& x : listOf(*v)) addOnce(d.protocols, x);
            if (auto* v = prop("scope"))      d.scope = listOf(*v);
            if (auto* v = prop("lease-time")) d.lease_time = *v;
            continue;
        }
        const bool own = prop(K_LANGUAGES) != nullptr;
        if (r.type == LANGUAGE_TYPE && !own) {
            addOnce(d.languages, r.serviceName);
            continue;
        }
        ServiceDescription s;
        s.type      = plain(r.type);
        s.name      = plain(r.serviceName);
        s.ownership = plain(r.ownership);
        if (own) {
            e.own_rows.push_back(r);
            s.languages  = listOf(*prop(K_LANGUAGES));
            if (auto* v = prop(K_ONTOLOGIES)) s.ontologies = listOf(*v);
            if (auto* v = prop(K_PROTOCOLS))  s.protocols  = listOf(*v);
            if (auto* v = prop(K_TYPE))       s.type = *v;
            if (auto* v = prop(K_NAME))       s.name = *v;
            if (auto* v = prop(K_OWNERSHIP))  s.ownership = *v;
        } else {
            addOnce(s.languages,  plain(r.language));
            addOnce(s.ontologies, plain(r.ontology));
            addOnce(s.protocols,  plain(r.interactionProtocol));
        }
        for (const auto& [k, v] : r.properties)
            if (k.compare(0, std::string(RESERVED_PREFIX).size(), RESERVED_PREFIX) != 0)
                s.properties.push_back(Property{k, valueOf(v)});
        d.services.push_back(std::move(s));
    }
    return out;
}

// -- MemoryDfDirectory -------------------------------------------------------------------

std::optional<std::vector<ServiceInfo>> MemoryDfDirectory::rows()
{
    std::lock_guard<std::mutex> lk(m_);
    const auto now = time::currentClock().now();
    rows_.erase(std::remove_if(rows_.begin(), rows_.end(), [&](const Row& r) {
        return (r.expires && *r.expires <= now) || (alive_ && !alive_(r.info.agentName));
    }), rows_.end());
    std::vector<ServiceInfo> out;
    for (const auto& r : rows_) out.push_back(r.info);
    return out;
}

bool MemoryDfDirectory::put(const ServiceInfo& row, std::int64_t ttl_ms)
{
    std::lock_guard<std::mutex> lk(m_);
    Row fresh{row, std::nullopt};
    if (ttl_ms > 0) fresh.expires = time::currentClock().now() + std::chrono::milliseconds(ttl_ms);
    for (auto& r : rows_)
        if (sameRow(r.info, row)) { r = std::move(fresh); return true; }
    rows_.push_back(std::move(fresh));
    return true;
}

bool MemoryDfDirectory::remove(const std::string& agent, const std::string& type, const std::string& name)
{
    std::lock_guard<std::mutex> lk(m_);
    const std::size_t before = rows_.size();
    rows_.erase(std::remove_if(rows_.begin(), rows_.end(), [&](const Row& r) {
        return r.info.agentName == agent && r.info.type == type && r.info.serviceName == name;
    }), rows_.end());
    return rows_.size() != before;
}

void MemoryDfDirectory::removeAgent(const std::string& agent)
{
    std::lock_guard<std::mutex> lk(m_);
    rows_.erase(std::remove_if(rows_.begin(), rows_.end(), [&](const Row& r) {
        return r.info.agentName == agent;
    }), rows_.end());
}

void MemoryDfDirectory::setAlive(std::function<bool(const std::string&)> alive)
{
    std::lock_guard<std::mutex> lk(m_);
    alive_ = std::move(alive);
}

// -- PlatformDfDirectory -----------------------------------------------------------------

std::optional<std::vector<ServiceInfo>> PlatformDfDirectory::rows()
{
    const int fd = platform::open_platform_socket(platform::PlatformService::DF);
    if (fd < 0) return std::nullopt;
    const std::string cmd = "SEARCH *\n";
    std::optional<std::vector<ServiceInfo>> out;
    if (::write(fd, cmd.c_str(), cmd.size()) == static_cast<ssize_t>(cmd.size())) {
        const std::string first = platform::readline_fd(fd);
        if (first.compare(0, 3, "OK ") == 0) {
            out.emplace();
            const long count = std::strtol(first.c_str() + 3, nullptr, 10);
            for (long i = 0; i < count; ++i) {
                const std::string line = platform::readline_fd(fd);
                if (line.empty()) { out.reset(); break; }   // connexion coupée
                out->push_back(platform::parseServiceLine(line));
            }
        }
    }
    ::close(fd);
    return out;
}

bool PlatformDfDirectory::put(const ServiceInfo& s, std::int64_t ttl_ms)
{
    // Le processus de l'agent, pour que la ligne parte avec lui.
    int pid = 0;
    std::string slave = "-";
    if (auto info = platform::AMSClient().lookup(s.agentName)) {
        pid = info->pid > 0 ? info->pid : 0;
        if (!info->slave_ip.empty()) slave = info->slave_ip;
    }
    auto tok = [](const std::string& v) { return v.empty() ? std::string("-") : v; };
    const std::string cmd = "REGISTER " + s.agentName
                          + " " + std::to_string(pid)
                          + " " + s.type
                          + " " + s.serviceName
                          + " " + tok(s.language)
                          + " " + tok(s.ontology)
                          + " " + tok(s.interactionProtocol)
                          + " " + tok(s.ownership)
                          + " " + slave
                          + " " + platform::encode_properties(s.properties)
                          + " " + std::to_string(ttl_ms > 0 ? ttl_ms : 0) + "\n";
    const int fd = platform::open_platform_socket(platform::PlatformService::DF);
    if (fd < 0) return false;
    bool ok = false;
    if (::write(fd, cmd.c_str(), cmd.size()) == static_cast<ssize_t>(cmd.size()))
        ok = platform::readline_fd(fd).compare(0, 2, "OK") == 0;
    ::close(fd);
    return ok;
}

bool PlatformDfDirectory::remove(const std::string& agent, const std::string& type, const std::string& name)
{
    return platform::DFClient().deregisterService(agent, type, name);
}

// -- AMS ---------------------------------------------------------------------------------

bool AmsDirectory::canSetState(const platform::AgentInfo& agent, const std::string& state)
{
    if (agent.state == state) return true;
    if (state == "suspended" || state == "waiting") return agent.state == "active";
    if (state == "active") return agent.state == "suspended" || agent.state == "waiting";
    return false;
}

std::optional<std::vector<platform::AgentInfo>> MemoryAmsDirectory::list()
{
    std::lock_guard<std::mutex> lk(m_);
    std::vector<platform::AgentInfo> out;
    for (const auto& a : agents_) out.push_back(a.second);
    return out;
}

bool MemoryAmsDirectory::add(const std::string& name, const std::string& address)
{
    std::lock_guard<std::mutex> lk(m_);
    if (agents_.count(name)) return false;
    platform::AgentInfo info;
    info.name = name;
    info.address = address;
    info.state = "active";
    agents_[name] = std::move(info);
    return true;
}

bool MemoryAmsDirectory::add(Agent& agent, const std::string& address)
{
    const std::string name = agent.getAgentId().getAgentName();
    if (!add(name, address)) return false;
    std::lock_guard<std::mutex> lk(m_);
    bound_[name] = &agent;
    return true;
}

bool MemoryAmsDirectory::remove(const std::string& name)
{
    std::lock_guard<std::mutex> lk(m_);
    bound_.erase(name);
    return agents_.erase(name) != 0;
}

bool MemoryAmsDirectory::canSetState(const platform::AgentInfo& agent, const std::string& state)
{
    if (agent.state == state) return true;
    {
        std::lock_guard<std::mutex> lk(m_);
        if (!bound_.count(agent.name)) return false;
    }
    return AmsDirectory::canSetState(agent, state);
}

bool MemoryAmsDirectory::setState(const platform::AgentInfo& agent, const std::string& state)
{
    if (!canSetState(agent, state)) return false;
    std::lock_guard<std::mutex> lk(m_);
    auto it = agents_.find(agent.name);
    if (it == agents_.end()) return false;
    if (it->second.state == state) return true;
    Agent* a = bound_[agent.name];
    if (state == "suspended")    a->doSuspend();
    else if (state == "waiting") a->doWait();
    else                         a->doWake();
    it->second.state = state;
    return true;
}

std::optional<std::vector<platform::AgentInfo>> PlatformAmsDirectory::list()
{
    // Sans réponse, la liste est vide ; avec, elle compte au moins l'agent ams.
    auto all = platform::AMSClient().list();
    if (all.empty()) return std::nullopt;
    return all;
}

bool PlatformAmsDirectory::add(const std::string& name, const std::string& address)
{
    return platform::AMSClient().tryRegisterAgent(name, -1, address) ==
           platform::AMSClient::RegisterResult::Ok;
}

bool PlatformAmsDirectory::remove(const std::string& name)
{
    return platform::AMSClient().deregisterAgent(name);
}

namespace {

/** Masques SigBlk | SigCgt d'un fichier de la forme de /proc/<pid>/status. */
std::optional<unsigned long long> awaitedSignals(const std::string& status_path)
{
    std::ifstream f(status_path);
    std::string line;
    unsigned long long mask = 0;
    bool known = false;
    while (f && std::getline(f, line)) {
        // "SigBlk:\t0000000000000000", "SigCgt:\t..." : masques en hexadécimal
        if (line.compare(0, 7, "SigBlk:") == 0 || line.compare(0, 7, "SigCgt:") == 0) {
            mask |= std::strtoull(line.c_str() + 7, nullptr, 16);
            known = true;
        }
    }
    if (!known) return std::nullopt;
    return mask;
}

bool inMask(unsigned long long mask, int sig)
{
    return sig >= 1 && sig <= 64 && ((mask >> (sig - 1)) & 1ULL) != 0;
}

} // namespace

bool signalExpected(const std::string& status_path, int sig)
{
    // Fichier illisible ou sans masques : rien ne dit que le processus attend
    // ce signal, il n'est donc pas envoyé.
    const auto mask = awaitedSignals(status_path);
    return mask && inMask(*mask, sig);
}

SignalTarget checkSignalTarget(unsigned long long registered_start, const std::string& stat_path,
                               const std::string& status_path, int sig)
{
    // Le pid seul ne suffit pas : après la mort de l'agent, il peut être
    // repris par un autre processus. La date de démarrage, elle, ne se
    // reprend pas ; sans elle des deux côtés, rien n'est confirmé.
    const unsigned long long now_start = platform::read_process_stat(stat_path).start;
    if (registered_start == 0 || now_start == 0) return SignalTarget::Unverified;
    if (now_start != registered_start)           return SignalTarget::PidReused;
    const auto mask = awaitedSignals(status_path);
    if (!mask) return SignalTarget::Unverified;
    return inMask(*mask, sig) ? SignalTarget::Confirmed : SignalTarget::NotListening;
}

const char* toString(SignalTarget t)
{
    switch (t) {
        case SignalTarget::Confirmed:    return "confirmed";
        case SignalTarget::NotListening: return "not-listening";
        case SignalTarget::PidReused:    return "pid-reused";
        case SignalTarget::Unverified:   break;
    }
    return "pid-unverified";
}

bool isLocalAgent(const platform::AgentInfo& agent)
{
    return agent.slave_ip.empty() ||
           agent.slave_ip == platform::PlatformConfig::instance().slaveIP();
}

std::string slaveControl(const std::string& ip, int port, int pid, const std::string& command)
{
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return "";
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(static_cast<uint16_t>(port));
    struct timeval tv { 3, 0 };
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    std::string reply;
    if (::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) > 0 &&
        ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
        const std::string msg = command + " " + std::to_string(pid) + "\n";
        if (::send(fd, msg.c_str(), msg.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(msg.size()))
            reply = platform::readline_fd(fd);
    }
    ::close(fd);
    return reply;
}

namespace {

/** Le processus local de `agent` peut-il recevoir `sig` ? Voir checkSignalTarget(). */
SignalTarget signalTarget(const platform::AgentInfo& agent, int sig)
{
    const std::string dir = "/proc/" + std::to_string(agent.pid);
    return checkSignalTarget(agent.start, dir + "/stat", dir + "/status", sig);
}


int stateSignal(const std::string& state)
{
    return state == "suspended" ? SIG_AGENT_SUSPEND
         : state == "waiting"   ? SIG_AGENT_WAIT
         : SIG_AGENT_WAKE;
}

const char* signalState(int sig)
{
    return sig == SIG_AGENT_DELETE  ? "deleted"
         : sig == SIG_AGENT_SUSPEND ? "suspended"
         : sig == SIG_AGENT_WAIT    ? "waiting"
         : "active";
}

/**
 * Descripteur du processus `pid` (pidfd_open, Linux 5.3) : il désigne ce
 * processus et lui seul, même si son numéro est repris ensuite. -1 sans
 * pidfd (noyau ancien, appel interdit) ou si le processus n'existe plus ;
 * `*unsupported` dit lequel des deux.
 */
int openProcess(pid_t pid, bool* unsupported)
{
    *unsupported = false;
#ifdef SYS_pidfd_open
    const int fd = static_cast<int>(::syscall(SYS_pidfd_open, pid, 0));
    if (fd < 0 && errno != ESRCH) *unsupported = true;   // ENOSYS, EPERM (bac à sable)...
    return fd;
#else
    *unsupported = true;
    return -1;
#endif
}

/** Envoie `sig` au processus de `fd`, comme sigqueue() avec la valeur 0. */
bool signalProcess(int fd, int sig, bool* unsupported)
{
    *unsupported = false;
#ifdef SYS_pidfd_send_signal
    siginfo_t info;
    std::memset(&info, 0, sizeof(info));
    info.si_signo = sig;
    info.si_code  = SI_QUEUE;
    info.si_pid   = ::getpid();
    info.si_uid   = ::getuid();
    info.si_value.sival_int = 0;
    if (::syscall(SYS_pidfd_send_signal, fd, sig, &info, 0) == 0) return true;
    if (errno == ENOSYS) *unsupported = true;
    return false;
#else
    (void)fd; (void)sig;
    *unsupported = true;
    return false;
#endif
}

} // namespace

SignalOutcome sendAgentSignal(const platform::AgentInfo& agent, int sig)
{
    SignalOutcome out;
    if (agent.pid <= 0) {                            // pas de processus à signaler
        out.target = SignalTarget::NotListening;
        return out;
    }
    // Le processus est d'abord tenu par un descripteur, puis vérifié dans
    // /proc, puis signalé par ce descripteur : si le pid est repris entre la
    // vérification et l'envoi, le signal ne peut plus partir vers un autre
    // processus. Sans pidfd, le signal part par le numéro, comme avant.
    bool no_pidfd = false;
    const int fd = openProcess(agent.pid, &no_pidfd);
    struct Closer { int fd; ~Closer() { if (fd >= 0) ::close(fd); } } closer{fd};

    out.target = signalTarget(agent, sig);
    if (out.withheld()) {
        // Le signal irait peut-être à un autre processus.
        LOG_JSON_WARNING("signal_withheld", {"subject", agent.name}, {"target_pid", agent.pid},
                 {"state", signalState(sig)}, {"reason", toString(out.target)});
        return out;
    }
    // Un processus reconnu qui n'écoute pas ce signal : un signal temps réel
    // le tuerait. C'est ce que demande SIG_AGENT_DELETE, et lui seul.
    if (out.target == SignalTarget::NotListening && sig != SIG_AGENT_DELETE) return out;
    if (fd >= 0) {
        out.sent = signalProcess(fd, sig, &no_pidfd);
        if (!no_pidfd) return out;
    } else if (!no_pidfd) {
        return out;                                  // le processus a disparu entre-temps
    }
    union sigval value;
    value.sival_int = 0;
    out.sent = ::sigqueue(agent.pid, sig, value) == 0;
    return out;
}

void withdrawAgent(const std::string& name, SignalTarget why)
{
    platform::AMSClient().deregisterFailed(name, toString(why));
    platform::DFClient().deregisterAgent(name);
}

bool PlatformAmsDirectory::canSetState(const platform::AgentInfo& agent, const std::string& state)
{
    if (agent.state == state) return true;
    if (agent.pid <= 0) return false;                                // processus inconnu
    // Un processus reconnu qui n'écoute pas ce signal (une file ouverte par un
    // programme qui n'est pas un agent gAgent) : un signal temps réel le tuerait.
    if (isLocalAgent(agent) && signalTarget(agent, stateSignal(state)) == SignalTarget::NotListening)
        return false;
    if (state == "waiting" && !isLocalAgent(agent))
        return false;                                                // pas de commande WAIT à distance
    return AmsDirectory::canSetState(agent, state);
}

bool PlatformAmsDirectory::setState(const platform::AgentInfo& agent, const std::string& state)
{
    if (!canSetState(agent, state)) return false;
    if (agent.state == state) return true;
    const bool here = isLocalAgent(agent);
    platform::AMSClient ams;
    if (here) {
        // Signaux de Agent.hpp, ceux de agentmanager suspend / wake.
        const SignalOutcome out = sendAgentSignal(agent, stateSignal(state));
        // Rien ne confirme que ce pid est encore celui de l'agent : il est
        // seulement retiré des annuaires.
        if (out.withheld()) withdrawAgent(agent.name, out.target);
        if (!out.sent) return false;
    } else {
        int port = 40015;
        for (const auto& [ip, p] : ams.listSlaves())
            if (ip == agent.slave_ip) { port = p; break; }
        // Le serveur de contrôle de l'esclave fait la même vérification.
        if (slaveControl(agent.slave_ip, port, agent.pid,
                         state == "suspended" ? "SUSPEND" : "WAKE").compare(0, 2, "OK") != 0)
            return false;
    }
    // L'agent note lui-même son état en changeant ; comme agentmanager, on
    // le note aussi, pour que la lecture suivante le voie sans attendre.
    return ams.setState(agent.name, state);
}

} // namespace fipa
} // namespace gagent
