/*
 * SimTransport.hpp - Transport simulé : délai, perte, ordre, graine
 *
 * Utilisé par SimExecutor (temps virtuel, un thread). Chaque send() :
 *   1. trace acl_send ;
 *   2. tire, dans le flux aléatoire propre au lien 'émetteur->destinataire',
 *      d'abord la perte puis le délai (toujours les deux : le nombre de
 *      tirages par message est fixe, changer la perte ne décale pas les
 *      délais) ;
 *   3. perdu : trace acl_drop (raison sim_loss) ; sinon, planifie la
 *      livraison à now() + délai - avec fifo, jamais avant la livraison
 *      précédente du même lien (comme ZeroMQ sur TCP).
 * À la livraison : acl_recv puis remise à la boîte aux lettres ; un nom
 * inconnu à cet instant donne acl_drop (raison no_such_agent).
 *
 * Reproductibilité : flux d'un lien = Rng::derive(graine, "from->to") ;
 * ajouter un lien ou un agent ne change pas les tirages des autres.
 */

#ifndef GAGENT_SIMTRANSPORT_HPP_
#define GAGENT_SIMTRANSPORT_HPP_

#include <gagent/messaging/ITransport.hpp>
#include <gagent/random/Laws.hpp>
#include <gagent/random/Random.hpp>
#include <gagent/time/Clock.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>

namespace gagent {
namespace messaging {

/** Modèle d'un lien simulé. */
struct LinkModel {
    laws::DelayLaw delay = laws::constant(time::Duration(0));
    double         loss  = 0.0;    ///< probabilité de perte, indépendante par message
    bool           fifo  = true;   ///< livraison dans l'ordre d'envoi sur le lien
};

/** Ce dont SimTransport a besoin d'un ordonnanceur à événements discrets. */
class IEventScheduler {
public:
    virtual ~IEventScheduler() = default;
    virtual time::TimePoint now() const = 0;
    /** Exécute <fn> à l'instant <at> (ordre total : instant, puis ordre d'appel). */
    virtual void schedule(time::TimePoint at, std::function<void()> fn) = 0;
};

class SimTransport : public ITransport {
public:
    SimTransport(IEventScheduler& sched, std::uint64_t seed, LinkModel default_link = {});

    void setDefaultLink(LinkModel m) { default_ = std::move(m); }
    /** Modèle propre au lien from -> to (prioritaire sur le modèle par défaut). */
    void setLink(const std::string& from, const std::string& to, LinkModel m);

    struct Stats {
        std::uint64_t sent      = 0;
        std::uint64_t delivered = 0;
        std::uint64_t dropped   = 0;   ///< pertes simulées + destinataires inconnus
    };
    Stats stats() const { return stats_; }

    // ITransport
    std::string bind(const std::string& name) override { return "sim://" + name; }
    bool send(const std::string& to, const ACLMessage& msg) override;
    std::optional<ACLMessage> receive(const std::string&, int) override { return std::nullopt; }
    void unlink(const std::string& name) override { endpoints_.erase(name); }
    void flush() override {}
    bool bindPush(const std::string& name, Delivery d) override;
    void unbindPush(const std::string& name) override { endpoints_.erase(name); }

private:
    struct Link {
        random::Rng     rng;
        time::TimePoint last_delivery{};
    };

    Link&            link(const std::string& from, const std::string& to);
    const LinkModel& model(const std::string& from, const std::string& to) const;
    void             deliver(const std::string& to, const ACLMessage& msg);

    IEventScheduler&                                       sched_;
    std::uint64_t                                          seed_;
    LinkModel                                              default_;
    std::map<std::pair<std::string, std::string>, LinkModel> models_;
    std::map<std::pair<std::string, std::string>, Link>      links_;
    std::map<std::string, Delivery>                        endpoints_;
    Stats                                                  stats_;
    std::uint64_t                                          next_message_ = 0;
};

} // namespace messaging
} // namespace gagent

#endif /* GAGENT_SIMTRANSPORT_HPP_ */
