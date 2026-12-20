/*
 * TextModel.cpp - Voir include/gagent/llm/TextModel.hpp.
 */

#include <gagent/llm/TextModel.hpp>
#include <gagent/utils/Logger.hpp>

#include <nlohmann/json.hpp>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace gagent {
namespace llm {

using json = nlohmann::json;

namespace {

json toJson(const TextRequest& r)
{
    return {{"label", r.label}, {"system", r.system}, {"prompt", r.prompt},
            {"model", r.model}, {"max_tokens", r.max_tokens}};
}

TextRequest fromJson(const json& j)
{
    TextRequest r;
    r.label      = j.at("label").get<std::string>();
    r.system     = j.value("system", "");
    r.prompt     = j.value("prompt", "");
    r.model      = j.value("model", "");
    r.max_tokens = j.value("max_tokens", 0);
    return r;
}

/**
 * Texte JSON de <j>. Un texte qui n'est pas de l'UTF-8 valide est refusé
 * (LlmError) plutôt que modifié : la cassette ne garde jamais un autre texte
 * que celui de la question ou de la réponse.
 */
std::string dumpOrThrow(const json& j, const std::string& what)
{
    try {
        return j.dump();
    } catch (const json::exception&) {
        throw LlmError(what + " : texte qui n'est pas de l'UTF-8 valide");
    }
}

/**
 * Un write() ; un lecteur parti ne tue pas le processus (SIGPIPE), l'appel
 * rend alors -1 et errno == EPIPE.
 */
ssize_t writeSome(int fd, const char* data, std::size_t size)
{
    sigset_t pipe, old;
    sigemptyset(&pipe);
    sigaddset(&pipe, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe, &old);
    const ssize_t n = ::write(fd, data, size);
    const int err = errno;
    if (n < 0 && err == EPIPE) {   // retirer le SIGPIPE en attente de ce thread
        struct timespec zero{0, 0};
        while (sigtimedwait(&pipe, nullptr, &zero) == SIGPIPE) {}
    }
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    errno = err;
    return n;
}

/** Les descripteurs 0 à 2 sont laissés libres : dup2() du fils ne s'y perd pas. */
bool aboveStdio(int& fd)
{
    if (fd > STDERR_FILENO) return true;
    const int moved = ::fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (moved < 0) return false;
    ::close(fd);
    fd = moved;
    return true;
}

/**
 * Chemin de l'interpréteur : <name> s'il contient un '/', sinon le premier
 * exécutable de ce nom dans <path> (le PATH donné au fils). Vide : introuvable.
 */
std::string resolveProgram(const std::string& name, const std::string& path)
{
    if (name.find('/') != std::string::npos) return name;
    if (name.empty()) return "";
    std::size_t start = 0;
    for (;;) {
        const std::size_t end = path.find(':', start);
        std::string dir = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (dir.empty()) dir = ".";
        const std::string full = dir + "/" + name;
        struct stat st{};
        if (::stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode) && ::access(full.c_str(), X_OK) == 0)
            return full;
        if (end == std::string::npos) return "";
        start = end + 1;
    }
}

} // namespace

// -- PythonModel ---------------------------------------------------------------

PythonModel::PythonModel(PythonModelConfig config) : cfg_(std::move(config))
{
    if (cfg_.provider.empty())
        throw std::invalid_argument("PythonModel : fournisseur manquant");
    // Une clé confiée au script ne doit pas finir dans un journal.
    Logger::hideSecretVariables(cfg_.env);
}

