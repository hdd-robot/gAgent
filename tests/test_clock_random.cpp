/*
 * test_clock_random.cpp - Socle E0 : horloges, générateur, lois, Logger
 *
 * Aucun fork, aucun réseau. Vérifie :
 *   1. formatIso8601Millis contre des dates connues et contre gmtime()
 *   2. RealClock / VirtualClock / currentClock / ClockScope (thread-local)
 *   3. SplitMix64 et xoshiro256** contre les vecteurs de référence publiés
 *   4. Rng : dérivation de flux, below() sans biais, bernoulli()
 *   5. Lois : bornes, moyenne et dispersion sur 10^6 tirages, reproductibilité
 *   6. Logger JSON : format inchangé sous RealClock, temps virtuel + vt_us
 *      sous VirtualClock, ordre des champs fixe
 */

#include <gagent/random/Laws.hpp>
#include <gagent/random/Random.hpp>
#include <gagent/time/Clock.hpp>
#include <gagent/utils/Logger.hpp>

#include <cmath>
#include <ctime>
#include <iostream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace gagent;
using namespace std::chrono_literals;

static int g_ok   = 0;
static int g_fail = 0;

static void check(bool cond, const std::string& label)
{
    std::cout << "  [" << (cond ? "OK  " : "FAIL") << "] " << label << "\n";
    cond ? g_ok++ : g_fail++;
}

// Écart à la moyenne en nombre d'écarts-types de la moyenne empirique.
static double zscore(double observed_mean, double expected_mean,
                     double sd, std::size_t n)
{
    return std::fabs(observed_mean - expected_mean) / (sd / std::sqrt(double(n)));
}

// -- 1. Format ISO 8601 -------------------------------------------------------

static void test_iso8601()
{
    std::cout << "\n--- 1. formatIso8601Millis ---\n";
    using time::formatIso8601Millis;

    check(formatIso8601Millis(0) == "1970-01-01T00:00:00.000Z", "époque 0");
    check(formatIso8601Millis(1250000) == "1970-01-01T00:00:01.250Z", "1,25 s");
    check(formatIso8601Millis(1711274400123456LL) == "2024-03-24T10:00:00.123Z",
          "2024-03-24T10:00:00.123Z (µs tronquées)");
    check(formatIso8601Millis(951782400000000LL) == "2000-02-29T00:00:00.000Z",
          "29 février 2000 (année bissextile séculaire)");
    check(formatIso8601Millis(4102444799999999LL) == "2099-12-31T23:59:59.999Z",
          "fin 2099");

    // Comparaison exhaustive avec gmtime() sur un balayage déterministe.
    bool all = true;
    random::Rng rng(7);
    for (int i = 0; i < 20000 && all; ++i) {
        std::int64_t secs = rng.uniformInt(0, 4102444799LL);
        std::time_t  t    = static_cast<std::time_t>(secs);
        std::tm      tm{};
        gmtime_r(&t, &tm);
        char buf[32];
        std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm);
        std::string expected = std::string(buf) + ".000Z";
        all = (formatIso8601Millis(secs * 1000000) == expected);
        if (!all) std::cout << "    écart pour " << secs << "\n";
    }
    check(all, "identique à gmtime() sur 20 000 instants (1970-2099)");
}

// -- 2. Horloges --------------------------------------------------------------

static void test_clocks()
{
    std::cout << "\n--- 2. Horloges ---\n";

    auto& real = time::RealClock::instance();
    auto a = real.now();
    std::this_thread::sleep_for(2ms);
    auto b = real.now();
    check(b - a >= 2ms, "RealClock::now() avance avec le temps réel");
    check(!real.isVirtual(), "RealClock n'est pas virtuelle");
    check(std::regex_match(real.timestamp(),
              std::regex(R"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z)")),
          "RealClock::timestamp() au format ISO 8601 ms");

    time::VirtualClock v;
    check(time::toMicros(v.now()) == 0, "VirtualClock démarre à 0");
    v.advanceBy(1250ms);
    check(time::toMicros(v.now()) == 1250000, "advanceBy(1250 ms)");
    check(v.timestamp() == "1970-01-01T00:00:01.250Z", "timestamp virtuel");
    bool threw = false;
    try { v.advanceTo(time::fromMicros(1)); } catch (const std::logic_error&) { threw = true; }
    check(threw, "le temps virtuel ne recule pas");

    check(&time::currentClock() == &real, "horloge courante par défaut : RealClock");
    {
        time::ClockScope s1(v);
        check(&time::currentClock() == &v, "ClockScope installe l'horloge virtuelle");

        time::VirtualClock w(time::fromMicros(42));
        {
            time::ClockScope s2(w);
            check(&time::currentClock() == &w, "portées emboîtées");
        }
        check(&time::currentClock() == &v, "portée intérieure restaurée");

        const time::IClock* seen = nullptr;
        std::thread th([&] { seen = &time::currentClock(); });
        th.join();
        check(seen == &real, "horloge propre au thread : un autre thread voit RealClock");
    }
    check(&time::currentClock() == &real, "portée extérieure restaurée");
}

