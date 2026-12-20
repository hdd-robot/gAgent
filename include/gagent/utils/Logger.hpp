/**
 * @file Logger.hpp
 * @brief Centralized logging system for gAgent platform
 *
 * Two output modes (independent, both can be active simultaneously):
 *
 *   1. Text log  - human-readable, controlled by setLogFile() / LOG_* macros
 *   2. JSON Lines - structured, one JSON object per line, activated by
 *        GAGENT_LOG_DIR=<dir>  one file per process, <dir>/<agent>-<pid>.jsonl
 *        GAGENT_LOG=<file>     one file shared by every process
 *      (GAGENT_LOG_DIR wins when both are set)
 *
 * Every JSON line starts with the same envelope, always in this order:
 *
 *   {"schema":1,"ts":"2026-03-24T10:00:00.123Z","mono_us":81234567,"seq":12,
 *    "agent":"alice","pid":4242,"level":"info","event":"acl_send", ...}
 *
 *   schema   format number of the line (1)
 *   ts       time of gagent::time::currentClock(), ISO 8601, millisecond
 *   vt_us    virtual microseconds - only under a VirtualClock (simulation)
 *   mono_us  monotonic clock, microseconds - not under a VirtualClock
 *   seq      line counter of the process (restarts when a sink is installed)
 *   agent    agent the line is about: the event's "agent" field, else the
 *            agent of the process (setAgent()) - absent when unknown
 *   pid      process id - not under a VirtualClock
 *   level    debug | info | warning | error | critical
 *   event    event name
 *
 * then the context fields ("run" from the GAGENT_RUN variable, then
 * setContext()), then the fields of the event in call order. Under a VirtualClock the line holds nothing that depends on
 * the machine or the run: same seed, same bytes.
 *
 * The list of events and their fields: doc/en/pages/log_events.rst.
 */

#ifndef GAGENT_LOGGER_HPP_
#define GAGENT_LOGGER_HPP_

#include <iostream>
#include <fstream>
#include <sstream>
#include <mutex>
#include <memory>
#include <chrono>
#include <iomanip>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <atomic>
#include <type_traits>
#include <utility>
#include <string>
#include <vector>

#include <gagent/time/Clock.hpp>

namespace gagent {

/**
 * @brief Log levels for severity classification
 */
enum class LogLevel {
    DEBUG,    ///< Debug information
    INFO,     ///< Informational messages
    WARNING,  ///< Warning messages
    ERROR,    ///< Error messages
    CRITICAL  ///< Critical errors
};

/**
 * @brief One field of a JSON line: a name and a value.
 *
 * Built from a brace pair, the value decides how it is written:
 *
 *   {"to", "bob"}           text     "to":"bob"
 *   {"size", raw.size()}    number   "size":1024
 *   {"ok", true}            boolean  "ok":true
 *   LogField::raw("args", "{\"x\":1}")   JSON already formed, written as is
 */
class LogField {
public:
    LogField(const char* key, std::string value)
        : key_(key), value_(std::move(value)) {}
    LogField(const char* key, const char* value)
        : key_(key), value_(value ? value : "") {}
    // Only a real bool: a pointer or a class with a conversion is not one.
    template <class T,
              std::enable_if_t<std::is_same<T, bool>::value, int> = 0>
    LogField(const char* key, T value)
        : key_(key), value_(value ? "true" : "false"), raw_(true) {}

    template <class T,
              std::enable_if_t<std::is_integral<T>::value &&
                               !std::is_same<T, bool>::value, int> = 0>
    LogField(const char* key, T value)
        : key_(key), value_(std::to_string(value)), raw_(true) {}

    template <class T,
              std::enable_if_t<std::is_floating_point<T>::value, int> = 0>
    LogField(const char* key, T value)
        : key_(key), value_(number(static_cast<double>(value))), raw_(true) {}

    /** A value that is already JSON (object, array, number...), written as is. */
    static LogField raw(const char* key, std::string json) {
        LogField f(key, std::move(json));
        f.raw_ = true;
        return f;
    }

