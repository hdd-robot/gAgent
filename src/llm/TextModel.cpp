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

/** Écrit tout <data> ; un lecteur parti ne tue pas le processus (SIGPIPE). */
bool writeAll(int fd, const std::string& data)
{
    sigset_t pipe, old;
    sigemptyset(&pipe);
    sigaddset(&pipe, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe, &old);
    std::size_t done = 0;
    bool ok = true;
    while (done < data.size()) {
        ssize_t n = ::write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = false; break; }
        done += std::size_t(n);
    }
    if (!ok && errno == EPIPE) {   // retirer le SIGPIPE en attente de ce thread
        struct timespec zero{0, 0};
        while (sigtimedwait(&pipe, nullptr, &zero) == SIGPIPE) {}
    }
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    return ok;
}

} // namespace

// -- PythonModel ---------------------------------------------------------------

PythonModel::PythonModel(PythonModelConfig config) : cfg_(std::move(config))
{
    if (cfg_.provider.empty())
        throw std::invalid_argument("PythonModel : fournisseur manquant");
}

std::string PythonModel::complete(const TextRequest& request)
{
    json in = {{"provider", cfg_.provider}, {"prompt", request.prompt},
               {"system", request.system}};
    const std::string model = request.model.empty() ? cfg_.model : request.model;
    if (!model.empty()) in["model"] = model;
    if (request.max_tokens > 0) in["max_tokens"] = request.max_tokens;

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
    std::vector<std::string> env_s, argv_s{cfg_.python, "-m", "gagent_py.complete"};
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
    const pid_t pid = ::fork();
    if (pid < 0) {
        for (int fd : {to[0], to[1], from[0], from[1]}) ::close(fd);
        throw LlmError("LLM : fork impossible");
    }
    if (pid == 0) {
        ::dup2(to[0], STDIN_FILENO);
        ::dup2(from[1], STDOUT_FILENO);
        ::execvpe(argv[0], argv.data(), envp.data());
        const char m[] = "[PythonModel] exec de l'interpréteur impossible\n";
        (void)!::write(STDERR_FILENO, m, sizeof(m) - 1);
        ::_exit(127);
    }
    ::close(to[0]);
    ::close(from[1]);
    writeAll(to[1], in.dump() + "\n");   // un échec se voit à la sortie
    ::close(to[1]);

    std::string out;
    bool timed_out = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(cfg_.timeout_ms);
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) { timed_out = true; break; }
        struct pollfd p{from[0], POLLIN, 0};
        const int r = ::poll(&p, 1, int(left));
        if (r < 0 && errno == EINTR) continue;
        if (r == 0) { timed_out = true; break; }
        char buf[4096];
        const ssize_t n = ::read(from[0], buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        out.append(buf, std::size_t(n));
    }
    ::close(from[0]);
    if (timed_out) ::kill(pid, SIGKILL);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

    if (timed_out) {
        LOG_JSON("llm_call_timeout", {"label", request.label}, {"provider", cfg_.provider});
        throw LlmError("LLM : pas de réponse en " + std::to_string(cfg_.timeout_ms) + " ms");
    }
    json res = json::parse(out, nullptr, false);
    if (res.is_discarded() || !res.is_object())
        throw LlmError("LLM : réponse illisible de gagent_py.complete (code " +
                       std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1) + ")");
    if (res.contains("error")) throw LlmError("LLM : " + res["error"].get<std::string>());
    return res.value("text", "");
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
    if (!in) {
        if (mode_ == Mode::Replay) throw LlmError("cassette : lecture impossible de " + path_);
        return;   // Auto : première fois
    }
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
            Entry e = std::move(it->second.front());
            it->second.pop_front();
            if (!(e.request == request))
                throw LlmError("cassette : la question '" + request.label +
                               "' a changé depuis l'enregistrement");
            LOG_JSON("llm_replay", {"label", request.label});
            return e.text;
        }
        if (mode_ == Mode::Replay) {
            LOG_JSON("llm_replay_miss", {"label", request.label});
            throw LlmError("cassette : aucune réponse enregistrée pour '" + request.label + "'");
        }
    }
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
    std::ofstream out(path_, std::ios::app);
    out << json{{"request", toJson(e.request)}, {"text", e.text}}.dump() << "\n";
    if (!out.flush()) throw LlmError("cassette : écriture impossible de " + path_);
}

} // namespace llm
} // namespace gagent