// -- 3. Vecteurs de référence -------------------------------------------------

static void test_reference_vectors()
{
    std::cout << "\n--- 3. Vecteurs de référence ---\n";

    // SplitMix64, graine 1234567 (splitmix64.c de S. Vigna).
    const std::uint64_t sm_expected[] = {
        6457827717110365317ULL, 3203168211198807973ULL, 9817491932198370423ULL,
        4593380528125082431ULL, 16408922859458223821ULL,
    };
    std::uint64_t st = 1234567;
    bool sm_ok = true;
    for (auto e : sm_expected) sm_ok &= (random::splitmix64(st) == e);
    check(sm_ok, "SplitMix64(1234567) : 5 premières valeurs");

    // xoshiro256**, état {1, 2, 3, 4} (xoshiro256starstar.c de Blackman & Vigna).
    const std::uint64_t xo_expected[] = {
        11520ULL, 0ULL, 1509978240ULL, 1215971899390074240ULL,
        1216172134540287360ULL, 607988272756665600ULL,
        16172922978634559625ULL, 8476171486693032832ULL,
        10595114339597558777ULL, 2904607092377533576ULL,
    };
    auto rng = random::Rng::fromState(1, 2, 3, 4);
    bool xo_ok = true;
    for (auto e : xo_expected) xo_ok &= (rng.next() == e);
    check(xo_ok, "xoshiro256** état {1,2,3,4} : 10 premières valeurs");

    // FNV-1a 64 : vecteurs de l'auteur (IETF draft-eastlake-fnv).
    check(random::fnv1a64("") == 0xCBF29CE484222325ULL, "FNV-1a(\"\")");
    check(random::fnv1a64("a") == 0xAF63DC4C8601EC8CULL, "FNV-1a(\"a\")");
    check(random::fnv1a64("foobar") == 0x85944171F73967E8ULL, "FNV-1a(\"foobar\")");
}

// -- 4. Rng -------------------------------------------------------------------

static void test_rng()
{
    std::cout << "\n--- 4. Rng ---\n";

    random::Rng a(42), b(42), c(43);
    bool same = true, diff = false;
    for (int i = 0; i < 1000; ++i) {
        auto x = a.next();
        same &= (x == b.next());
        diff |= (x != c.next());
    }
    check(same, "même graine -> même suite");
    check(diff, "graines différentes -> suites différentes");

    // Dérivation : un flux ne dépend que de (graine, étiquette).
    auto ab1 = random::Rng::derive(42, "alice->bob");
    auto ba  = random::Rng::derive(42, "bob->alice");
    auto ab2 = random::Rng::derive(42, "alice->bob");
    for (int i = 0; i < 10; ++i) ba.next();   // consommer un autre flux n'y change rien
    bool derive_same = true, derive_diff = false;
    for (int i = 0; i < 1000; ++i) {
        auto x = ab1.next();
        derive_same &= (x == ab2.next());
        derive_diff |= (x != ba.next());
    }
    check(derive_same, "derive(42, \"alice->bob\") reproductible et indépendant des autres flux");
    check(derive_diff, "étiquettes différentes -> flux différents");

    // below(6) : test du khi-deux, 5 ddl, seuil 20,5 (p ~ 0,001).
    random::Rng r(2026);
    const int N = 600000;
    long counts[6] = {0};
    bool in_range = true;
    for (int i = 0; i < N; ++i) {
        auto k = r.below(6);
        in_range &= (k < 6);
        if (k < 6) counts[k]++;
    }
    double chi2 = 0;
    for (long c6 : counts) chi2 += (c6 - N / 6.0) * (c6 - N / 6.0) / (N / 6.0);
    check(in_range, "below(6) dans [0, 6)");
    check(chi2 < 20.5, "below(6) uniforme (khi-deux = " + std::to_string(chi2) + " < 20,5)");

    bool lo_seen = false, hi_seen = false, bounds_ok = true;
    for (int i = 0; i < 10000; ++i) {
        auto v = r.uniformInt(-3, 3);
        bounds_ok &= (v >= -3 && v <= 3);
        lo_seen |= (v == -3);
        hi_seen |= (v == 3);
    }
    check(bounds_ok && lo_seen && hi_seen, "uniformInt(-3, 3) : bornes incluses et atteintes");

    const int M = 1000000;
    long hits = 0;
    for (int i = 0; i < M; ++i) hits += r.bernoulli(0.1);
    double p_hat = double(hits) / M;
    double sd    = std::sqrt(0.1 * 0.9 / M);
    check(std::fabs(p_hat - 0.1) < 4 * sd,
          "bernoulli(0.1) sur 10^6 : p_hat = " + std::to_string(p_hat) + " (|p_hat - p| < 4sigma)");
    check(!r.bernoulli(0.0) && r.bernoulli(1.0), "bernoulli(0) faux, bernoulli(1) vrai");
}

