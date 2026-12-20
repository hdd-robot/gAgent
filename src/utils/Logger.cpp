/**
 * @file Logger.cpp
 * @brief Journal texte et journal JSON Lines de gAgent
 *
 * Le journal JSON écrit chaque ligne d'un seul write(2) sur un fichier
 * ouvert en ajout (O_APPEND) : rien ne reste en mémoire si le processus
 * s'arrête brutalement, et les lignes de plusieurs processus qui partagent
 * un fichier (GAGENT_LOG) ne se mélangent pas.
 */

#include <gagent/utils/Logger.hpp>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace gagent {

namespace {

const char* levelName(LogLevel level)
{
    switch (level) {
        case LogLevel::DEBUG:    return "debug";
        case LogLevel::INFO:     return "info";
        case LogLevel::WARNING:  return "warning";
        case LogLevel::ERROR:    return "error";
        case LogLevel::CRITICAL: return "critical";
    }
    return "info";
}

const char* levelTag(LogLevel level)
{
    switch (level) {
        case LogLevel::DEBUG:    return "DEBUG";
        case LogLevel::INFO:     return "INFO ";
        case LogLevel::WARNING:  return "WARN ";
        case LogLevel::ERROR:    return "ERROR";
        case LogLevel::CRITICAL: return "CRIT ";
    }
    return "?????";
}

std::string localTimestamp()
{
    auto now  = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);
    auto ms   = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now.time_since_epoch()) % 1000;
    std::tm tm{};
    localtime_r(&time, &tm);
    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%d %H:%M:%S")
        << "." << std::setfill('0') << std::setw(3) << ms.count();
    return oss.str();
}

/** Ajoute `s` à `out`, protégé pour une chaîne JSON. */
void appendEscaped(std::string& out, const std::string& s)
{
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
}

std::string escaped(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + 2);
    appendEscaped(out, s);
    return out;
}

/** Remplace chaque occurrence de `what` dans `text` par "***". */
void replaceAll(std::string& text, const std::string& what)
{
    if (what.empty()) return;
    for (std::size_t at = text.find(what); at != std::string::npos;
         at = text.find(what, at + 3))
        text.replace(at, what.size(), "***");
}

