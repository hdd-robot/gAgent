/*
 * Laws.hpp — Lois de durée pour la simulation (délais de message, temps de calcul)
 *
 * Chaque tirage est arrondi à la microseconde et borné à >= 0 : le reste de
 * la simulation travaille en temps entier.
 *
 *   auto d = laws::exponential(5ms);
 *   random::Rng rng = random::Rng::derive(seed, "alice->bob");
 *   time::Duration delai = d.sample(rng);
 *
 * Reproductibilité : uniforme, constante et empirique n'utilisent que de
 * l'arithmétique entière ou exacte. Exponentielle et log-normale passent par
 * log / exp / cos de la libm : identiques sur un même binaire et une même
 * plateforme, au mieux d'une plateforme à l'autre.
 */

#ifndef GAGENT_RANDOM_LAWS_HPP_
#define GAGENT_RANDOM_LAWS_HPP_

#include <gagent/random/Random.hpp>
#include <gagent/time/Clock.hpp>

#include <string>
#include <vector>

namespace gagent {
namespace laws {

class DelayLaw {
public:
    enum class Kind { Constant, Uniform, Exponential, LogNormal, Empirical };

    /** Par défaut : constante nulle. */
    DelayLaw() = default;

    /** Tire une durée (µs, >= 0). Consomme des tirages de rng sauf pour Constant. */
    time::Duration sample(random::Rng& rng) const;

    /** Espérance théorique, en µs (pour les tests et les rapports). */
    double meanMicros() const;

    /** Description lisible et stable, ex. "uniform(1000us,5000us)". */
    std::string describe() const;

    Kind kind() const { return kind_; }

    friend DelayLaw constant(time::Duration d);
    friend DelayLaw uniform(time::Duration lo, time::Duration hi);
    friend DelayLaw exponential(time::Duration mean);
    friend DelayLaw lognormal(double mu, double sigma);
    friend DelayLaw empirical(std::vector<time::Duration> samples);

private:
    Kind                        kind_ = Kind::Constant;
    std::int64_t                a_    = 0;   // constante, borne basse, moyenne (µs)
    std::int64_t                b_    = 0;   // borne haute (µs)
    double                      mu_   = 0;   // log-normale
    double                      sigma_ = 0;
    std::vector<std::int64_t>   samples_;    // empirique (µs)
};

/** Durée fixe d. */
DelayLaw constant(time::Duration d);

/** Uniforme sur [lo, hi] (µs entiers, bornes incluses). */
DelayLaw uniform(time::Duration lo, time::Duration hi);

/** Exponentielle de moyenne mean. */
DelayLaw exponential(time::Duration mean);

/** Log-normale : ln(X en µs) ~ N(mu, sigma²). */
DelayLaw lognormal(double mu, double sigma);

/** Tirage uniforme parmi des durées observées (non vide). */
DelayLaw empirical(std::vector<time::Duration> samples);

} // namespace laws
} // namespace gagent

#endif /* GAGENT_RANDOM_LAWS_HPP_ */