// -- 5. Lois ------------------------------------------------------------------

struct Stats { double mean = 0, sd = 0; std::int64_t min = 0, max = 0; };

static Stats sample_stats(const laws::DelayLaw& law, std::uint64_t seed, int n)
{
    random::Rng rng(seed);
    long double sum = 0, sum2 = 0;
    Stats s;
    s.min = INT64_MAX; s.max = INT64_MIN;
    for (int i = 0; i < n; ++i) {
        std::int64_t v = law.sample(rng).count();
        sum += v; sum2 += (long double)v * v;
        s.min = std::min(s.min, v);
        s.max = std::max(s.max, v);
    }
    s.mean = double(sum / n);
    s.sd   = double(std::sqrt(sum2 / n - (sum / n) * (sum / n)));
    return s;
}

static void test_laws()
{
    std::cout << "\n--- 5. Lois ---\n";
    const int N = 1000000;

    {
        auto s = sample_stats(laws::constant(2500us), 1, 1000);
        check(s.min == 2500 && s.max == 2500, "constant(2500 µs) : toujours 2500");
    }
    {
        auto law = laws::uniform(1000us, 5000us);
        auto s   = sample_stats(law, 2, N);
        double sd_th = std::sqrt((std::pow(4001.0, 2) - 1) / 12.0);
        check(s.min >= 1000 && s.max <= 5000, "uniform[1000, 5000] : bornes respectées");
        check(s.min == 1000 && s.max == 5000, "uniform : bornes atteintes");
        check(zscore(s.mean, 3000, sd_th, N) < 4, "uniform : moyenne " + std::to_string(s.mean));
        check(std::fabs(s.sd - sd_th) / sd_th < 0.01, "uniform : écart-type à 1 % près");
    }
    {
        auto law = laws::exponential(5000us);
        auto s   = sample_stats(law, 3, N);
        check(s.min >= 0, "exponential : jamais négatif");
        check(zscore(s.mean, 5000, 5000, N) < 4, "exponential(5 ms) : moyenne " + std::to_string(s.mean));
        check(std::fabs(s.sd - 5000) / 5000 < 0.01, "exponential : écart-type ~ moyenne");
    }
    {
        // ln(X) ~ N(mu, sigma²) avec mu = ln(4000), sigma = 0,5.
        const double mu = std::log(4000.0), sigma = 0.5;
        auto law = laws::lognormal(mu, sigma);
        random::Rng rng(4);
        long double sum = 0, sum2 = 0;
        for (int i = 0; i < N; ++i) {
            double l = std::log(std::max<std::int64_t>(1, law.sample(rng).count()));
            sum += l; sum2 += (long double)l * l;
        }
        double m  = double(sum / N);
        double sd = double(std::sqrt(sum2 / N - (sum / N) * (sum / N)));
        check(std::fabs(m - mu) < 0.005, "lognormal : moyenne de ln(X) ~ mu");
        check(std::fabs(sd - sigma) / sigma < 0.01, "lognormal : écart-type de ln(X) ~ sigma");
        check(std::fabs(law.meanMicros() - 4000 * std::exp(0.125)) < 1e-6, "lognormal : espérance théorique");
    }
    {
        auto law = laws::empirical({1000us, 2000us, 2000us, 7000us});
        random::Rng rng(5);
        std::set<std::int64_t> seen;
        long n2000 = 0;
        const int M = 400000;
        for (int i = 0; i < M; ++i) {
            auto v = law.sample(rng).count();
            seen.insert(v);
            n2000 += (v == 2000);
        }
        check(seen == std::set<std::int64_t>{1000, 2000, 7000}, "empirical : uniquement les valeurs observées");
        check(zscore(double(n2000) / M, 0.5, 0.5, M) < 4, "empirical : fréquence de 2000 µs ~ 1/2");
    }

    // Reproductibilité : même graine -> mêmes tirages, pour chaque loi.
    std::vector<laws::DelayLaw> all = {
        laws::constant(10us), laws::uniform(0us, 100us), laws::exponential(50us),
        laws::lognormal(3.0, 0.7), laws::empirical({1us, 5us, 9us}),
    };
    bool repro = true;
    for (auto& law : all) {
        random::Rng r1(99), r2(99);
        for (int i = 0; i < 1000; ++i) repro &= (law.sample(r1) == law.sample(r2));
    }
    check(repro, "toutes les lois : même graine -> mêmes tirages");

    check(laws::uniform(1000us, 5000us).describe() == "uniform(1000us,5000us)", "describe() stable");

    int rejected = 0;
    try { laws::uniform(5us, 1us); }          catch (const std::invalid_argument&) { rejected++; }
    try { laws::exponential(0us); }           catch (const std::invalid_argument&) { rejected++; }
    try { laws::empirical({}); }              catch (const std::invalid_argument&) { rejected++; }
    try { laws::constant(-1us); }             catch (const std::invalid_argument&) { rejected++; }
    try { laws::lognormal(0.0, -1.0); }       catch (const std::invalid_argument&) { rejected++; }
    check(rejected == 5, "paramètres invalides refusés (5/5)");
}

