/*
 * CvWait.hpp — Attente à échéance sur std::condition_variable, compatible
 *              ThreadSanitizer
 *
 * Avec glibc >= 2.30, libstdc++ implémente wait_until / wait_for sur
 * steady_clock par pthread_cond_clockwait. Le ThreadSanitizer de GCC 11
 * n'intercepte pas cette fonction : il ne voit pas le mutex relâché pendant
 * l'attente et signale de faux « double lock » et de fausses courses.
 * Dans un build TSan (__SANITIZE_THREAD__), on attend donc sur system_clock
 * (pthread_cond_timedwait, intercepté). Hors TSan : steady_clock, inchangé.
 */

#ifndef GAGENT_UTILS_CVWAIT_HPP_
#define GAGENT_UTILS_CVWAIT_HPP_

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace gagent {
namespace detail {

template <class Pred>
bool cvWaitUntil(std::condition_variable& cv, std::unique_lock<std::mutex>& lk,
                 std::chrono::steady_clock::time_point deadline, Pred pred)
{
#if defined(__SANITIZE_THREAD__)
    while (!pred()) {
        auto left = deadline - std::chrono::steady_clock::now();
        if (left <= std::chrono::steady_clock::duration::zero()) return pred();
        cv.wait_until(lk, std::chrono::system_clock::now()
            + std::chrono::duration_cast<std::chrono::system_clock::duration>(left));
    }
    return true;
#else
    return cv.wait_until(lk, deadline, pred);
#endif
}

template <class Rep, class Period, class Pred>
bool cvWaitFor(std::condition_variable& cv, std::unique_lock<std::mutex>& lk,
               std::chrono::duration<Rep, Period> d, Pred pred)
{
    return cvWaitUntil(cv, lk, std::chrono::steady_clock::now()
        + std::chrono::duration_cast<std::chrono::steady_clock::duration>(d), pred);
}

} // namespace detail
} // namespace gagent

#endif /* GAGENT_UTILS_CVWAIT_HPP_ */
