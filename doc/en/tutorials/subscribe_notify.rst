9 - The Subscribe-Notify protocol
=================================

The **Subscribe-Notify** protocol is the **subscription and
notification** protocol. It meets a very common need: being told
automatically every time an event happens, without having to ask each
time.

The logic of the protocol
-------------------------

Think of a newsletter: you subscribe once, and you automatically
receive each new article without asking for it. This is exactly how
Subscribe-Notify works.

A **subscriber** agent tells a **publisher** agent "let me know every
time something changes". The publisher then sends automatic
notifications to all its subscribers, at each event.

.. figure:: /figures/seq-subscribe.svg
   :align: center

What sets this protocol apart from the others: **the conversation does
not end after a single exchange**. The publisher keeps sending
notifications until the subscriber sends a ``CANCEL``.

Several subscribers at once
~~~~~~~~~~~~~~~~~~~~~~~~~~~

A publisher can have several subscribers at the same time. Each call to
``notify()`` sends a notification to all active subscribers.

.. figure:: /figures/subscribe-multi.svg
   :align: center

The two roles
-------------

- **The subscriber** (``SubscribeInitiator``) - subscribes, receives the
  notifications, can unsubscribe
- **The publisher** (``SubscribeParticipant``) - manages subscriptions,
  publishes notifications when the state changes

The subscriber - ``SubscribeInitiator``
---------------------------------------

The subscriber automatically handles sending the ``SUBSCRIBE``, waiting
for the ``AGREE``, and receiving notifications. You only implement the
methods you care about.

**Constructor:**

.. code-block:: cpp

   SubscribeInitiator(ag, "my-name", "publisher", "topic", "ontology", timeout_ms)
   //                 |    |          |            |        |           |
   //                 |    |          |            |        |           + delay to receive the AGREE
   //                 |    |          |            |        + optional
   //                 |    |          |            + subscription topic (content of the SUBSCRIBE)
   //                 |    |          + name of the publisher
   //                 |    + your name
   //                 + this

**Methods to override:**

.. list-table::
   :widths: 35 15 50
   :header-rows: 1

   * - Method
     - Required
     - Called when...
   * - ``handleNotify(msg)``
     - No
     - A notification arrives - ``msg`` contains the published value
   * - ``handleRefuse(msg)``
     - No
     - The publisher refused the subscription
   * - ``shouldCancel()``
     - No
     - Called periodically - return ``true`` to unsubscribe

**Example - monitoring the temperature of a sensor:**

.. code-block:: cpp

   #include <gagent/protocols/SubscribeNotify.hpp>
   using namespace gagent::protocols;

   class TemperatureMonitoring : public SubscribeInitiator {
       int  notifications_received_ = 0;
   public:
       TemperatureMonitoring(Agent* ag)
           : SubscribeInitiator(
               ag,
               "monitor",     // my name
               "sensor",      // the publisher I subscribe to
               "temperature", // the topic I am interested in
               "weather"      // ontology
             )
       {}

       void handleNotify(const ACLMessage& msg) override {
           std::cout << "[Monitor] Temperature: "
                     << msg.getContent() << "°C" << std::endl;
           notifications_received_++;
       }

       void handleRefuse(const ACLMessage& msg) override {
           std::cout << "[Monitor] Subscription refused: "
                     << msg.getContent() << std::endl;
       }

       // Unsubscribe after 5 notifications
       bool shouldCancel() override {
           return notifications_received_ >= 5;
       }
   };

The publisher - ``SubscribeParticipant``
----------------------------------------

The publisher manages the list of subscribers and sends the
notifications. You implement ``handleSubscribe()`` to decide whether to
accept or refuse a subscription, then call ``notify()`` when the state
changes.

**Methods to override:**

.. list-table::
   :widths: 35 15 50
   :header-rows: 1

   * - Method
     - Required
     - Role
   * - ``handleSubscribe(msg)``
     - No
     - Return ``true`` to accept, ``false`` to refuse
   * - ``handleCancel(subscriber)``
     - No
     - Called when a subscriber unsubscribes - return a last message (or ``""`` for none)

**Available methods:**

.. list-table::
   :widths: 35 65
   :header-rows: 1

   * - Method
     - Role
   * - ``notify(content)``
     - Sends a notification to **all** active subscribers
   * - ``notifyOne(name, content)``
     - Sends a notification to **a single** subscriber
   * - ``subscriberCount()``
     - Returns the number of active subscribers

**Example - a sensor that publishes the temperature every second:**

