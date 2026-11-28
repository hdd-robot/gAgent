/*
 * Laws.cpp - Lois de durée (voir include/gagent/random/Laws.hpp)
 */

#include <gagent/random/Laws.hpp>

#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace gagent {
namespace laws {

namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;

std::int64_t round_nonneg(double us)
{
    if (!(us > 0.0)) return 0;                      // négatif ou NaN
    if (us >= 9.0e18) return INT64_C(9000000000000000000);
    return std::llround(us);
}

} // namespace

time::Duration DelayLaw::sample(random::Rng& rng) const
{
    switch (kind_) {
    case Kind::Constant:
        return time::Duration(a_);
    case Kind::Uniform:
        return time::Duration(rng.uniformInt(a_, b_));
    case Kind::Exponential:
        return time::Duration(round_nonneg(
            -static_cast<double>(a_) * std::log(rng.uniform01OpenLow())));
    case Kind::LogNormal: {
        // Box-Muller : une seule normale par tirage (pas d'état caché).
        const double u1 = rng.uniform01OpenLow();
        const double u2 = rng.uniform01();
        const double z  = std::sqrt(-2.0 * std::log(u1)) * std::cos(kTwoPi * u2);
        return time::Duration(round_nonneg(std::exp(mu_ + sigma_ * z)));
    }
    case Kind::Empirical:
        return time::Duration(samples_.at(rng.below(samples_.size())));
    }
    return time::Duration(0);
}

double DelayLaw::meanMicros() const
{
    switch (kind_) {
    case Kind::Constant:    return static_cast<double>(a_);
    case Kind::Uniform:     return (static_cast<double>(a_) + static_cast<double>(b_)) / 2.0;
    case Kind::Exponential: return static_cast<double>(a_);
    case Kind::LogNormal:   return std::exp(mu_ + sigma_ * sigma_ / 2.0);
    case Kind::Empirical: {
        long double s = 0;
        for (auto v : samples_) s += v;
        return static_cast<double>(s / samples_.size());
    }
    }
    return 0.0;
}

std::string DelayLaw::describe() const
{
    switch (kind_) {
    case Kind::Constant:    return "constant(" + std::to_string(a_) + "us)";
    case Kind::Uniform:     return "uniform(" + std::to_string(a_) + "us," + std::to_string(b_) + "us)";
    case Kind::Exponential: return "exponential(mean=" + std::to_string(a_) + "us)";
    case Kind::LogNormal: {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "lognormal(mu=%.6f,sigma=%.6f)", mu_, sigma_);
        return buf;
    }
    case Kind::Empirical:   return "empirical(n=" + std::to_string(samples_.size()) + ")";
    }
    return "?";
}

DelayLaw constant(time::Duration d)
{
    if (d.count() < 0) throw std::invalid_argument("laws::constant : durée négative");
    DelayLaw l;
    l.kind_ = DelayLaw::Kind::Constant;
    l.a_    = d.count();
    return l;
}

DelayLaw uniform(time::Duration lo, time::Duration hi)
{
    if (lo.count() < 0 || hi < lo)
        throw std::invalid_argument("laws::uniform : il faut 0 <= lo <= hi");
    DelayLaw l;
    l.kind_ = DelayLaw::Kind::Uniform;
    l.a_    = lo.count();
    l.b_    = hi.count();
    return l;
}

DelayLaw exponential(time::Duration mean)
{
    if (mean.count() <= 0) throw std::invalid_argument("laws::exponential : moyenne > 0 requise");
    DelayLaw l;
    l.kind_ = DelayLaw::Kind::Exponential;
    l.a_    = mean.count();
    return l;
}

DelayLaw lognormal(double mu, double sigma)
{
    if (!(sigma >= 0.0) || !std::isfinite(mu))
        throw std::invalid_argument("laws::lognormal : sigma >= 0 et mu fini requis");
    DelayLaw l;
    l.kind_  = DelayLaw::Kind::LogNormal;
    l.mu_    = mu;
    l.sigma_ = sigma;
    return l;
}

DelayLaw empirical(std::vector<time::Duration> samples)
{
    if (samples.empty()) throw std::invalid_argument("laws::empirical : échantillon vide");
    DelayLaw l;
    l.kind_ = DelayLaw::Kind::Empirical;
    l.samples_.reserve(samples.size());
    for (auto d : samples) {
        if (d.count() < 0) throw std::invalid_argument("laws::empirical : durée négative");
        l.samples_.push_back(d.count());
    }
    return l;
}

} // namespace laws
} // namespace gagent