/** FNV-1a 64 bits, en hexadécimal : nom d'un contenu écrit à part. */
std::string contentHash(const std::string& s)
{
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    char buf[17];
    snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

bool writeAll(int fd, const char* data, std::size_t size)
{
    while (size > 0) {
        ssize_t n = ::write(fd, data, size);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

int openAppend(const std::string& path)
{
    return ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
}

/** Nom utilisable comme nom de fichier. */
std::string fileSafe(const std::string& name)
{
    std::string out;
    for (unsigned char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                        c == '.' || c == '@' || c >= 0x80;
        out += ok ? static_cast<char>(c) : '_';
    }
    if (out.empty() || out == "." || out == "..") out = "_";
    return out;
}

std::string programName()
{
#ifdef __GLIBC__
    if (program_invocation_short_name && program_invocation_short_name[0])
        return program_invocation_short_name;
#endif
    return "process";
}

bool reservedKey(const char* key)
{
    static const char* const names[] = {"schema", "ts", "vt_us", "mono_us", "seq",
                                        "agent", "pid", "level", "event"};
    for (const char* n : names)
        if (std::strcmp(key, n) == 0) return true;
    return false;
}

} // namespace

/* ------------------------------------------------------------------ */
/* LogField                                                             */
/* ------------------------------------------------------------------ */

std::string LogField::number(double v)
{
    if (!std::isfinite(v)) return "null";
    char buf[32];
    for (int precision : {15, 17}) {
        snprintf(buf, sizeof(buf), "%.*g", precision, v);
        if (std::strtod(buf, nullptr) == v) break;
    }
    return buf;
}

/* ------------------------------------------------------------------ */
/* État du journal JSON                                                 */
/* ------------------------------------------------------------------ */

struct Logger::Json {
    std::ostream* sink = nullptr;   // prioritaire sur le fichier
    std::string   file;             // GAGENT_LOG : un fichier pour tous
    std::string   dir;              // GAGENT_LOG_DIR : un fichier par processus
    int           fd       = -1;
    pid_t         fd_pid   = 0;     // processus qui a ouvert fd (mode dossier)
    std::string   fd_path;          // chemin du fichier ouvert (mode dossier)
    pid_t         pid      = 0;     // processus auquel appartient seq
    std::uint64_t seq      = 0;
    std::string   agent;            // agent de ce processus
    std::string   run;              // GAGENT_RUN : champ "run" de toutes les lignes
    std::vector<LogField>    context;
    std::vector<std::string> secrets;

    bool active() const { return sink || !file.empty() || !dir.empty(); }

    /** Après fork(), le fils a son propre compteur et pas encore d'agent. */
    void adopt(pid_t p) {
        if (p == pid) return;
        pid = p;
        seq = 0;
        agent.clear();
    }

    void closeFd() {
        if (fd >= 0) ::close(fd);
        fd = -1;
        fd_pid = 0;
        fd_path.clear();
    }

    std::string dirPath(pid_t p) const {
        const std::string base = agent.empty() ? programName() : agent;
        return dir + "/" + fileSafe(base) + "-" + std::to_string(p) + ".jsonl";
    }

    /** Le descripteur où écrire, ouvert au besoin ; -1 si impossible. */
    int target(pid_t p) {
        if (!dir.empty()) {
            if (fd >= 0 && fd_pid == p) return fd;
            closeFd();   // hérité du parent : ce processus a son propre fichier
            fd_path = dirPath(p);
            fd      = openAppend(fd_path);
            fd_pid  = p;
            return fd;
        }
        return fd;       // mode fichier : ouvert une fois, partagé après fork()
    }

    /** L'agent du processus vient d'être connu : son fichier porte son nom. */
    void renameForAgent(pid_t p) {
        if (dir.empty() || fd < 0 || fd_pid != p) return;
        const std::string wanted = dirPath(p);
        if (wanted == fd_path) return;
        struct stat st;
        if (::stat(wanted.c_str(), &st) != 0 && ::rename(fd_path.c_str(), wanted.c_str()) == 0) {
            fd_path = wanted;   // même fichier, nouveau nom : fd reste valable
            return;
        }
        closeFd();              // le nom existe déjà : la suite s'y ajoute
    }

    std::string masked(std::string text, bool json_text) const {
        for (const auto& s : secrets) {
            replaceAll(text, s);
            if (json_text) replaceAll(text, escaped(s));
        }
        return text;
    }

    /** Écrit `value` dans <dir>/blobs/<hash> ; vide si l'écriture échoue. */
    std::string writeBlob(const std::string& value) const {
        const std::string hash = contentHash(value);
        std::error_code ec;
        std::filesystem::create_directories(dir + "/blobs", ec);
        const std::string path = dir + "/blobs/" + hash;
        int b = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (b < 0) return errno == EEXIST ? hash : std::string();
        const bool ok = writeAll(b, value.data(), value.size());
        ::close(b);
        if (!ok) { ::unlink(path.c_str()); return {}; }
        return hash;
    }

    void appendField(std::string& line, const LogField& f, const char* prefix) const {
        if (f.skipped()) return;
        const bool        hide  = !secrets.empty();
        const std::string value = hide ? masked(f.value(), f.isRaw()) : std::string();
        const std::string& v    = hide ? value : f.value();

        if (!f.isRaw() && !sink && !dir.empty() && v.size() > Logger::BLOB_THRESHOLD) {
            const std::string hash = writeBlob(v);
            if (!hash.empty()) {
                line += ",\""; line += prefix; line += f.key(); line += "_blob\":\"";
                line += hash;
                line += "\",\""; line += prefix; line += f.key(); line += "_size\":";
                line += std::to_string(v.size());
                return;
            }
        }
        line += ",\""; line += prefix; line += f.key(); line += "\":";
        if (f.isRaw()) {
            line += v.empty() ? "null" : v;
        } else {
            line += '"';
            appendEscaped(line, v);
            line += '"';
        }
    }

    bool contextKey(const char* key) const {
        for (const auto& c : context)
            if (std::strcmp(c.key(), key) == 0) return true;
        return !run.empty() && std::strcmp(key, "run") == 0;
    }

    /** Vrai si setContext() a lui-même posé "run" : il l'emporte sur GAGENT_RUN. */
    bool contextSetsRun() const {
        for (const auto& c : context)
            if (std::strcmp(c.key(), "run") == 0) return true;
        return false;
    }
};

std::atomic<bool> Logger::json_active_{[] {
    // Lu au chargement : LOG_JSON sait s'il doit calculer ses champs avant
    // même que le journal soit construit.
    const char* d = std::getenv("GAGENT_LOG_DIR");
    const char* f = std::getenv("GAGENT_LOG");
    return (d && d[0] != '\0') || (f && f[0] != '\0');
}()};

/* ------------------------------------------------------------------ */
/* Construction, fork()                                                 */
/* ------------------------------------------------------------------ */

namespace {

// fork() dans un programme à plusieurs fils : le verrou du journal ne doit
// pas rester pris, dans le fils, par un fil qui n'y existe plus.
std::mutex* g_fork_mutex = nullptr;
void forkPrepare() { if (g_fork_mutex) g_fork_mutex->lock(); }
void forkRelease() { if (g_fork_mutex) g_fork_mutex->unlock(); }

} // namespace

Logger& Logger::getInstance()
{
    static Logger instance;
    return instance;
}

Logger::Logger() : min_level_(LogLevel::INFO), json_(new Json)
{
    const char* dir  = std::getenv("GAGENT_LOG_DIR");
    const char* path = std::getenv("GAGENT_LOG");
    if (dir && dir[0] != '\0') {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (std::filesystem::is_directory(dir, ec)) json_->dir = dir;
    } else if (path && path[0] != '\0') {
        json_->fd = openAppend(path);
        if (json_->fd >= 0) json_->file = path;
    }
    if (const char* run = std::getenv("GAGENT_RUN")) json_->run = run;
    json_->pid = ::getpid();
    json_active_ = json_->active();

    g_fork_mutex = &mutex_;
    pthread_atfork(forkPrepare, forkRelease, forkRelease);
}

Logger::~Logger()
{
    close();
    g_fork_mutex = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    json_->sink  = nullptr;
    json_active_ = false;
}

void Logger::close()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (log_file_.is_open()) log_file_.close();
    json_->closeFd();
    json_->file.clear();
    json_->dir.clear();
    json_active_ = json_->active();
}

void Logger::setJsonSink(std::ostream* sink)
{
    std::lock_guard<std::mutex> lock(mutex_);
    json_->sink = sink;
    if (sink) json_->seq = 0;
    json_active_ = json_->active();
}

bool Logger::setJsonFile(const std::string& path)
{
    std::lock_guard<std::mutex> lock(mutex_);
    int fd = openAppend(path);
    if (fd < 0) return false;
    json_->closeFd();
    json_->dir.clear();
    json_->fd    = fd;
    json_->file  = path;
    json_active_ = true;
    return true;
}

bool Logger::setJsonDir(const std::string& dir)
{
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (!std::filesystem::is_directory(dir, ec)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    json_->closeFd();
    json_->file.clear();
    json_->dir   = dir;
    json_active_ = true;
    return true;
}

void Logger::setAgent(const std::string& name)
{
    Logger& L = getInstance();
    std::lock_guard<std::mutex> lock(L.mutex_);
    L.json_->adopt(::getpid());
    L.json_->agent = name;
    L.json_->renameForAgent(::getpid());
}

void Logger::setContext(std::initializer_list<LogField> fields)
{
    Logger& L = getInstance();
    std::lock_guard<std::mutex> lock(L.mutex_);
    L.json_->context.assign(fields.begin(), fields.end());
}

void Logger::hideSecret(const std::string& value)
{
    if (value.empty()) return;
    Logger& L = getInstance();
    std::lock_guard<std::mutex> lock(L.mutex_);
    for (const auto& s : L.json_->secrets)
        if (s == value) return;
    L.json_->secrets.push_back(value);
}

void Logger::clearSecrets()
{
    Logger& L = getInstance();
    std::lock_guard<std::mutex> lock(L.mutex_);
    L.json_->secrets.clear();
}

/* ------------------------------------------------------------------ */
/* Journal texte                                                        */
/* ------------------------------------------------------------------ */

void Logger::log(LogLevel level, const std::string& message, const std::string& source)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (level < min_level_) return;

        std::ostringstream oss;
        auto& clock = time::currentClock();
        oss << (clock.isVirtual() ? clock.timestamp() : localTimestamp()) << " "
            << "[" << levelTag(level) << "] ";
        if (!source.empty()) oss << "[" << source << "] ";
        oss << message << std::endl;

        std::string formatted = oss.str();
        if (!json_->secrets.empty()) formatted = json_->masked(std::move(formatted), false);
        std::cout << formatted;

        if (log_file_.is_open()) {
            log_file_ << formatted;
            log_file_.flush();
        }
    }
    // Un avertissement ou une erreur se retrouve aussi dans le journal JSON.
    if (level >= LogLevel::WARNING && jsonActive())
        logJson(level, "log", {{"source", source}, {"message", message}});
}

