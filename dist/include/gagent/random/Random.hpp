/*
 * Random.hpp — Générateur pseudo-aléatoire reproductible
 *
 * gAgent n'utilise pas les distributions de <random> pour la simulation :
 * leurs résultats varient d'une bibliothèque standard à l'autre. Le
 * générateur (xoshiro256**) et ses dérivations sont écrits ici, en
 * arithmétique entière, et donnent la même suite partout.
 *
 * Flux indépendants : une graine maître dérive un flux par usage,
 *   Rng::derive(graine, "alice->bob")  =  Rng(splitmix64(graine ^ fnv1a64(étiquette)))
 * Ajouter un flux (un lien, un agent) ne décale donc pas les tirages des
 * autres.
 */

#ifndef GAGENT_RANDOM_RANDOM_HPP_
#define GAGENT_RANDOM_RANDOM_HPP_

#include <cstdint>
#include <stdexcept>
#include <string>

namespace gagent {
namespace random {

/** Pas de SplitMix64 : avance l'état et renvoie la valeur suivante. */
inline std::uint64_t splitmix64(std::uint64_t& state)
{
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

/** Mélange SplitMix64 d'une valeur (sans état). */
inline std::uint64_t mix64(std::uint64_t x)
{
    return splitmix64(x);
}

/** Hachage FNV-1a 64 bits : stable, contrairement à std::hash. */
inline std::uint64_t fnv1a64(const std::string& s)
{
    std::uint64_t h = 0xCBF29CE484222325ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001B3ULL;
    }
    return h;
}

/**
 * @brief xoshiro256** (Blackman & Vigna, 2018).
 *
 * Période 2^256 − 1. État initialisé par SplitMix64 à partir de la graine,
 * comme recommandé par les auteurs. Non thread-safe : un Rng par flux.
 */
class Rng {
public:
    explicit Rng(std::uint64_t seed)
    {
        std::uint64_t sm = seed;
        for (auto& w : s_) w = splitmix64(sm);
    }

    /**
     * Générateur à l'état brut (s0..s3 non tous nuls). Sert aux vecteurs de
     * test de référence de xoshiro256** ; préférer Rng(seed) ailleurs.
     */
    static Rng fromState(std::uint64_t s0, std::uint64_t s1,
                         std::uint64_t s2, std::uint64_t s3)
    {
        if ((s0 | s1 | s2 | s3) == 0)
            throw std::invalid_argument("Rng::fromState : état nul interdit");
        Rng r(0);
        r.s_[0] = s0; r.s_[1] = s1; r.s_[2] = s2; r.s_[3] = s3;
        return r;
    }

    /** Flux dérivé d'une graine maître et d'une étiquette. */
    static Rng derive(std::uint64_t master_seed, const std::string& label)
    {
        return Rng(mix64(master_seed ^ fnv1a64(label)));
    }

    /** 64 bits uniformes. */
    std::uint64_t next()
    {
        const std::uint64_t result = rotl(s_[1] * 5, 7) * 9;
        const std::uint64_t t = s_[1] << 17;
        s_[2] ^= s_[0];
        s_[3] ^= s_[1];
        s_[1] ^= s_[2];
        s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3] = rotl(s_[3], 45);
        return result;
    }

    /** Réel uniforme dans [0, 1), 53 bits de mantisse (exact, sans arrondi libm). */
    double uniform01()
    {
        return static_cast<double>(next() >> 11) * 0x1.0p-53;
    }

    /** Réel uniforme dans (0, 1] : sûr pour log(). */
    double uniform01OpenLow()
    {
        return (static_cast<double>(next() >> 11) + 1.0) * 0x1.0p-53;
    }

    /**
     * Entier uniforme dans [0, n), sans biais (rejet de Lemire).
     * @throws std::invalid_argument si n == 0.
     */
    std::uint64_t below(std::uint64_t n)
    {
        if (n == 0) throw std::invalid_argument("Rng::below(0)");
        unsigned __int128 m = static_cast<unsigned __int128>(next()) * n;
        std::uint64_t low = static_cast<std::uint64_t>(m);
        if (low < n) {
            const std::uint64_t threshold = (0 - n) % n;
            while (low < threshold) {
                m   = static_cast<unsigned __int128>(next()) * n;
                low = static_cast<std::uint64_t>(m);
            }
        }
        return static_cast<std::uint64_t>(m >> 64);
    }

    /** Entier uniforme dans [lo, hi] (bornes incluses). */
    std::int64_t uniformInt(std::int64_t lo, std::int64_t hi)
    {
        if (hi < lo) throw std::invalid_argument("Rng::uniformInt : hi < lo");
        const std::uint64_t span = static_cast<std::uint64_t>(hi)
                                 - static_cast<std::uint64_t>(lo);
        if (span == UINT64_MAX) return static_cast<std::int64_t>(next());
        return lo + static_cast<std::int64_t>(below(span + 1));
    }

    /**
     * Vrai avec probabilité p. Comparaison entière sur 53 bits : pas de
     * calcul flottant au-delà de la conversion de p.
     */
    bool bernoulli(double p)
    {
        if (!(p > 0.0)) return false;
        if (p >= 1.0)   return true;
        const std::uint64_t threshold =
            static_cast<std::uint64_t>(p * 0x1.0p53);
        return (next() >> 11) < threshold;
    }

private:
    static std::uint64_t rotl(std::uint64_t x, int k)
    {
        return (x << k) | (x >> (64 - k));
    }

    std::uint64_t s_[4];
};

} // namespace random
} // namespace gagent

#endif /* GAGENT_RANDOM_RANDOM_HPP_ */
