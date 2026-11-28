Messaging transport
===================

By default, gAgent carries FIPA ACL messages over **ZeroMQ** (local IPC
or TCP in a cluster). But the FIPA protocols themselves do not know how
messages travel: they go through an abstract interface called
``ITransport``.

This means you can replace ZeroMQ with another mechanism - email, HTTP,
shared memory, or a simple test simulator - without touching your
agents or your protocols.

The ``ITransport`` interface
----------------------------

.. code-block:: cpp

   class ITransport {
   public:
       // Prepares reception for this agent - returns the endpoint
       virtual std::string bind(const std::string& name) = 0;

       // Sends an ACL message to agent <to>
       virtual bool send(const std::string& to, const ACLMessage& msg) = 0;

       // Waits for a message for at most timeout_ms ms (nullopt = timeout)
       virtual std::optional<ACLMessage> receive(const std::string& name,
                                                  int timeout_ms) = 0;

       // Releases the queue of <name>
       virtual void unlink(const std::string& name) = 0;

       // Flushes pending sends
       virtual void flush() = 0;
   };

The default transport: ``ZmqTransport``
---------------------------------------

Without any particular configuration, each agent uses ``ZmqTransport``,
built on ZeroMQ. You have nothing to do - it is transparent.

.. code-block:: cpp

   class MyAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new MyBehaviour(this));
           // ZmqTransport is instantiated automatically
       }
   };

Injecting a custom transport
----------------------------

To change the transport, call ``setTransport()`` **before** ``init()``:

.. code-block:: cpp

   MyAgent agent;
   agent.setTransport(std::make_shared<MyCustomTransport>());
   agent.init();

The protocols (Request, ContractNet, Subscribe-Notify) will
automatically use the injected transport, without any change to their
code.

Writing your own transport
--------------------------

Just implement the 5 methods of the interface. Here is an example of a
**file transport** (one file per agent, for debugging):

.. code-block:: cpp

   #include <gagent/messaging/ITransport.hpp>
   #include <fstream>
   #include <filesystem>
   using namespace gagent::messaging;

   class FileTransport : public ITransport {
   public:
       std::string bind(const std::string& name) override {
           // Creates the queue file if needed
           std::string path = "/tmp/queue_" + name + ".acl";
           std::ofstream(path, std::ios::app); // creates it if missing
           return "file://" + path;
       }

       bool send(const std::string& to, const ACLMessage& msg) override {
           std::ofstream f("/tmp/queue_" + to + ".acl", std::ios::app);
           if (!f) return false;
           f << msg.toString() << "\n---\n";
           return true;
       }

       std::optional<ACLMessage> receive(const std::string& name,
                                          int timeout_ms) override {
           std::string path = "/tmp/queue_" + name + ".acl";
           // Simplified reading - a real transport would handle the timeout
           std::ifstream f(path);
           if (!f) return std::nullopt;
           std::string content, line;
           while (std::getline(f, line)) {
               if (line == "---") break;
               content += line + "\n";
           }
           if (content.empty()) return std::nullopt;
           return ACLMessage::parse(content);
       }

       void unlink(const std::string& name) override {
           std::filesystem::remove("/tmp/queue_" + name + ".acl");
       }

       void flush() override {}
   };

.. note::

   This example is deliberately simplified. A production transport
   should handle concurrency, a real timeout, and I/O errors.

Use case: email transport
-------------------------

For asynchronous agent systems (agents that are not active at the same
time), an email transport can make sense. The FIPA Request protocol
would then work over delays of minutes or hours rather than
milliseconds.

.. code-block:: cpp

   class EmailTransport : public ITransport {
   public:
       EmailTransport(const std::string& smtp_server,
                      const std::string& domain)
           : smtp_(smtp_server), domain_(domain) {}

       std::string bind(const std::string& name) override {
           return name + "@" + domain_;
       }

       bool send(const std::string& to, const ACLMessage& msg) override {
           return smtp_.sendMail(
               to + "@" + domain_,
               "FIPA-ACL",           // subject
               msg.toString()        // body
           );
       }

       std::optional<ACLMessage> receive(const std::string& name,
                                          int timeout_ms) override {
           auto raw = imap_.fetch(name + "@" + domain_, timeout_ms);
           if (!raw) return std::nullopt;
           return ACLMessage::parse(*raw);
       }

       void unlink(const std::string&) override {}
       void flush()                    override {}

   private:
       SmtpClient smtp_;
       ImapClient imap_;
       std::string domain_;
   };

   // Usage:
   MyAgent agent;
   agent.setTransport(
       std::make_shared<EmailTransport>("smtp.example.com", "agents.example.com")
   );
   agent.init();

Adapting timeouts to slow transports
------------------------------------

An email or HTTP transport has latencies of seconds or minutes. The
default protocol timeouts (5-10 seconds) would be too short. Adjust
them in the constructors:

.. code-block:: cpp

   // Request with a 10-minute timeout
   class MyInitiator : public RequestInitiator {
   public:
       MyInitiator(Agent* ag)
           : RequestInitiator(ag, "alice", "bob", "analyse-report",
                              "reports", 600000)  // 10 minutes
       {}
   };

   // ContractNet with 1 hour to collect the offers
   class MyCallForTenders : public ContractNetInitiator {
   public:
       MyCallForTenders(Agent* ag, std::vector<AgentIdentifier> suppliers)
           : ContractNetInitiator(ag, "buyer",
                                  cfp,
                                  suppliers,
                                  3600000,  // 1 h for the proposals
                                  3600000)  // 1 h for the results
       {}
   };

Summary
-------

.. list-table::
   :widths: 30 70
   :header-rows: 1

   * - Item
     - Role
   * - ``ITransport``
     - Abstract interface - 5 methods to implement
   * - ``ZmqTransport``
     - ZeroMQ implementation (default, transparent)
   * - ``MockTransport``
     - In-memory transport for unit tests (see :doc:`tests_mock`)
   * - ``setTransport()``
     - Injects a transport before ``init()``
   * - ``transport()``
     - Accesses the transport from a behaviour