/* ------------------------------------------------------------------ */
/* Journal JSON                                                         */
/* ------------------------------------------------------------------ */

void Logger::logJson(LogLevel level, const std::string& event,
                     std::initializer_list<LogField> fields)
{
    if (!jsonActive()) return;

    // L'horloge est celle de l'appelant (propre à son fil) : lue avant le verrou.
    auto&              clock   = time::currentClock();
    const bool         virt    = clock.isVirtual();
    const std::string  ts      = clock.timestamp();
    const long long    vt_us   = virt ? time::toMicros(clock.now()) : 0;
    const long long    mono_us = virt ? 0 :
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

    std::lock_guard<std::mutex> lock(mutex_);
    Json& J = *json_;
    if (!J.active()) return;

    const pid_t pid = ::getpid();
    J.adopt(pid);

    // L'agent de la ligne : celui que l'événement nomme, sinon celui du processus.
    const std::string* agent = J.agent.empty() ? nullptr : &J.agent;
    for (const auto& f : fields)
        if (std::strcmp(f.key(), "agent") == 0 && !f.isRaw()) {
            agent = f.value().empty() ? agent : &f.value();
            break;
        }

    std::string line;
    line.reserve(256);
    line += "{\"schema\":";
    line += std::to_string(JSON_SCHEMA);
    line += ",\"ts\":\"";
    line += ts;
    line += '"';
    if (virt) { line += ",\"vt_us\":";   line += std::to_string(vt_us); }
    else      { line += ",\"mono_us\":"; line += std::to_string(mono_us); }
    line += ",\"seq\":";
    line += std::to_string(J.seq++);
    if (agent) {
        line += ",\"agent\":\"";
        appendEscaped(line, J.secrets.empty() ? *agent : J.masked(*agent, false));
        line += '"';
    }
    if (!virt) { line += ",\"pid\":"; line += std::to_string(pid); }
    line += ",\"level\":\"";
    line += levelName(level);
    line += "\",\"event\":\"";
    appendEscaped(line, event);
    line += '"';

    if (!J.run.empty() && !J.contextSetsRun())
        J.appendField(line, LogField("run", J.run), "");
    for (const auto& c : J.context)
        J.appendField(line, c, reservedKey(c.key()) ? "_" : "");

    bool agent_taken = false;
    for (const auto& f : fields) {
        if (!agent_taken && std::strcmp(f.key(), "agent") == 0 && !f.isRaw()) {
            agent_taken = true;   // déjà dans l'enveloppe
            continue;
        }
        const bool clash = reservedKey(f.key()) || J.contextKey(f.key());
        J.appendField(line, f, clash ? "_" : "");
    }
    line += "}\n";

    if (J.sink) {
        *J.sink << line;
        J.sink->flush();
        return;
    }
    const int fd = J.target(pid);
    if (fd >= 0) writeAll(fd, line.data(), line.size());
}

} // namespace gagent
