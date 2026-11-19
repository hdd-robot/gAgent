/*
 * Clock.cpp — RealClock, VirtualClock, horloge courante par thread
 */

#include <gagent/time/Clock.hpp>

#include <atomic>
#include <cassert>
#include <cstdio>
#include <stdexcept>

namespace gagent {
namespace time {

namespace {

thread_local IClock* t_current = nullptr;
std::atomic<IClock*> g_default{nullptr};

// Jours depuis 1970-01-01 → (année, mois, jour), calendrier grégorien
// proleptique. Algorithme « civil_from_days » de H. Hinnant : arithmétique
// entière pure, sans dépendance au fuseau ni à la locale.
void civil_from_days(std::int64_t z, std::int64_t& y, unsigned& m, unsigned& d)
{
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp  = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) ++y;
}

std::int64_t floor_div(std::int64_t a, std::int64_t b)
{
    std::int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

} // namespace

std::string formatIso8601Millis(std::int64_t unix_us)
{
    const std::int64_t ms_total = floor_div(unix_us, 1000);
    const std::int64_t secs     = floor_div(ms_total, 1000);
    const int          ms       = static_cast<int>(ms_total - secs * 1000);
    const std::int64_t days     = floor_div(secs, 86400);
    const int          sod      = static_cast<int>(secs - days * 86400);

    std::int64_t y; unsigned mo, d;
    civil_from_days(days, y, mo, d);

    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04lld-%02u-%02uT%02d:%02d:%02d.%03dZ",
                  static_cast<long long>(y), mo, d,
                  sod / 3600, (sod / 60) % 60, sod % 60, ms);
    return buf;
}

// ── RealClock ────────────────────────────────────────────────────────────────

RealClock& RealClock::instance()
{
    static RealClock clock;
    return clock;
}

TimePoint RealClock::now() const
{
    assert((t_current == nullptr || !t_current->isDeterministic())
           && "RealClock::now() appelé dans une simulation déterministe");
    auto d = std::chrono::steady_clock::now().time_since_epoch();
    return TimePoint(std::chrono::duration_cast<Duration>(d));
}

std::string RealClock::timestamp() const
{
    auto d = std::chrono::system_clock::now().time_since_epoch();
    return formatIso8601Millis(
        std::chrono::duration_cast<std::chrono::microseconds>(d).count());
}

// ── VirtualClock ─────────────────────────────────────────────────────────────

std::string VirtualClock::timestamp() const
{
    return formatIso8601Millis(toMicros(now_));
}

void VirtualClock::advanceTo(TimePoint t)
{
    if (t < now_)
        throw std::logic_error("VirtualClock::advanceTo : le temps ne recule pas");
    now_ = t;
}

// ── Horloge courante ─────────────────────────────────────────────────────────

IClock& currentClock()
{
    if (t_current) return *t_current;
    if (IClock* d = g_default.load(std::memory_order_acquire)) return *d;
    return RealClock::instance();
}

void setDefaultClock(IClock* clock)
{
    g_default.store(clock, std::memory_order_release);
}

ClockScope::ClockScope(IClock& clock) : previous_(t_current)
{
    t_current = &clock;
}

ClockScope::~ClockScope()
{
    t_current = previous_;
}

} // namespace time
} // namespace gagent