// -- 6. Logger ----------------------------------------------------------------

static void test_logger()
{
    std::cout << "\n--- 6. Logger JSON ---\n";
    auto& log = Logger::getInstance();

    std::ostringstream real_out;
    log.setJsonSink(&real_out);
    LOG_JSON("acl_send", {"from", "alice"}, {"to", "bob"});
    log.setJsonSink(nullptr);
    std::string line = real_out.str();
    check(std::regex_match(line, std::regex(
              R"(\{"schema":1,"ts":"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z","mono_us":\d+,"seq":0,"pid":\d+,)"
              R"("level":"info","event":"acl_send","from":"alice","to":"bob"\}\n)")),
          "RealClock : enveloppe (schema, ts, mono_us, seq, pid, level, event), sans vt_us");

    auto trace = [&](std::uint64_t seed) {
        std::ostringstream out;
        log.setJsonSink(&out);
        time::VirtualClock clock;
        time::ClockScope scope(clock);
        random::Rng rng = random::Rng::derive(seed, "trace");
        auto law = laws::exponential(3000us);
        for (int i = 0; i < 50; ++i) {
            clock.advanceBy(law.sample(rng));
            LOG_JSON("tick", {"i", std::to_string(i)}, {"note", "a\"b"});
        }
        log.setJsonSink(nullptr);
        return out.str();
    };

    std::string t1 = trace(7), t2 = trace(7), t3 = trace(8);
    check(t1 == t2, "VirtualClock : même graine -> trace identique octet pour octet");
    check(t1 != t3, "graine différente -> trace différente");

    std::ostringstream one;
    log.setJsonSink(&one);
    {
        time::VirtualClock clock(time::fromMicros(1250000));
        time::ClockScope scope(clock);
        LOG_JSON("acl_send", {"from", "alice"}, {"to", "bob"});
    }
    log.setJsonSink(nullptr);
    check(one.str() ==
          "{\"schema\":1,\"ts\":\"1970-01-01T00:00:01.250Z\",\"vt_us\":1250000,\"seq\":0,"
          "\"level\":\"info\",\"event\":\"acl_send\",\"from\":\"alice\",\"to\":\"bob\"}\n",
          "VirtualClock : ligne de référence exacte (schema, ts, vt_us, seq, level, event, champs)");

    if (!std::getenv("GAGENT_LOG"))
        check(!log.jsonEnabled(), "sink retiré, sans GAGENT_LOG : JSON désactivé");
}

int main()
{
    std::cout << "=== test_clock_random (E0) ===\n";
    test_iso8601();
    test_clocks();
    test_reference_vectors();
    test_rng();
    test_laws();
    test_logger();

    std::cout << "\n=== " << g_ok << " OK, " << g_fail << " FAIL ===\n";
    return g_fail == 0 ? 0 : 1;
}
