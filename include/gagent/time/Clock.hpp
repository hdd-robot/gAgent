/*
 * Clock.hpp — Abstraction d'horloge (réelle ou virtuelle)
 *
 * Toute lecture du temps dans gAgent passe par IClock :
 *   - RealClock    : steady_clock pour now(), system_clock pour timestamp() ;
 *   - VirtualClock : temps virtuel, avancé uniquement par le simulateur.
 *
 * currentClock() renvoie l'horloge du thread courant : celle installée par
 * un ClockScope (l'exécuteur), sinon la RealClock du processus.
 *
 * Le temps est entier, en microsecondes : aucune arithmétique flottante,
 * donc des calculs identiques d'une exécution à l'autre.
 */

#ifndef GAGENT_TIME_CLOCK_HPP_
#define GAGENT_TIME_CLOCK_HPP_

#include <chrono>
#include <cstdint>
#include <string>

namespace gagent {
namespace time {

using Duration = std::chrono::microseconds;

/** Horloge « étiquette » : distingue les TimePoint gAgent des autres. */
struct GClock {
    using duration   = Duration;
    using rep        = Duration::rep;
    using period     = Duration::period;
    using time_point = std::chrono::time_point<GClock, Duration>;
    static constexpr bool is_steady = true;
};

using TimePoint = GClock::time_point;

/** Microsecondes depuis l'époque de l'horloge. */
inline std::int64_t toMicros(TimePoint t) { return t.time_since_epoch().count(); }
inline TimePoint    fromMicros(std::int64_t us) { return TimePoint(Duration(us)); }

/**
 * Formate un instant UTC (microsecondes depuis 1970-01-01T00:00:00Z) en
 * ISO 8601 à la milliseconde : "2026-03-24T10:00:00.123Z".
 * Indépendant du fuseau et de la locale (pas de gmtime/put_time).
 */
std::string formatIso8601Millis(std::int64_t unix_us);

// ── IClock ───────────────────────────────────────────────────────────────────

class IClock {
public:
    virtual ~IClock() = default;

    /** Instant courant, monotone. */
    virtual TimePoint now() const = 0;

    /** Horodatage du champ "ts" des logs JSON. */
    virtual std::string timestamp() const = 0;

    /**
     * Vrai si l'horloge n'est pas le temps mural : simulation, ou horloge
     * pilotée de l'extérieur (simulateur physique). Le Logger ajoute alors
     * le champ "vt_us".
     */
    virtual bool isVirtual() const = 0;

    /**
     * Vrai si l'horloge appartient à une simulation déterministe : toute
     * lecture du temps réel y est une fuite (assertion en Debug). Une
     * horloge externe (ex. /clock de Gazebo) est virtuelle mais pas
     * déterministe.
     */
    virtual bool isDeterministic() const { return false; }
};

// ── RealClock ────────────────────────────────────────────────────────────────

class RealClock final : public IClock {
public:
    /** Instance du processus (thread-safe, sans état). */
    static RealClock& instance();

    /**
     * steady_clock, en µs. En build Debug, appeler now() sur un thread dont
     * l'horloge courante est déterministe déclenche une assertion : c'est une
     * fuite du temps réel dans une simulation.
     */
    TimePoint   now() const override;
    std::string timestamp() const override;   // system_clock, ISO 8601 ms
    bool        isVirtual() const override { return false; }
};

// ── VirtualClock ─────────────────────────────────────────────────────────────

class VirtualClock final : public IClock {
public:
    explicit VirtualClock(TimePoint start = TimePoint(Duration(0)))
        : now_(start) {}

    TimePoint now() const override { return now_; }

    /** Époque 0 (1970-01-01T00:00:00Z) + temps virtuel, ISO 8601 ms. */
    std::string timestamp() const override;

    bool isVirtual() const override { return true; }
    bool isDeterministic() const override { return true; }

    /**
     * Avance l'horloge à t. Réservé au simulateur.
     * @throws std::logic_error si t est antérieur à now().
     */
    void advanceTo(TimePoint t);

    /** Avance de d (d >= 0). */
    void advanceBy(Duration d) { advanceTo(now_ + d); }

private:
    TimePoint now_;
};

// ── Horloge courante ─────────────────────────────────────────────────────────

/**
 * Horloge du thread courant : celle d'un ClockScope actif sur ce thread,
 * sinon l'horloge par défaut du processus (RealClock::instance() tant que
 * setDefaultClock() n'a pas été appelé).
 */
IClock& currentClock();

/**
 * Remplace l'horloge par défaut du processus (nullptr : RealClock). Sert aux
 * threads qui n'installent pas de ClockScope (lecteur de transport, workers),
 * par exemple avec une horloge pilotée par un simulateur physique. L'horloge
 * doit vivre jusqu'au retour à nullptr.
 */
void setDefaultClock(IClock* clock);

/**
 * Installe une horloge pour le thread courant, le temps de la portée.
 * Les portées s'emboîtent ; la précédente est restaurée à la sortie.
 */
class ClockScope {
public:
    explicit ClockScope(IClock& clock);
    ~ClockScope();
    ClockScope(const ClockScope&)            = delete;
    ClockScope& operator=(const ClockScope&) = delete;

private:
    IClock* previous_;
};

} // namespace time
} // namespace gagent

#endif /* GAGENT_TIME_CLOCK_HPP_ */