std::string PythonModel::complete(const TextRequest& request)
{
    json in = {{"provider", cfg_.provider}, {"prompt", request.prompt},
               {"system", request.system}};
    const std::string model = request.model.empty() ? cfg_.model : request.model;
    if (!model.empty()) in["model"] = model;
    if (request.max_tokens > 0) in["max_tokens"] = request.max_tokens;
    const std::string payload = dumpOrThrow(in, "LLM : question '" + request.label + "'") + "\n";

    // Tout est préparé avant fork() : dans le fils, seulement dup2 et exec.
    std::map<std::string, std::string> env;
    for (char** e = environ; e && *e; ++e) {
        std::string kv = *e;
        auto eq = kv.find('=');
        if (eq != std::string::npos) env[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
    for (auto& [k, v] : cfg_.env) env[k] = v;
    if (!cfg_.module_dir.empty()) {
        auto& p = env["PYTHONPATH"];
        p = p.empty() ? cfg_.module_dir : cfg_.module_dir + ":" + p;
    }
    // L'interpréteur est cherché dans le PATH donné au fils, pas dans celui du père.
    const auto path = env.find("PATH");
    const std::string python = resolveProgram(
        cfg_.python, path != env.end() ? path->second : "/usr/local/bin:/usr/bin:/bin");
    if (python.empty())
        throw LlmError("LLM : interpréteur '" + cfg_.python + "' introuvable dans le PATH");
    std::vector<std::string> env_s, argv_s{python, "-m", "gagent_py.complete"};
    for (auto& [k, v] : env) env_s.push_back(k + "=" + v);
    std::vector<char*> argv, envp;
    for (auto& a : argv_s) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    for (auto& e : env_s) envp.push_back(const_cast<char*>(e.c_str()));
    envp.push_back(nullptr);

    int to[2], from[2];
    if (::pipe2(to, O_CLOEXEC) < 0) throw LlmError("LLM : pipe impossible");
    if (::pipe2(from, O_CLOEXEC) < 0) {
        ::close(to[0]); ::close(to[1]);
        throw LlmError("LLM : pipe impossible");
    }
    // Entrée ou sortie standard fermée chez le père : un tube a pu prendre le
    // descripteur 0 ou 1, et dup2(fd, fd) ne retirerait pas O_CLOEXEC.
    bool moved = true;
    for (int* fd : {&to[0], &to[1], &from[0], &from[1]}) moved = aboveStdio(*fd) && moved;
    if (!moved) {
        for (int fd : {to[0], to[1], from[0], from[1]}) ::close(fd);
        throw LlmError("LLM : pipe impossible");
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        for (int fd : {to[0], to[1], from[0], from[1]}) ::close(fd);
        throw LlmError("LLM : fork impossible");
    }
    if (pid == 0) {
        ::dup2(to[0], STDIN_FILENO);
        ::dup2(from[1], STDOUT_FILENO);
        ::execve(argv[0], argv.data(), envp.data());
        const char m[] = "[PythonModel] exec de l'interpréteur impossible\n";
        (void)!::write(STDERR_FILENO, m, sizeof(m) - 1);
        ::_exit(127);
    }
    ::close(to[0]);
    ::close(from[1]);

    // Le délai couvre aussi l'envoi de la question : écriture non bloquante,
    // dans la même attente que la lecture de la réponse.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(cfg_.timeout_ms);
    ::fcntl(to[1], F_SETFL, ::fcntl(to[1], F_GETFL) | O_NONBLOCK);
    int wfd = to[1];
    std::size_t sent = 0;
    std::string out;
    bool timed_out = false;
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) { timed_out = true; break; }
        struct pollfd p[2] = {{from[0], POLLIN, 0}, {wfd, POLLOUT, 0}};   // wfd < 0 : ignoré
        const int r = ::poll(p, 2, int(left));
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) break;
        if (r == 0) { timed_out = true; break; }
        if (wfd >= 0 && p[1].revents) {
            const ssize_t n = writeSome(wfd, payload.data() + sent, payload.size() - sent);
            if (n > 0) sent += std::size_t(n);
            const bool retry = n < 0 && (errno == EAGAIN || errno == EINTR);
            if (sent == payload.size() || (n <= 0 && !retry)) {   // un échec se voit à la sortie
                ::close(wfd);
                wfd = -1;
            }
        }
        if (!p[0].revents) continue;
        char buf[4096];
        const ssize_t n = ::read(from[0], buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        out.append(buf, std::size_t(n));
    }
    if (wfd >= 0) ::close(wfd);
    ::close(from[0]);
    if (timed_out) ::kill(pid, SIGKILL);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

    if (timed_out) {
        LOG_JSON_WARNING("llm_call_timeout", {"label", request.label}, {"provider", cfg_.provider});
        throw LlmError("LLM : pas de réponse en " + std::to_string(cfg_.timeout_ms) + " ms");
    }
    json res = json::parse(out, nullptr, false);
    // Un objet dont "error" ou, à défaut, "text" est un texte ; rien d'autre.
    const bool error = res.is_object() && res.contains("error");
    const char* key = error ? "error" : "text";
    if (!res.is_object() || !res.contains(key) || !res[key].is_string())
        throw LlmError("LLM : réponse illisible de gagent_py.complete (code " +
                       std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1) + ")");
    if (error) throw LlmError("LLM : " + res[key].get<std::string>());
    return res[key].get<std::string>();
}

