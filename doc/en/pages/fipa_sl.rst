FIPA-SL content language
========================

``fipa-sl`` is the FIPA content language (SC00008I): propositions, actions and
value expressions, written between parentheses. gAgent reads a subset of it,
prints it, and refuses by itself whatever falls outside.

.. code-block:: cpp

   #include <gagent/content/SL.hpp>

   using namespace gagent;

Everything lives in the ``gagent::sl`` namespace.

.. important::

   gAgent follows the **syntax** of FIPA-SL, not its **semantics**. It checks
   that a content is well written and gives its tree. It computes neither
   feasibility preconditions nor rational effect, does no reasoning and does
   not check that a variable is bound: the meaning of a predicate or of an
   action is up to your code.

.. note::

   Diagnostics are in French, like the rest of the library's messages. The
   ``code`` and ``construct`` fields are stable keywords meant for programs.

In short
--------

.. code-block:: cpp

   class Blocs : public protocols::QueryParticipant {
   public:
       Blocs(Agent* ag) : QueryParticipant(ag, "bob") {}
       ACLMessage handleQuery(const ACLMessage& q) override {
           // The content is already checked: it is inside the subset.
           auto e = sl::single(q.getContent());
           if (!e || e->kind != sl::Node::Kind::All)
               return q.createReply(ACLMessage::Performative::REFUSE);
           return answer(q, sl::answerRef(*e, sl::set({sl::symbol("a"), sl::symbol("b")})));
       }
   };

   class Bob : public Agent {
       void setup() override {
           languages().add(sl::language());        // bob understands fipa-sl
           addBehaviour(new Blocs(this));
       }
   };

A query ``((all ?x (on ?x table)))`` gets
``((= (all ?x (on ?x table)) (set a b)))``. A query
``((forall ?x (on ?x table)))`` gets ``NOT_UNDERSTOOD`` and ``handleQuery()`` is
not called.

A content is a sequence of expressions
--------------------------------------

The content of a message is one pair of parentheses holding one or more
expressions: propositions, actions or referential expressions.

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Content
     - What it says
   * - ``((on a table))``
     - one proposition: ``(on a table)``
   * - ``(door-open)``
     - one proposition: the symbol ``door-open``
   * - ``((on a table) (on b a))``
     - two propositions
   * - ``(on a table)``
     - **three** propositions: ``on``, ``a`` and ``table``

The last line is the classic trap: the outer parentheses belong to the content,
not to the predicate. When the slip is visible (``(all ?x (p ?x))``,
``(= a b)``, ``(not p)``), the refusal says so.

Accepted subset
---------------

