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

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <charconv>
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

// Objets JSON dont les noms gardent leur ordre d'écriture.
using ojson = nlohmann::ordered_json;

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

/**
 * Ajoute `s` à `out` en chaîne JSON, guillemets compris. Un octet qui n'est
 * pas de l'UTF-8 est remplacé par U+FFFD : la ligne reste lisible par tout
 * lecteur JSON.
 */
void appendQuoted(std::string& out, const std::string& s)
{
    out += ojson(s).dump(-1, ' ', false, ojson::error_handler_t::replace);
}

/**
 * `text` où chaque passage égal à l'un des `secrets` est remplacé par "***".
 * Les passages sont d'abord tous repérés, puis remplacés : un secret contenu
 * dans un autre, ou qui en chevauche un autre, ne laisse rien dépasser.
 */
std::string hidden(const std::string& text, const std::vector<std::string>& secrets)
{
    std::vector<bool> mark;
    for (const auto& s : secrets) {
        if (s.empty()) continue;
        for (std::size_t at = text.find(s); at != std::string::npos; at = text.find(s, at + 1)) {
            if (mark.empty()) mark.assign(text.size(), false);
            std::fill(mark.begin() + static_cast<std::ptrdiff_t>(at),
                      mark.begin() + static_cast<std::ptrdiff_t>(at + s.size()), true);
        }
    }
    if (mark.empty()) return text;
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (!mark[i]) { out += text[i]; continue; }
        if (i == 0 || !mark[i - 1]) out += "***";
    }
    return out;
}

/** Les textes d'une valeur JSON (valeurs et noms), secrets cachés ; nombres et booléens intacts. */
ojson hiddenJson(const ojson& j, const std::vector<std::string>& secrets)
{
    if (j.is_string()) return hidden(j.get<std::string>(), secrets);
    if (j.is_array()) {
        ojson out = ojson::array();
        for (const auto& e : j) out.push_back(hiddenJson(e, secrets));
        return out;
    }
    if (j.is_object()) {
        ojson out = ojson::object();
        for (auto it = j.begin(); it != j.end(); ++it)
            out[hidden(it.key(), secrets)] = hiddenJson(it.value(), secrets);
        return out;
    }
    return j;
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
    // std::to_chars : le plus court texte qui se relit en ce nombre, avec un
    // point quelle que soit la locale du programme (printf écrirait "1,5").
    char buf[32];
    const auto r = std::to_chars(buf, buf + sizeof(buf), v);
    return std::string(buf, r.ptr);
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

    std::string masked(const std::string& text) const {
        return secrets.empty() ? text : hidden(text, secrets);
    }

    /**
     * Écrit `value` dans <dir>/blobs/<hash> ; vide si l'écriture échoue. Le
     * contenu est écrit sous un nom provisoire, puis renommé : un fichier
     * blobs/<hash> est toujours entier, même si le processus s'arrête au
     * milieu de l'écriture.
     */
    std::string writeBlob(const std::string& value) const {
        const std::string hash = contentHash(value);
        std::error_code ec;
        std::filesystem::create_directories(dir + "/blobs", ec);
        const std::string path = dir + "/blobs/" + hash;
        struct stat st;
        if (::stat(path.c_str(), &st) == 0) return hash;      // déjà écrit
        const std::string tmp = dir + "/blobs/." + hash + "." + std::to_string(::getpid()) + ".tmp";
        int b = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (b < 0) return {};
        const bool ok = writeAll(b, value.data(), value.size());
        ::close(b);
        if (!ok || ::rename(tmp.c_str(), path.c_str()) != 0) { ::unlink(tmp.c_str()); return {}; }
        return hash;
    }

    /** Les noms déjà écrits dans une ligne ; les `context` premiers sont ceux du contexte. */
    struct Names {
        std::vector<std::string> used;
        std::size_t              context = 0;
    };

    /**
     * Le nom sous lequel écrire le champ `key` : précédé d'un tiret bas s'il
     * est celui d'un champ de l'enveloppe ou du contexte, puis suivi d'un
     * numéro ("_2", "_3"...) s'il est déjà dans la ligne. Une ligne n'a
     * jamais deux fois le même nom.
     */
    static std::string claim(Names& names, const std::string& key) {
        auto& used = names.used;
        const auto context_end = used.begin() + static_cast<std::ptrdiff_t>(names.context);
        const bool in_context  = used.size() > names.context
                              && std::find(used.begin(), context_end, key) != context_end;
        const std::string base = reservedKey(key.c_str()) || in_context ? "_" + key : key;
        std::string name = base;
        for (int n = 2; std::find(used.begin(), used.end(), name) != used.end(); ++n)
            name = base + "_" + std::to_string(n);
        used.push_back(name);
        return name;
    }

    static void appendKey(std::string& line, Names& used, const std::string& key) {
        line += ',';
        appendQuoted(line, claim(used, key));
        line += ':';
    }

    void appendField(std::string& line, Names& used, const LogField& f) const {
        if (f.skipped()) return;

        if (f.isJson()) {
            // JSON donné tel quel : relu, pour ne cacher les secrets que dans
            // ses textes et ne jamais écrire une ligne illisible.
            appendKey(line, used, f.key());
            if (f.value().empty()) { line += "null"; return; }
            ojson j = ojson::parse(f.value(), nullptr, false);
            if (j.is_discarded()) appendQuoted(line, masked(f.value()));   // pas du JSON : un texte
            else line += (secrets.empty() ? j : hiddenJson(j, secrets))
                             .dump(-1, ' ', false, ojson::error_handler_t::replace);
            return;
        }
        if (f.isRaw()) {                    // nombre ou booléen : jamais masqué
            appendKey(line, used, f.key());
            line += f.value();
            return;
        }

        const std::string value = secrets.empty() ? std::string() : masked(f.value());
        const std::string& v    = secrets.empty() ? f.value() : value;
        if (!sink && !dir.empty() && v.size() > Logger::BLOB_THRESHOLD) {
            const std::string hash = writeBlob(v);
            if (!hash.empty()) {
                appendKey(line, used, std::string(f.key()) + "_blob");
                appendQuoted(line, hash);
                appendKey(line, used, std::string(f.key()) + "_size");
                line += std::to_string(v.size());
                return;
            }
        }
        appendKey(line, used, f.key());
        appendQuoted(line, v);
    }

    /** Vrai si setContext() a lui-même posé "run" : il l'emporte sur GAGENT_RUN. */
    bool contextSetsRun() const {
        for (const auto& c : context)
            if (std::strcmp(c.key(), "run") == 0) return true;
        return false;
    }
};