// -- Cassette ----------------------------------------------------------------------

Cassette::Cassette(std::string path, Mode mode, std::shared_ptr<TextModel> live)
    : path_(std::move(path)), mode_(mode), live_(std::move(live))
{
    if (mode_ != Mode::Replay && !live_)
        throw std::invalid_argument("Cassette : un vrai LLM est nécessaire pour enregistrer");
    if (mode_ == Mode::Record) {
        std::ofstream truncate(path_, std::ios::trunc);
        if (!truncate) throw LlmError("cassette : écriture impossible de " + path_);
        return;
    }
    std::ifstream in(path_);
    if (mode_ == Mode::Auto) {
        // Vérifié tout de suite : sinon chaque appel paierait le LLM, puis
        // perdrait sa réponse. Un fichier absent est créé, vide.
        const bool exists = ::access(path_.c_str(), F_OK) == 0;
        std::ofstream out(path_, std::ios::app);
        if (!out) throw LlmError("cassette : écriture impossible de " + path_);
        if (!in) {
            if (exists) throw LlmError("cassette : lecture impossible de " + path_);
            return;   // première fois
        }
    }
    if (!in) throw LlmError("cassette : lecture impossible de " + path_);
    std::string line;
    for (std::size_t n = 1; std::getline(in, line); ++n) {
        if (line.empty()) continue;
        try {
            const json j = json::parse(line);
            Entry e{fromJson(j.at("request")), j.at("text").get<std::string>()};
            tape_[e.request.label].push_back(std::move(e));
        } catch (const json::exception& e) {
            throw LlmError("cassette : " + path_ + ":" + std::to_string(n) + " illisible (" +
                           e.what() + ")");
        }
    }
}

std::string Cassette::complete(const TextRequest& request)
{
    if (request.label.empty())
        throw std::invalid_argument("Cassette : un appel sans étiquette ne peut être rejoué");
    if (mode_ != Mode::Record) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = tape_.find(request.label);
        if (it != tape_.end() && !it->second.empty()) {
            // Comparée avant d'être retirée : une question refusée ne consomme rien.
            if (!(it->second.front().request == request))
                throw LlmError("cassette : la question '" + request.label +
                               "' a changé depuis l'enregistrement");
            Entry e = std::move(it->second.front());
            it->second.pop_front();
            LOG_JSON("llm_replay", {"label", request.label});
            return e.text;
        }
        if (mode_ == Mode::Replay) {
            LOG_JSON_WARNING("llm_replay_miss", {"label", request.label});
            throw LlmError("cassette : aucune réponse enregistrée pour '" + request.label + "'");
        }
    }
    // Avant l'appel : une question qui ne pourrait pas être enregistrée n'est pas payée.
    dumpOrThrow(toJson(request), "cassette : question '" + request.label + "'");
    std::string text = live_->complete(request);   // hors verrou : peut durer
    std::lock_guard<std::mutex> lk(m_);
    append({request, text});
    return text;
}

std::size_t Cassette::remaining(const std::string& label) const
{
    std::lock_guard<std::mutex> lk(m_);
    auto it = tape_.find(label);
    return it == tape_.end() ? 0 : it->second.size();
}

void Cassette::append(const Entry& e)
{
    const std::string line = dumpOrThrow(json{{"request", toJson(e.request)}, {"text", e.text}},
                                         "cassette : réponse à '" + e.request.label + "'");
    std::ofstream out(path_, std::ios::app);
    out << line << "\n";
    if (!out.flush()) throw LlmError("cassette : écriture impossible de " + path_);
}

} // namespace llm
} // namespace gagent