.. list-table::
   :header-rows: 1
   :widths: 10 38 52

   * - Level
     - Construct
     - Example
   * - SL0
     - atomic proposition
     - ``door-open``, ``(on a table)``, ``true``, ``false``
   * - SL0
     - action
     - ``(action bob (open door))``
   * - SL0
     - ``done``, ``result``
     - ``(done (action bob (open door)))``, ``(result (f a) 3)``
   * - SL0
     - functional term with arguments
     - ``(pos 1 2)``, ``(f)``
   * - SL0
     - functional term with named parameters
     - ``(move :from a :to b)``
   * - SL0
     - ``agent-identifier``
     - ``(agent-identifier :name bob :addresses (sequence tcp://h:1))``
   * - SL0
     - ``set``, ``sequence``
     - ``(set a b)``, ``(sequence 1 2 3)``, ``(set)``
   * - SL0
     - constants
     - ``table``, ``"two words"``, ``12``, ``-1.5e3``, ``20261219T101500000Z``
   * - SL1
     - ``not``, ``and``, ``or``
     - ``(and (on a b) (not (on b c)))``
   * - SL2
     - ``iota``, ``all``, ``any``
     - ``(all ?x (on ?x table))``
   * - SL2
     - equality ``=``
     - ``(= (all ?x (on ?x table)) (set a b))``
   * - SL2
     - variables
     - ``?x``, ``?block-1``

Details:

- ``and`` and ``or`` take **two** formulas, ``not`` one, as in the standard.
- ``done`` takes one action and nothing else.
- ``iota``, ``all`` and ``any`` take a term (often a variable, or
  ``(sequence ?x ?y)``) then a formula. They can be an expression of the
  content, or stand wherever a term is expected.
- A functional term has arguments or named parameters, not both; a parameter
  name is not repeated. A predicate has no named parameters.
- ``agent-identifier`` requires ``:name`` (a word or a string); ``:addresses``
  is a ``sequence`` of words or strings, ``:resolvers`` a ``sequence`` of
  ``agent-identifier``; any other parameter starts with ``:X-``.
- The agent of an action is any term: ``bob`` will do.

Words, strings, numbers
~~~~~~~~~~~~~~~~~~~~~~~

- **Word**: a run of bytes with no space or parenthesis, not starting with
  ``#``, a digit, ``:``, ``-``, ``?`` or ``"``. ``tcp://h:1``, ``a.b``, ``<=``
  and ``état`` are words.
- **String**: between double quotes. The only escape is ``\"``; any other
  ``\`` is kept as it is, and a line break is written as it is. The
  byte-length form ``#5"hello`` (five bytes after the quote) is read too.
- **Integer**: ``12``, ``-3``, ``+7``, ``0x1F``. **Float**: ``1.5``, ``.5``,
  ``3.``, ``1e10``, ``-2.5E-3``. **Date**: ``20261219T101500000``, optionally
  followed by a letter (``Z``) and preceded by a sign for a duration.
- **Variable**: ``?`` then a name. **Parameter**: ``:`` then a name.
- A predicate, proposition or function symbol is a word or a string:
  ``("is open" door)``.
- Reserved words (``action``, ``done``, ``result``, ``=``, ``not``, ``and``,
  ``or``, ``iota``, ``all``, ``any``, ``set``, ``sequence``, ``true``, ``false``
  and those of the next table) cannot be a predicate or function symbol, unless
  quoted: ``("and" a b)``. Where a term is expected, a bare reserved word is a
  constant like any other: ``(vote B)``.
- Spaces, tabs and line ends separate; there are no comments. Bytes are not
  interpreted: UTF-8 text goes through unchanged.

Refused for now
---------------

These FIPA-SL constructs are recognised and refused, with the code
``unsupported`` and their name:

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Construct
     - What it is
   * - ``forall``, ``exists``
     - quantifiers
   * - ``implies``, ``equiv``
     - SL2 connectives
   * - ``B``, ``U``, ``I``, ``PG``
     - modal operators: belief, uncertainty, intention, persistent goal
   * - ``;``, ``|``
     - sequence of actions, choice between actions
   * - ``feasible``
     - feasible action
   * - ``(done action formula)``
     - ``done`` followed by a formula

For instance ("quantifier forall not supported yet") ::

   unsupported forall, ligne 1, colonne 3 : quantificateur forall pas encore pris en charge

Reading and printing
--------------------

.. code-block:: cpp

   sl::Parsed r = sl::parse("((on a table) (not (on b a)))");
   if (!r) {
       std::cerr << r.error->toString() << "\n";
   } else {
       for (const sl::Node& e : r.expressions)
           std::cout << sl::print(e) << "\n";            // (on a table), then (not (on b a))
       std::cout << sl::print(r.expressions) << "\n";    // the whole content
   }

``parse()`` does not throw. On refusal, ``expressions`` is empty and ``error``
holds:

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Field
     - Content
   * - ``code``
     - ``syntax`` (malformed text), ``unsupported`` (a construct of the table
       above), ``too-large`` or ``too-deep`` (see `Limits`_)
   * - ``construct``
     - with ``unsupported``: the construct (``forall``, ``B``, ``;``...)
   * - ``line``, ``column``
     - position, from 1; the column counts bytes
   * - ``message``
     - the reason, in plain words
   * - ``toString()``
     - all of it: ``code [construct], ligne L, colonne C : message``

The tree
~~~~~~~~

A single copyable type, ``sl::Node``: ``kind``, ``text``, ``children``, and
``names`` for named parameters. ``line`` and ``column`` give its place in the
text read.

.. list-table::
   :header-rows: 1
   :widths: 22 30 48

   * - ``kind``
     - Text
     - Fields
   * - ``Symbol``
     - ``table``
     - ``text``
   * - ``String``
     - ``"two words"``
     - ``text``: the value, without quotes or escapes
   * - ``Integer``, ``Float``, ``DateTime``
     - ``12``, ``1.5``, ``20261219T101500000Z``
     - ``text`` as written; ``asInteger()``, ``asNumber()``
   * - ``Variable``
     - ``?x``
     - ``text``: ``x``
   * - ``Set``, ``Sequence``
     - ``(set a b)``
     - ``children``
   * - ``Function``
     - ``(pos 1 2)``, ``(move :from a :to b)``
     - ``text`` the symbol, ``children``; with named parameters, ``names[i]``
       names ``children[i]``, and ``param("from")`` returns the value
   * - ``Action``
     - ``(action bob (open door))``
     - ``children[0]`` the agent, ``children[1]`` the term
   * - ``True``, ``False``
     - ``true``
     -
   * - ``Atom``
     - ``door-open``, ``(on a table)``
     - ``text`` the symbol, ``children`` the terms
   * - ``Equals``, ``Result``
     - ``(= a b)``
     - two ``children``
   * - ``Done``
     - ``(done (action ...))``
     - ``children[0]`` the action
   * - ``Not``, ``And``, ``Or``
     - ``(and p q)``
     - one or two formulas
   * - ``Iota``, ``All``, ``Any``
     - ``(all ?x (p ?x))``
     - ``children[0]`` the term, ``children[1]`` the formula

``isTerm()``, ``isFormula()`` and ``isIdentifying()`` tell which family a node
belongs to. Two trees are equal (``==``) when they have the same shape;
positions do not count. ``sl::asAgent(node)`` returns the ``AgentIdentifier``
of an ``(agent-identifier ...)`` term.

Canonical form
~~~~~~~~~~~~~~

``print()`` always writes the same form:

- one space between two elements, none after ``(`` or before ``)``;
- words, numbers and dates as they were read (``+7`` stays ``+7``, ``0x1F``
  stays ``0x1F``);
- named parameters in their order;
- strings between double quotes, with ``\"`` as the only escape; a string
  ending with ``\`` is written in the byte-length form ``#n"bytes``, the only
  one that reads back identically;
- a predicate, proposition or function symbol without quotes when it is a
  non-reserved word, quoted otherwise; a constant keeps its quotes (``"a"``
  stays a string).

Reading a canonical text then printing it gives the same text back, byte for
byte. For any tree, reading the printed text then printing it gives the same
text again.

Limits
------

.. code-block:: cpp

   sl::Limits limits;
   limits.max_bytes = 4096;     // default: 65536 bytes
   limits.max_depth = 16;       // default: 64 nested parentheses
   sl::Parsed r = sl::parse(text, limits);

A longer content is refused before being read (``too-large``); a more deeply
nested one is refused at the parenthesis too many (``too-deep``). The
parentheses of the content count: ``((p (f a)))`` has a depth of 3. The reader
is recursive, with a call depth equal to that of the parentheses: keep
``max_depth`` modest.

Building
--------

.. code-block:: cpp

   using namespace gagent::sl;

   Node on  = atom("on", {variable("x"), symbol("table")});       // (on ?x table)
   Node q   = all(variable("x"), on);                             // (all ?x (on ?x table))
   Node act = action(agent(AgentIdentifier("bob")),
                     function("move", {{"from", symbol("a")}, {"to", symbol("b")}}));
   Node f   = conjunction(done(act), negation(atom("door-open")));

   std::string content = print(std::vector<Node>{f});
   // ((and (done (action (agent-identifier :name bob) (move :from a :to b))) (not door-open)))

.. list-table::
   :header-rows: 1
   :widths: 50 50

   * - Function
     - Text
   * - ``symbol("a")``, ``string("two words")``
     - ``a``, ``"two words"``
   * - ``integer(12)``, ``real(1.5)``
     - ``12``, ``1.5``
   * - ``variable("x")``
     - ``?x``
   * - ``set({...})``, ``sequence({...})``
     - ``(set ...)``, ``(sequence ...)``
   * - ``function("f", {terms})``
     - ``(f a b)``
   * - ``function("f", {{"name", term}, ...})``
     - ``(f :name a)``
   * - ``action(agent, term)``, ``agent(aid)``
     - ``(action ...)``, ``(agent-identifier :name ...)``
   * - ``atom("p")``, ``atom("p", {terms})``, ``truth(true)``
     - ``p``, ``(p a)``, ``true``
   * - ``equals(a, b)``, ``result(a, b)``, ``done(action)``
     - ``(= a b)``, ``(result a b)``, ``(done ...)``
   * - ``negation(f)``, ``conjunction(f, g)``, ``disjunction(f, g)``
     - ``(not f)``, ``(and f g)``, ``(or f g)``
   * - ``iota(t, f)``, ``all(t, f)``, ``any(t, f)``
     - ``(iota ?x f)``...

A symbol that is not a word (``symbol("two words")``) is printed between
quotes. These functions do not check where a node is used (a formula passed as
a term): read the text back with ``parse()`` when in doubt.

With the Query protocol
-----------------------

The :doc:`Query <protocols>` protocol imposes no language. These functions
write and read the usual FIPA-SL contents:

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Function
     - Role
   * - ``queryIf(p)``
     - content of a ``QUERY_IF``: ``((open door))``
   * - ``answerIf(p, value)``
     - answer: ``((open door))``, or ``((not (open door)))``
   * - ``readAnswerIf(content, p)``
     - ``true``, ``false``, or ``nullopt`` if the content is about something else
   * - ``queryRef(e)``
     - content of a ``QUERY_REF``: ``((all ?x (on ?x table)))``
   * - ``answerRef(e, value)``
     - answer: ``((= (all ?x (on ?x table)) (set a b)))``
   * - ``readAnswerRef(content)``
     - the expression and its value, or ``nullopt``
   * - ``single(content)``
     - the only expression of a content, or ``nullopt``

On the asking side, ``prepareRequest()`` writes the language into the message:

.. code-block:: cpp

   class Question : public protocols::QueryInitiator {
   public:
       Question(Agent* ag)
           : QueryInitiator(ag, "alice", "bob", ACLMessage::Performative::QUERY_REF,
                            sl::queryRef(sl::all(sl::variable("x"),
                                sl::atom("on", {sl::variable("x"), sl::symbol("table")})))) {}

       void prepareRequest(ACLMessage& q) override { q.setLanguage(sl::FIPA_SL); }

       void handleInform(const ACLMessage& m) override {
           if (auto a = sl::readAnswerRef(m.getContent()))
               for (const sl::Node& block : a->value.children)
                   std::cout << block.text << "\n";              // a, then b
       }
       void handleNotUnderstood(const ACLMessage& m) override {
           std::cerr << m.getContent() << "\n";                  // (invalid-content ...)
       }
   };

On the answering side, ``createReply()`` and ``answer()`` carry over the
language of the query: the answer is labelled ``fipa-sl``.

Automatic refusal
-----------------

``languages().add(sl::language())`` adds ``fipa-sl`` to the agent's language
registry (see "Content languages" in :doc:`protocols`). From then on, the
participants of every protocol answer ``NOT_UNDERSTOOD`` to a ``fipa-sl``
content outside the subset, without calling your code ::

   (invalid-content unsupported B, ligne 1, colonne 3 : opérateur modal B pas encore pris en charge)

Your own limits are given when registering:

.. code-block:: cpp

   sl::Limits limits;
   limits.max_bytes = 4096;
   languages().add(sl::language(limits));        // in setup()

Nothing is registered by default: an agent that does not add the language keeps
receiving any content labelled ``fipa-sl`` as it is, free text included.

Examples file
-------------

``tests/data/fipa-sl/examples.txt`` gathers more than two hundred contents,
accepted and refused: every construct, every refusal, the limits, the escapes.
``tests/test_fipa_sl.cpp`` runs them all. The file is read line by line from
any language: another program can take it as it is to check that the contents
it writes or reads stay inside the subset. Its comments are in French.

.. code-block:: text

   # Deux symboles de proposition, pas p appliqué à a.
   case proposition-symbols
   accept
   | (p a)

   case counted-string
   accept
   | ((say #5"hello))
   > ((say "hello"))

   case forall
   refuse unsupported forall
   at 1:3
   | ((forall ?x (p ?x)))

   case depth-limit-3-over
   refuse too-deep
   limits depth=3
   at 1:8
   | ((p (f (g a))))

.. list-table::
   :header-rows: 1
   :widths: 32 68

   * - Line
     - Meaning
   * - ``# ...``, empty line
     - ignored
   * - ``case <name>``
     - starts a case; unique name, no space
   * - ``accept``
     - the content is accepted
   * - ``refuse <code> [<construct>]``
     - the content is refused, with this code; with ``unsupported``, the
       construct at fault
   * - ``limits depth=N bytes=N``
     - optional: limits for this case; otherwise the defaults
   * - ``at L:C``
     - optional: position of the error according to gAgent
   * - ``| text``
     - one line of the content; several lines are joined by a line feed;
       ``|`` alone is an empty line
   * - ``> text``
     - optional: the canonical text, when it differs from the content

Without a ``>`` line, an accepted content is already canonical: read then
printed, it gives the same text back.