    /**
     * A text field written only when its value is not empty:
     *   LogField::ifSet("in_reply_to", msg.getInReplyTo())
     */
    static LogField ifSet(const char* key, std::string value) {
        LogField f(key, std::move(value));
        f.skip_empty_ = true;
        return f;
    }

    const char*        key()   const { return key_.c_str(); }
    const std::string& value() const { return value_; }
    /** True when the value is written without quotes. */
    bool               isRaw() const { return raw_; }
    /** True when the field is to be left out of the line. */
    bool               skipped() const { return skip_empty_ && value_.empty(); }

private:
    /** Shortest text that reads back as the same number; null for NaN and infinities. */
    static std::string number(double v);

    std::string key_;
    std::string value_;
    bool        raw_ = false;
    bool        skip_empty_ = false;
};

/**
 * @brief Thread-safe logger singleton
 */
class Logger {
public:
    /** Format number written in the "schema" field of every JSON line. */
    static constexpr int JSON_SCHEMA = 1;
    /** In directory mode, a text value longer than this goes to <dir>/blobs/. */
    static constexpr std::size_t BLOB_THRESHOLD = 64u * 1024u;

    static Logger& getInstance();

    void setLogLevel(LogLevel level) {
        std::lock_guard<std::mutex> lock(mutex_);
        min_level_ = level;
    }

    bool setLogFile(const std::string& filename) {
        std::lock_guard<std::mutex> lock(mutex_);
        log_file_.open(filename, std::ios::app);
        return log_file_.is_open();
    }

    // -- Text log -------------------------------------------------------------

    /**
     * Write one text line (stdout, and the file of setLogFile()). When JSON
     * is active, a WARNING, ERROR or CRITICAL line is also written as a JSON
     * line: event "log", fields "source" and "message".
     */
    void log(LogLevel level, const std::string& message,
             const std::string& source = "");

    /** Close the text file and the JSON file or directory (a sink stays). */
    void close();

    /**
     * Redirect JSON lines to <sink> instead of the GAGENT_LOG file
     * (tests, one trace per simulation run). The caller keeps <sink> alive
     * until setJsonSink(nullptr), which restores the GAGENT_LOG file if any.
     * Installing a sink restarts "seq" at 0.
     */
    void setJsonSink(std::ostream* sink);

    /**
     * Write JSON lines to one file, as GAGENT_LOG does. Each line is written
     * at once, without buffer. False if the file cannot be opened.
     */
    bool setJsonFile(const std::string& path);

    /**
     * Write JSON lines to one file per process, as GAGENT_LOG_DIR does:
     * <dir>/<agent>-<pid>.jsonl, or <program>-<pid>.jsonl while the process
     * has no agent. A text value longer than BLOB_THRESHOLD is written once
     * to <dir>/blobs/<hash> and the line keeps "<key>_blob" (the hash) and
     * "<key>_size" (bytes). False if the directory cannot be created.
     */
    bool setJsonDir(const std::string& dir);

    /** True if JSON lines are currently written somewhere. */
    bool jsonEnabled() const { return jsonActive(); }

    /**
     * Same, without building the singleton: what LOG_JSON tests before it
     * computes any field.
     */
    static bool jsonActive() { return json_active_.load(std::memory_order_relaxed); }

    /**
     * Name of the agent this process runs (called by Agent at start). It goes
     * in the "agent" field of the lines that name no agent, and in the file
     * name in directory mode. Empty: no agent.
     */
    static void setAgent(const std::string& name);

    /**
     * Fields added to every JSON line, after the envelope: the run, the
     * experiment... Replaces the previous context; an empty list removes it.
     *
     *   Logger::setContext({{"run", "2026-12-20-a"}, {"trial", 3}});
     *
     * The GAGENT_RUN environment variable, when set, gives a "run" field to
     * every line of every program started with it, before these fields; a
     * "run" set here replaces it.
     */
    static void setContext(std::initializer_list<LogField> fields);