.. code-block:: cpp

   class TemperatureSensor : public SubscribeParticipant {
       int value_ = 20;
   public:
       TemperatureSensor(Agent* ag)
           : SubscribeParticipant(ag, "sensor")
       {}

       bool handleSubscribe(const ACLMessage& msg) override {
           std::cout << "[Sensor] New subscriber: "
                     << msg.getSender().name << std::endl;
           return true;  // accept every subscription
       }

       std::string handleCancel(const std::string& subscriber) override {
           std::cout << "[Sensor] " << subscriber
                     << " unsubscribed." << std::endl;
           return "";  // no last message
       }

       void action() override {
           // Handle incoming subscriptions/cancellations
           SubscribeParticipant::action();

           // Publish a new value every second
           if (subscriberCount() > 0) {
               value_++;
               notify(std::to_string(value_));
           }

           block(std::chrono::seconds(1));
       }
   };

.. note::

   In this example, ``action()`` first calls
   ``SubscribeParticipant::action()`` to handle new subscriptions, then
   publishes the notification. This is how you combine subscription
   management with your own publishing logic.

Refusing a subscription
-----------------------

Simply return ``false`` in ``handleSubscribe()``:

.. code-block:: cpp

   bool handleSubscribe(const ACLMessage& msg) override {
       if (/* condition */) {
           return false;  // the subscriber will receive a REFUSE
       }
       return true;
   }

Complete example
----------------

.. code-block:: cpp

   #include <gagent/core/Agent.hpp>
   #include <gagent/core/Behaviour.hpp>
   #include <gagent/core/AgentCore.hpp>
   #include <gagent/protocols/SubscribeNotify.hpp>
   #include <iostream>

   using namespace gagent;
   using namespace gagent::protocols;

   // -- The sensor: publishes the temperature every second -------------------

   class SensorBehaviour : public SubscribeParticipant {
       int temp_ = 20;
   public:
       SensorBehaviour(Agent* ag) : SubscribeParticipant(ag, "sensor") {}

       bool handleSubscribe(const ACLMessage& msg) override {
           std::cout << "[Sensor] " << msg.getSender().name
                     << " subscribed." << std::endl;
           return true;
       }

       void action() override {
           SubscribeParticipant::action();  // handle subscriptions/cancellations

           if (subscriberCount() > 0) {
               temp_++;
               notify(std::to_string(temp_));
           }
           block(std::chrono::seconds(1));
       }
   };

   class SensorAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new SensorBehaviour(this));
       }
   };

   // -- The monitor: subscribes, prints 5 notifications, then unsubscribes ---

   class MonitorBehaviour : public SubscribeInitiator {
       int count_ = 0;
   public:
       MonitorBehaviour(Agent* ag)
           : SubscribeInitiator(ag, "monitor", "sensor", "temperature") {}

       void handleNotify(const ACLMessage& msg) override {
           std::cout << "[Monitor] Temperature: "
                     << msg.getContent() << "°C" << std::endl;
           count_++;
       }

       bool shouldCancel() override { return count_ >= 5; }
   };

   class MonitorAgent : public Agent {
   public:
       void setup() override {
           addBehaviour(new MonitorBehaviour(this));
       }
   };

   // -- main -----------------------------------------------------------------

   int main() {
       AgentCore::initAgentSystem();

       SensorAgent  sensor;
       MonitorAgent monitor;

       sensor.init();
       monitor.init();

       AgentCore::syncAgentSystem();  // waits until all agents have finished
       return 0;
   }

Output:

.. code-block:: text

   [Sensor] monitor subscribed.
   [Monitor] Temperature: 21°C
   [Monitor] Temperature: 22°C
   [Monitor] Temperature: 23°C
   [Monitor] Temperature: 24°C
   [Monitor] Temperature: 25°C

Summary
-------

.. list-table::
   :widths: 35 65
   :header-rows: 1

   * - Item
     - Role
   * - ``SubscribeInitiator``
     - Subscribes, receives the notifications, can unsubscribe
   * - ``SubscribeParticipant``
     - Manages subscriptions, publishes notifications
   * - ``handleNotify(msg)``
     - Subscriber side - called for each notification received
   * - ``shouldCancel()``
     - Subscriber side - return ``true`` to unsubscribe
   * - ``handleSubscribe(msg)``
     - Publisher side - accept (``true``) or refuse (``false``) a subscription
   * - ``notify(content)``
     - Publisher side - send a notification to all subscribers
   * - ``subscriberCount()``
     - Publisher side - number of active subscribers