// 0 tant que l'environnement n'a pas été lu : le premier LOG_JSON construit
// le journal, qui lit GAGENT_LOG_DIR et GAGENT_LOG à ce moment-là - un
// setenv() au début de main() est donc pris en compte.
std::atomic<int> Logger::json_state_{0};

bool Logger::resolveJsonState()
{
    getInstance();
    return json_state_.load(std::memory_order_relaxed) == 2;
}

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
    json_state_ = json_->active() ? 2 : 1;

    g_fork_mutex = &mutex_;
    pthread_atfork(forkPrepare, forkRelease, forkRelease);
}

Logger::~Logger()
{
    close();
    g_fork_mutex = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    json_->sink  = nullptr;
    json_state_ = 1;
}

void Logger::close()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (log_file_.is_open()) log_file_.close();
    json_->closeFd();
    json_->file.clear();
    json_->dir.clear();
    json_state_ = json_->active() ? 2 : 1;
}

void Logger::setJsonSink(std::ostream* sink)
{
    std::lock_guard<std::mutex> lock(mutex_);
    json_->sink = sink;
    if (sink) json_->seq = 0;
    json_state_ = json_->active() ? 2 : 1;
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
    json_state_ = 2;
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
    json_state_ = 2;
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

bool Logger::isSecretName(const std::string& name)
{
    std::string upper;
    for (unsigned char c : name) upper += static_cast<char>(std::toupper(c));
    for (const char* word : {"KEY", "TOKEN", "SECRET", "PASSWORD"})
        if (upper.find(word) != std::string::npos) return true;
    return false;
}

void Logger::hideSecretVariables(const std::map<std::string, std::string>& variables)
{
    for (const auto& [name, value] : variables)
        if (isSecretName(name)) hideSecret(value);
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
        formatted = json_->masked(formatted);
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

    // Les noms déjà dans la ligne : aucun n'est écrit deux fois.
    Json::Names used;
    used.used.reserve(fields.size() + J.context.size() + 1);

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
    if (!J.agent.empty()) {             // celui qui écrit : l'agent du processus
        line += ",\"agent\":";
        appendQuoted(line, J.masked(J.agent));
    }
    if (!virt) { line += ",\"pid\":"; line += std::to_string(pid); }
    line += ",\"level\":\"";
    line += levelName(level);
    line += "\",\"event\":";
    appendQuoted(line, event);

    if (!J.run.empty() && !J.contextSetsRun())
        J.appendField(line, used, LogField("run", J.run));
    for (const auto& c : J.context) J.appendField(line, used, c);
    used.context = used.used.size();
    for (const auto& f : fields)    J.appendField(line, used, f);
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
