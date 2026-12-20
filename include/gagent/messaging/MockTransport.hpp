/*
 * MockTransport.hpp - Transport en mémoire pour les tests unitaires
 *
 * Permet de tester les protocoles FIPA (Request, ContractNet, Subscribe)
 * sans fork, sans ZeroMQ, sans IPC et sans timeouts réels.
 *
 * Usage :
 *
 *   auto bus = std::make_shared<MockBus>();
 *
 *   StubAgent alice; alice.setTransport(std::make_shared<MockTransport>(bus));
 *   StubAgent bob;   bob.setTransport(std::make_shared<MockTransport>(bus));
 *
 *   // Instancier les behaviours directement, les piloter manuellement :
 *   MyInitiator init(&alice, ...);
 *   MyServer    serv(&bob, ...);
 *   init.onStart();  serv.onStart();
 *   init.action();   // envoie REQUEST dans le bus
 *   serv.action();   // reçoit REQUEST, envoie INFORM
 *   init.action();   // reçoit INFORM -> handleInform()
 */

#ifndef GAGENT_MOCKTRANSPORT_HPP_
#define GAGENT_MOCKTRANSPORT_HPP_

#include <gagent/messaging/ITransport.hpp>
#include <condition_variable>
#include <map>
#include <queue>
#include <mutex>
#include <memory>
#include <optional>
#include <thread>

namespace gagent {
namespace messaging {

// -- MockBus -------------------------------------------------------------------
// File d'attente en mémoire partagée entre tous les MockTransport d'un test.

class MockBus {
public:
    /**
     * Dépose <msg> pour <to> : livraison synchrone au rappel enregistré par
     * bindPush() s'il existe (boîte aux lettres d'un agent), sinon en file.
     */
    void deliver(const std::string& to, const ACLMessage& msg) {
        Delivery cb;
        {
            std::unique_lock<std::mutex> lock(mtx_);
            // La file de <to> est en train d'être remise à son rappel
            // (setPush) : un autre fil attend la fin, pour que son message
            // ne passe pas avant ceux qui attendaient déjà.
            auto opening = opening_.find(to);
            if (opening != opening_.end() && opening->second != std::this_thread::get_id())
                opened_.wait(lock, [&] { return opening_.count(to) == 0; });
            auto it = push_.find(to);
            if (it == push_.end()) { queues_[to].push(msg); return; }
            cb = it->second;
        }
        cb(msg);   // hors verrou : le rappel peut renvoyer un message
    }

    /**
     * Enregistre la livraison poussée pour <name>, après avoir remis au
     * rappel les messages déjà en file, dans leur ordre d'arrivée. Pendant
     * cette remise, deliver() vers <name> depuis un autre fil attend : sans
     * cela, son message serait livré avant des messages plus anciens du
     * même expéditeur (un CANCEL avant sa demande). Un message envoyé par le
     * rappel lui-même rejoint la file et passe à son tour.
     */
    void setPush(const std::string& name, Delivery cb) {
        std::unique_lock<std::mutex> lock(mtx_);
        opening_[name] = std::this_thread::get_id();
        for (;;) {
            std::queue<ACLMessage> backlog;
            std::swap(backlog, queues_[name]);
            if (backlog.empty()) break;
            lock.unlock();   // hors verrou : le rappel peut renvoyer un message
            while (!backlog.empty()) { cb(backlog.front()); backlog.pop(); }
            lock.lock();
        }
        push_[name] = std::move(cb);
        opening_.erase(name);
        opened_.notify_all();
    }

    void clearPush(const std::string& name) {
        std::lock_guard<std::mutex> lock(mtx_);
        push_.erase(name);
    }

    std::optional<ACLMessage> poll(const std::string& name) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = queues_.find(name);
        if (it == queues_.end() || it->second.empty()) return std::nullopt;
        ACLMessage msg = it->second.front();
        it->second.pop();
        return msg;
    }

    void clear(const std::string& name) {
        std::lock_guard<std::mutex> lock(mtx_);
        queues_.erase(name);
    }

    /** Nombre de messages en attente pour <name> (utile pour les assertions). */
    int pending(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = queues_.find(name);
        if (it == queues_.end()) return 0;
        return static_cast<int>(it->second.size());
    }

private:
    mutable std::mutex mtx_;
    std::map<std::string, std::queue<ACLMessage>> queues_;
    std::map<std::string, Delivery>               push_;
    std::map<std::string, std::thread::id>        opening_;   // files en cours de remise (setPush)
    std::condition_variable                       opened_;
};

// -- MockTransport -------------------------------------------------------------

class MockTransport : public ITransport {
public:
    explicit MockTransport(std::shared_ptr<MockBus> bus)
        : bus_(std::move(bus)) {}

    /** Enregistre la queue (no-op : le bus crée les queues à la demande). */
    std::string bind(const std::string& name) override {
        return "mock://" + name;
    }

    /** Dépose le message dans la queue du destinataire. */
    bool send(const std::string& to, const ACLMessage& msg) override {
        bus_->deliver(to, msg);
        return true;
    }

    /**
     * Dépile un message de la queue <name>.
     * timeout_ms est ignoré : retourne std::nullopt immédiatement si vide.
     * Les tests doivent piloter l'ordre des appels action() pour garantir
     * qu'un message est présent avant de le recevoir.
     */
    std::optional<ACLMessage> receive(const std::string& name,
                                      int /*timeout_ms*/) override {
        return bus_->poll(name);
    }

    void unlink(const std::string& name) override {
        bus_->clearPush(name);
        bus_->clear(name);
    }

    void flush() override {}

    /** Livraison synchrone : send() appelle directement <deliver>. */
    bool bindPush(const std::string& name, Delivery deliver) override {
        bus_->setPush(name, std::move(deliver));
        return true;
    }

    void unbindPush(const std::string& name) override {
        bus_->clearPush(name);
    }

    /** Accès au bus pour les assertions dans les tests. */
    MockBus& bus() { return *bus_; }

private:
    std::shared_ptr<MockBus> bus_;
};

} // namespace messaging
} // namespace gagent

#endif /* GAGENT_MOCKTRANSPORT_HPP_ */
