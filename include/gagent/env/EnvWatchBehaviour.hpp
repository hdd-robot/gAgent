/*
 * EnvWatchBehaviour.hpp - être prévenu des changements de l'environnement
 *
 * Un behaviour qui dort (block()) tant que rien n'arrive, et dont onEvent()
 * reçoit, dans la boucle de l'agent comme tout behaviour, chaque événement
 * de l'environnement qui passe son filtre : entrée créée, modifiée, effacée
 * ou expirée, et messages du canal de diffusion.
 *
 *   class Vigie : public EnvWatchBehaviour {
 *   public:
 *       Vigie(Agent* ag) : EnvWatchBehaviour(ag, filtre()) {}
 *       static platform::EnvFilter filtre() {
 *           platform::EnvFilter f;
 *           f.type = "object";
 *           f.keys = {"pos"};
 *           return f;
 *       }
 *       void onEvent(const EnvEvent& ev) override {
 *           if (ev.kind != "updated") return;
 *           // Clé ajoutée ou retirée : absente de old_values ou de new_values.
 *           auto o = ev.old_values.find("pos");
 *           auto n = ev.new_values.find("pos");
 *           std::cout << ev.id << " : pos "
 *                     << (o != ev.old_values.end() ? o->second : "(absente)") << " -> "
 *                     << (n != ev.new_values.end() ? n->second : "(retirée)")
 *                     << " (par " << ev.author << ")\n";
 *       }
 *   };
 *
 * Mode::Once : s'arrête après le premier événement ; Mode::Always : jusqu'à
 * la fin de l'agent. Les événements arrivent dans l'ordre du numéro de
 * version global, le même pour tous les agents ; un événement manqué est
 * rattrapé (voir EnvSubscription).
 *
 * Un thread par behaviour attend les événements (sans consommer de
 * processeur) et réveille l'agent ; onEvent() s'exécute dans le thread de
 * l'agent. L'abonnement est pris dans onStart() : une écriture faite après
 * est vue. Le thread s'arrête à onEnd() ou à l'arrêt de l'agent. Refusé
 * sous SimExecutor (pas de thread). Au-delà de 10 000 événements en
 * attente (agent suspendu), la file est vidée et remplacée par un "reset".
 * Repris (état de FSM, séquence relancée), un watcher Once attend un
 * nouvel événement.
 */

#ifndef GAGENT_ENVWATCHBEHAVIOUR_HPP_
#define GAGENT_ENVWATCHBEHAVIOUR_HPP_

#include <gagent/core/Behaviour.hpp>
#include <gagent/platform/EnvClient.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gagent {

/** Un événement de l'environnement. */
struct EnvEvent {
    std::string   kind;     // created, updated, deleted, expired, broadcast, reset
    std::string   id;       // entrée concernée (vide pour broadcast, reset)
    std::string   type;
    std::string   author;   // auteur de l'écriture ("env" pour une expiration)
    std::uint64_t version = 0;
    std::int64_t  time_ms = 0;
    std::vector<std::string> changed;              // clés changées
    std::map<std::string, std::string> old_values; // avant (texte ; JSON si non texte)
    std::map<std::string, std::string> new_values; // après
    std::string   content;  // broadcast : le message (texte ; JSON si non texte)
    std::string   json;     // l'événement complet, en JSON
};

class EnvWatchBehaviour : public Behaviour {
public:
    enum class Mode { Once, Always };

    explicit EnvWatchBehaviour(Agent* ag,
                               platform::EnvFilter filter = platform::EnvFilter(),
                               Mode mode = Mode::Always);
    EnvWatchBehaviour(Agent* ag, platform::EnvFilter filter, Mode mode,
                      platform::EnvAddress addr);
    ~EnvWatchBehaviour() override;

    /** Appelé dans la boucle de l'agent, un événement à la fois. */
    virtual void onEvent(const EnvEvent& ev) = 0;

    /** Se retirer du canal de diffusion (false), ou y revenir (true). */
    void setBroadcasts(bool on);

    /** Événements reçus par onEvent(). */
    std::uint64_t received() const;

    void onStart() override;
    void onEnd() override;
    void action() final;
    bool done() final;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace gagent

#endif /* GAGENT_ENVWATCHBEHAVIOUR_HPP_ */