    /**
     * Declare a value that must never be written (key, token, password).
     * From now on, wherever it appears in a text line or in a value of a
     * JSON line, it is replaced by "***". Nothing is searched for
     * automatically: only declared values are hidden. An empty value is
     * ignored.
     */
    static void hideSecret(const std::string& value);

    /** Forget every value declared with hideSecret(). */
    static void clearSecrets();

    // Convenience methods
    void debug(const std::string& msg, const std::string& src = "") {
        log(LogLevel::DEBUG, msg, src);
    }

    void info(const std::string& msg, const std::string& src = "") {
        log(LogLevel::INFO, msg, src);
    }

    void warning(const std::string& msg, const std::string& src = "") {
        log(LogLevel::WARNING, msg, src);
    }

    void error(const std::string& msg, const std::string& src = "") {
        log(LogLevel::ERROR, msg, src);
    }

    void critical(const std::string& msg, const std::string& src = "") {
        log(LogLevel::CRITICAL, msg, src);
    }

    // -- JSON Lines structured log ---------------------------------------------

    /**
     * Emit one JSON line, level "info". A no-op when JSON is not active.
     *
     * Usage:
     *   Logger::getInstance().logJson("acl_send", {
     *       {"from",  "alice"},
     *       {"to",    "bob"},
     *       {"size",  raw.size()},      // number
     *       {"ok",    true},            // boolean
     *   });
     *
     * A field named like an envelope or context field is written with a
     * leading underscore ("_pid"), except "agent", which takes the place of
     * the envelope's.
     *
     * Prefer the LOG_JSON macro: it does not compute the fields when JSON
     * is not active.
     */
    void logJson(const std::string& event, std::initializer_list<LogField> fields) {
        logJson(LogLevel::INFO, event, fields);
    }

    /** Same, with the level written in the envelope. */
    void logJson(LogLevel level, const std::string& event,
                 std::initializer_list<LogField> fields);

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

private:
    Logger();
    ~Logger();

    struct Json;   // JSON destination and state (Logger.cpp)

    static std::atomic<bool> json_active_;

    std::mutex    mutex_;
    LogLevel      min_level_;
    std::ofstream log_file_;
    std::unique_ptr<Json> json_;
};

// Macro helpers for convenient logging
#define LOG_DEBUG(msg) gagent::Logger::getInstance().debug(msg, __func__)
#define LOG_INFO(msg) gagent::Logger::getInstance().info(msg, __func__)
#define LOG_WARNING(msg) gagent::Logger::getInstance().warning(msg, __func__)
#define LOG_ERROR(msg) gagent::Logger::getInstance().error(msg, __func__)
#define LOG_CRITICAL(msg) gagent::Logger::getInstance().critical(msg, __func__)

// Macros for JSON structured logging. The fields are not computed when JSON
// is not active.
#define LOG_JSON(event, ...)                                                   \
    do {                                                                       \
        if (gagent::Logger::jsonActive())                                      \
            gagent::Logger::getInstance().logJson(event, {__VA_ARGS__});       \
    } while (0)

/** Same as LOG_JSON, level "warning". */
#define LOG_JSON_WARNING(event, ...)                                           \
    do {                                                                       \
        if (gagent::Logger::jsonActive())                                      \
            gagent::Logger::getInstance().logJson(gagent::LogLevel::WARNING,   \
                                                  event, {__VA_ARGS__});       \
    } while (0)

/** Same as LOG_JSON, level "error". */
#define LOG_JSON_ERROR(event, ...)                                             \
    do {                                                                       \
        if (gagent::Logger::jsonActive())                                      \
            gagent::Logger::getInstance().logJson(gagent::LogLevel::ERROR,     \
                                                  event, {__VA_ARGS__});       \
    } while (0)

} // namespace gagent

#endif /* GAGENT_LOGGER_HPP_ */
