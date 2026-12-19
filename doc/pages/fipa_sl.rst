Langue de contenu FIPA-SL
=========================

``fipa-sl`` est la langue de contenu de FIPA (SC00008I) : des propositions, des
actions et des expressions à valeur, écrites entre parenthèses. gAgent la lit en
entier (SL0, SL1 et SL2), l'imprime, et refuse de lui-même un contenu mal formé
ou au-dessus du niveau que vous choisissez.

.. code-block:: cpp

   #include <gagent/content/SL.hpp>

   using namespace gagent;

Tout est dans l'espace de noms ``gagent::sl``.

.. important::

   C'est la **syntaxe** de FIPA-SL qui est suivie, pas sa **sémantique**.
   gAgent vérifie qu'un contenu est bien écrit et en donne l'arbre. Il ne
   calcule ni conditions de faisabilité ni effet rationnel, ne raisonne pas et
   ne vérifie pas qu'une variable est liée : le sens d'un prédicat ou d'une
   action reste l'affaire de votre code.

En bref
-------

.. code-block:: cpp

   class Blocs : public protocols::QueryParticipant {
   public:
       Blocs(Agent* ag) : QueryParticipant(ag, "bob") {}
       ACLMessage handleQuery(const ACLMessage& q) override {
           // Le contenu est déjà vérifié : il est bien formé.
           auto e = sl::single(q.getContent());
           if (!e || e->kind != sl::Node::Kind::All)
               return q.createReply(ACLMessage::Performative::REFUSE);
           return answer(q, sl::answerRef(*e, sl::set({sl::symbol("a"), sl::symbol("b")})));
       }
   };

   class Bob : public Agent {
       void setup() override {
           languages().add(sl::language());        // bob comprend fipa-sl
           addBehaviour(new Blocs(this));
       }
   };

Une question ``((all ?x (on ?x table)))`` reçoit
``((= (all ?x (on ?x table)) (set a b)))``. Une question mal formée,
``((all ?x (on ?x table))`` par exemple, reçoit ``NOT_UNDERSTOOD`` sans que
``handleQuery()`` soit appelée.

Un contenu est une suite d'expressions
--------------------------------------

Le contenu d'un message est une parenthèse qui contient une ou plusieurs
expressions : propositions, actions ou expressions référentielles.

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Contenu
     - Ce qu'il dit
   * - ``((on a table))``
     - une proposition : ``(on a table)``
   * - ``(door-open)``
     - une proposition : le symbole ``door-open``
   * - ``((on a table) (on b a))``
     - deux propositions
   * - ``(on a table)``
     - **trois** propositions : ``on``, ``a`` et ``table``

La dernière ligne est le piège classique : les parenthèses extérieures sont
celles du contenu, pas celles du prédicat. Quand l'oubli se voit
(``(all ?x (p ?x))``, ``(= a b)``, ``(not p)``), le refus le dit.

La langue, niveau par niveau
----------------------------

La norme range les constructions en trois niveaux, SL0, SL1 et SL2. Toutes sont
lues.

.. list-table::
   :header-rows: 1
   :widths: 10 38 52

   * - Niveau
     - Construction
     - Exemple
   * - SL0
     - proposition atomique
     - ``door-open``, ``(on a table)``, ``true``, ``false``
   * - SL0
     - action
     - ``(action bob (open door))``
   * - SL0
     - ``done``, ``result``
     - ``(done (action bob (open door)))``, ``(result (f a) 3)``
   * - SL0
     - terme fonctionnel, à arguments
     - ``(pos 1 2)``, ``(f)``, ``(+ 1 2)``
   * - SL0
     - terme fonctionnel, à paramètres nommés
     - ``(move :from a :to b)``
   * - SL0
     - ``agent-identifier``
     - ``(agent-identifier :name bob :addresses (sequence tcp://h:1))``
   * - SL0
     - ``set``, ``sequence``
     - ``(set a b)``, ``(sequence 1 2 3)``, ``(set)``
   * - SL0
     - constantes
     - ``table``, ``"deux mots"``, ``12``, ``-1.5e3``, ``20261219T101500000Z``
   * - SL1
     - ``not``, ``and``, ``or``
     - ``(and (on a b) (not (on b c)))``
   * - SL2
     - égalité ``=``
     - ``(= (all ?x (on ?x table)) (set a b))``
   * - SL2
     - variables
     - ``?x``, ``?bloc-1``
   * - SL2
     - ``iota``, ``all``, ``any``
     - ``(all ?x (on ?x table))``
   * - SL2
     - ``implies``, ``equiv``
     - ``(implies (on a b) (above a b))``
   * - SL2
     - ``forall``, ``exists``
     - ``(forall ?x (exists ?y (on ?x ?y)))``
   * - SL2
     - ``B``, ``U``, ``I``, ``PG`` : croyance, incertitude, intention, but
       persistant
     - ``(B bob (on a table))``, ``(I bob (done (action bob (open door))))``
   * - SL2
     - ``feasible``, et ``done`` suivi d'une formule
     - ``(feasible (action bob (open door)))``,
       ``(done (action bob (open door)) (closed door))``
   * - SL2
     - suite d'actions ``;``, choix entre actions ``|``
     - ``(; (action a (f)) (action b (g)))``

Précisions :

- ``and``, ``or``, ``implies`` et ``equiv`` prennent **deux** formules, ``not``
  une, comme dans la norme.
- ``done`` et ``feasible`` prennent une action, puis au plus une formule.
- ``forall`` et ``exists`` prennent **une variable** puis une formule : un
  quantificateur par variable.
- ``B``, ``U``, ``I`` et ``PG`` prennent un agent (un terme quelconque) puis une
  formule.
- ``;`` et ``|`` prennent deux actions, chacune pouvant être à son tour une
  suite ou un choix. Une action, une suite ou un choix est aussi un terme.
- ``iota``, ``all`` et ``any`` prennent un terme (souvent une variable, ou
  ``(sequence ?x ?y)``) puis une formule. Ils s'emploient comme expression du
  contenu, ou partout où un terme est attendu.
- Les fonctions que la norme nomme (``cons``, ``first``, ``rest``, ``nth``,
  ``append``, ``union``, ``intersection``, ``difference``, ``+``, ``-``, ``*``,
  ``/``, ``%``) sont des termes fonctionnels ordinaires : leur nombre
  d'arguments n'est pas vérifié, et rien n'est calculé.
- Un terme fonctionnel a des arguments ou des paramètres nommés, pas les deux ;
  un nom de paramètre ne se répète pas. Un prédicat n'a pas de paramètres nommés.
- ``agent-identifier`` demande ``:name`` (un mot ou une chaîne) ; ``:addresses``
  est une ``sequence`` de mots ou de chaînes, ``:resolvers`` une ``sequence``
  d'``agent-identifier`` ; tout autre paramètre commence par ``:X-``.
- L'agent d'une action est un terme quelconque : ``bob`` convient.

Mots, chaînes, nombres
~~~~~~~~~~~~~~~~~~~~~~

- **Mot** : une suite d'octets sans espace ni parenthèse, qui ne commence pas par
  ``#``, un chiffre, ``:``, ``-``, ``?`` ni ``"``. ``tcp://h:1``, ``a.b``, ``<=``
  et ``état`` sont des mots.
- **Chaîne** : entre guillemets. Le seul échappement est ``\"`` ; tout autre
  ``\`` est gardé tel quel, et un retour à la ligne s'écrit tel quel. La forme
  à longueur ``#5"hello`` (cinq octets après le guillemet) est lue aussi.
- **Entier** : ``12``, ``-3``, ``+7``, ``0x1F``. **Flottant** : ``1.5``, ``.5``,
  ``3.``, ``1e10``, ``-2.5E-3``. **Date** : ``20261219T101500000``, suivie au
  besoin d'une lettre (``Z``) et précédée d'un signe pour une durée.
- **Variable** : ``?`` puis un nom. **Paramètre** : ``:`` puis un nom.
- Un symbole de prédicat, de proposition ou de fonction est un mot ou une
  chaîne : ``("is open" door)``.
- Les mots réservés (``action``, ``;``, ``|``, ``done``, ``feasible``,
  ``result``, ``=``, ``not``, ``and``, ``or``, ``implies``, ``equiv``,
  ``forall``, ``exists``, ``B``, ``U``, ``I``, ``PG``, ``iota``, ``all``,
  ``any``, ``set``, ``sequence``, ``true``, ``false``) ne servent pas de symbole
  de prédicat, de proposition ou de fonction, sauf entre guillemets :
  ``("and" a b)``. À la place d'un terme, un mot réservé nu est une constante
  comme une autre : ``(vote B)``. Ils s'écrivent à la lettre près : ``b`` et
  ``Forall`` sont des mots ordinaires.
- ``-`` n'est pas un mot. Il est lu en tête d'un terme fonctionnel,
  ``(- 3 1)``, et nulle part ailleurs ; il s'imprime ``("-" 3 1)``.
- Les espaces, tabulations et fins de ligne séparent ; il n'y a pas de
  commentaires. Les octets ne sont pas interprétés : un texte UTF-8 passe tel
  quel.

Choisir un niveau
-----------------

Par défaut, toute la langue est acceptée. Un niveau (``sl::Level``) la
restreint : un contenu qui emploie une construction d'un niveau plus large est
refusé, avec le code ``unsupported`` et le nom de cette construction.

Dans ``:language``, les noms des profils de la norme, ``fipa-sl0``,
``fipa-sl1`` et ``fipa-sl2``, désignent la même langue que ``fipa-sl`` : un
agent qui a enregistré ``sl::language()`` les comprend, dans la limite de son
niveau (un registre SL0 ne reconnaît pas ``fipa-sl2``). Seul ``fipa-sl`` est
publié au DF. ``sl::isLanguageName()`` reconnaît ces quatre noms.

.. list-table::
   :header-rows: 1
   :widths: 22 78

   * - Niveau
     - Ce qui est accepté
   * - ``Level::SL0``
     - le niveau SL0 de la norme
   * - ``Level::SL1``
     - SL0, et ``not``, ``and``, ``or``
   * - ``Level::Query``
     - SL1, et ``=``, les variables, ``iota``, ``all``, ``any`` : ce dont le
       protocole Query a besoin. C'est le sous-ensemble que lisait gAgent 3.6.0
   * - ``Level::SL2``
     - toute la langue (le défaut)

.. code-block:: cpp

   sl::Parsed r = sl::parse("((forall ?x (p ?x)))", sl::Level::SL1);
   if (!r) std::cerr << r.error->toString() << "\n";
   // unsupported forall, ligne 1, colonne 3 : quantificateur forall hors du niveau SL1

   languages().add(sl::language(sl::Level::Query));    // dans setup() : l'agent s'en tient à ce niveau

Le niveau est vérifié après la lecture, sur l'arbre : un contenu mal formé est
refusé pour sa syntaxe, quel que soit le niveau. La construction nommée est la
première du texte. ``construct`` vaut ``not``, ``and``, ``or`` (au-dessus de
SL0), ``=``, ``variable``, ``iota``, ``all``, ``any`` (au-dessus de SL1),
``implies``, ``equiv``, ``forall``, ``exists``, ``B``, ``U``, ``I``, ``PG``,
``feasible``, ``done`` (suivi d'une formule), ``;`` ou ``|`` (au-dessus de
``Query``).

Sur un arbre déjà lu ou construit :

.. code-block:: cpp

   sl::Node f = sl::negation(sl::atom("p"));
   sl::Level needed = sl::levelOf(f);                    // Level::SL1
   if (auto e = sl::check(f, sl::Level::SL0))            // la première construction au-dessus
       std::cerr << e->toString() << "\n";

``levelName(niveau)`` rend ``SL0``, ``SL1``, ``query`` ou ``SL2`` ;
``levelFromName(nom)`` fait l'inverse.

.. note::

   Dans la norme, ``=``, les variables et ``iota``, ``all``, ``any`` sont du
   SL2. ``Level::Query`` n'est pas un niveau de la norme : c'est un palier
   pratique entre SL1 et SL2.

Lire et imprimer
----------------

.. code-block:: cpp

   sl::Parsed r = sl::parse("((on a table) (not (on b a)))");
   if (!r) {
       std::cerr << r.error->toString() << "\n";
   } else {
       for (const sl::Node& e : r.expressions)
           std::cout << sl::print(e) << "\n";            // (on a table), puis (not (on b a))
       std::cout << sl::print(r.expressions) << "\n";    // le contenu entier
   }

``parse()`` ne lève pas d'exception. En cas de refus, ``expressions`` est vide
et ``error`` porte :

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Champ
     - Contenu
   * - ``code``
     - ``syntax`` (texte mal formé), ``unsupported`` (construction au-dessus du
       niveau demandé, voir `Choisir un niveau`_), ``too-large`` ou
       ``too-deep`` (voir `Bornes`_)
   * - ``construct``
     - avec ``unsupported`` : la construction (``forall``, ``B``, ``;``...)
   * - ``line``, ``column``
     - position, à partir de 1 ; la colonne compte les octets
   * - ``message``
     - la raison, en clair
   * - ``toString()``
     - le tout : ``code [construction], ligne L, colonne C : message``

Le texte est lu par un analyseur engendré par Flex et Bison
(``src/content/fipa_sl.l`` et ``fipa_sl.y``), dont la grammaire reprend celle de
la norme règle par règle. Il n'a aucun état global : plusieurs threads peuvent
lire en même temps. Une erreur de syntaxe dit ce qui était attendu ::

   syntax, ligne 1, colonne 10 : forall attend une variable et une formule
   syntax, ligne 1, colonne 6 : un terme est attendu, pas une formule (not)
   syntax, ligne 1, colonne 12 : parenthèse fermante manquante

L'arbre
~~~~~~~

Un seul type, ``sl::Node``, copiable : ``kind``, ``text``, ``children``, et
``names`` pour les paramètres nommés. ``line`` et ``column`` donnent sa place
dans le texte lu.

.. list-table::
   :header-rows: 1
   :widths: 22 30 48

   * - ``kind``
     - Texte
     - Champs
   * - ``Symbol``
     - ``table``
     - ``text``
   * - ``String``
     - ``"deux mots"``
     - ``text`` : la valeur, sans guillemets ni échappements
   * - ``Integer``, ``Float``, ``DateTime``
     - ``12``, ``1.5``, ``20261219T101500000Z``
     - ``text`` tel qu'écrit ; ``asInteger()``, ``asNumber()``
   * - ``Variable``
     - ``?x``
     - ``text`` : ``x``
   * - ``Set``, ``Sequence``
     - ``(set a b)``
     - ``children``
   * - ``Function``
     - ``(pos 1 2)``, ``(move :from a :to b)``
     - ``text`` le symbole, ``children`` ; avec des paramètres nommés,
       ``names[i]`` nomme ``children[i]``, et ``param("from")`` rend la valeur
   * - ``Action``
     - ``(action bob (open door))``
     - ``children[0]`` l'agent, ``children[1]`` le terme
   * - ``ActionSequence``, ``ActionAlternative``
     - ``(; a b)``, ``(| a b)``
     - deux ``children`` : des actions
   * - ``True``, ``False``
     - ``true``
     -
   * - ``Atom``
     - ``door-open``, ``(on a table)``
     - ``text`` le symbole, ``children`` les termes
   * - ``Equals``, ``Result``
     - ``(= a b)``
     - deux ``children``
   * - ``Done``, ``Feasible``
     - ``(done (action ...))``, ``(feasible (action ...) p)``
     - ``children[0]`` l'action ; s'il y en a une, ``children[1]`` la formule
   * - ``Not``, ``And``, ``Or``, ``Implies``, ``Equiv``
     - ``(and p q)``
     - une ou deux formules
   * - ``Forall``, ``Exists``
     - ``(forall ?x (p ?x))``
     - ``children[0]`` la variable, ``children[1]`` la formule
   * - ``Believes``, ``Uncertain``, ``Intends``, ``PersistentGoal``
     - ``(B bob p)``, ``(U bob p)``, ``(I bob p)``, ``(PG bob p)``
     - ``children[0]`` l'agent, ``children[1]`` la formule
   * - ``Iota``, ``All``, ``Any``
     - ``(all ?x (p ?x))``
     - ``children[0]`` le terme, ``children[1]`` la formule

``isTerm()``, ``isFormula()`` et ``isIdentifying()`` disent de quelle famille
est un noeud ; ``isAction()`` reconnaît une action, une suite ou un choix. Deux arbres sont égaux (``==``) quand ils ont la même forme ; les
positions ne comptent pas. ``sl::asAgent(noeud)`` rend l'``AgentIdentifier``
d'un terme ``(agent-identifier ...)``.

Forme canonique
~~~~~~~~~~~~~~~

``print()`` écrit toujours la même forme :

- une espace entre deux éléments, aucune après ``(`` ni avant ``)`` ;
- mots, nombres et dates tels qu'ils ont été lus (``+7`` reste ``+7``, ``0x1F``
  reste ``0x1F``) ;
- paramètres nommés dans leur ordre ;
- chaînes entre guillemets, avec ``\"`` pour seul échappement ; une chaîne qui
  finit par ``\`` s'écrit dans la forme à longueur ``#n"octets``, la seule qui
  la relise à l'identique ;
- un symbole de prédicat, de proposition ou de fonction sans guillemets quand
  c'est un mot non réservé, entre guillemets sinon (``-`` n'est pas un mot :
  ``(- 3 1)`` s'imprime ``("-" 3 1)``) ; une constante garde ses guillemets
  (``"a"`` reste une chaîne).

Lire un texte canonique puis l'imprimer redonne ce texte, octet pour octet. Pour
tout arbre, relire le texte imprimé puis l'imprimer redonne le même texte.

Bornes
------

.. code-block:: cpp

   sl::Limits limits;
   limits.max_bytes = 4096;     // défaut : 65536 octets
   limits.max_depth = 16;       // défaut : 64 parenthèses imbriquées
   sl::Parsed r = sl::parse(text, limits);

Un contenu plus long est refusé avant d'être lu (``too-large``) ; un contenu
plus imbriqué l'est à la parenthèse de trop (``too-deep``). Les parenthèses du
contenu comptent : ``((p (f a)))`` a une profondeur de 3. La profondeur est
comptée par le lexeur ; la pile de l'analyseur est sur le tas, pas sur la pile
d'appel. L'arbre, lui, est parcouru par des fonctions récursives (``print()``,
``==``, ``levelOf()``) : gardez ``max_depth`` modeste.

Construire
----------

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

   * - Fonction
     - Texte
   * - ``symbol("a")``, ``string("deux mots")``
     - ``a``, ``"deux mots"``
   * - ``integer(12)``, ``real(1.5)``
     - ``12``, ``1.5``
   * - ``variable("x")``
     - ``?x``
   * - ``set({...})``, ``sequence({...})``
     - ``(set ...)``, ``(sequence ...)``
   * - ``function("f", {termes})``
     - ``(f a b)``
   * - ``function("f", {{"nom", terme}, ...})``
     - ``(f :nom a)``
   * - ``action(agent, terme)``, ``agent(aid)``
     - ``(action ...)``, ``(agent-identifier :name ...)``
   * - ``actionSequence(a, b)``, ``actionAlternative(a, b)``
     - ``(; a b)``, ``(| a b)``
   * - ``atom("p")``, ``atom("p", {termes})``, ``truth(true)``
     - ``p``, ``(p a)``, ``true``
   * - ``equals(a, b)``, ``result(a, b)``, ``done(action)``
     - ``(= a b)``, ``(result a b)``, ``(done ...)``
   * - ``negation(f)``, ``conjunction(f, g)``, ``disjunction(f, g)``
     - ``(not f)``, ``(and f g)``, ``(or f g)``
   * - ``implies(f, g)``, ``equiv(f, g)``
     - ``(implies f g)``, ``(equiv f g)``
   * - ``forall(variable("x"), f)``, ``exists(variable("x"), f)``
     - ``(forall ?x f)``, ``(exists ?x f)``
   * - ``believes(agent, f)``, ``uncertain(agent, f)``, ``intends(agent, f)``,
       ``persistentGoal(agent, f)``
     - ``(B agent f)``, ``(U agent f)``, ``(I agent f)``, ``(PG agent f)``
   * - ``feasible(action)``, ``feasible(action, f)``, ``done(action, f)``
     - ``(feasible ...)``, ``(feasible ... f)``, ``(done ... f)``
   * - ``iota(t, f)``, ``all(t, f)``, ``any(t, f)``
     - ``(iota ?x f)``...

Un symbole qui n'est pas un mot (``symbol("deux mots")``) est imprimé entre
guillemets. Ces fonctions ne vérifient pas la place d'un noeud (une formule
passée comme terme) : relisez le texte avec ``parse()`` en cas de doute.

Avec le protocole Query
-----------------------

Le protocole :doc:`Query <protocols>` n'impose aucune langue. Ces fonctions
écrivent et lisent les contenus d'usage en FIPA-SL :

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Fonction
     - Rôle
   * - ``queryIf(p)``
     - contenu d'un ``QUERY_IF`` : ``((open door))``
   * - ``answerIf(p, vrai)``
     - réponse : ``((open door))``, ou ``((not (open door)))``
   * - ``readAnswerIf(contenu, p)``
     - ``true``, ``false``, ou ``nullopt`` si le contenu parle d'autre chose
   * - ``queryRef(e)``
     - contenu d'un ``QUERY_REF`` : ``((all ?x (on ?x table)))``
   * - ``answerRef(e, valeur)``
     - réponse : ``((= (all ?x (on ?x table)) (set a b)))``
   * - ``readAnswerRef(contenu)``
     - l'expression et sa valeur, ou ``nullopt``
   * - ``single(contenu)``
     - la seule expression d'un contenu, ou ``nullopt``

Côté demandeur, ``prepareRequest()`` inscrit la langue dans le message :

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
               for (const sl::Node& bloc : a->value.children)
                   std::cout << bloc.text << "\n";               // a, puis b
       }
       void handleNotUnderstood(const ACLMessage& m) override {
           std::cerr << m.getContent() << "\n";                  // (invalid-content ...)
       }
   };

Côté répondeur, ``createReply()`` et ``answer()`` reprennent la langue de la
question : la réponse est étiquetée ``fipa-sl``.

Refus automatique
-----------------

``languages().add(sl::language())`` inscrit ``fipa-sl`` dans le registre des
langues de l'agent (voir « Langues de contenu » dans :doc:`protocols`). Dès
lors, les participants de tous les protocoles répondent ``NOT_UNDERSTOOD`` à un
contenu ``fipa-sl`` mal formé, sans appeler votre code ::

   (invalid-content syntax, ligne 1, colonne 24 : parenthèse fermante manquante)

Un niveau et des bornes propres se donnent à l'enregistrement :

.. code-block:: cpp

   sl::Limits limits;
   limits.max_bytes = 4096;
   languages().add(sl::language(limits));                      // dans setup() : toute la langue
   // ou bien : languages().add(sl::language(sl::Level::SL1, limits));

Avec un niveau, un contenu bien formé mais au-dessus est refusé de même ::

   (invalid-content unsupported B, ligne 1, colonne 3 : opérateur modal B hors du niveau SL1)

Rien n'est enregistré par défaut : un agent qui n'ajoute pas la langue continue
de recevoir tel quel tout contenu étiqueté ``fipa-sl``, texte libre compris.

Fichier d'exemples
------------------

``tests/data/fipa-sl/examples.txt`` rassemble plus de trois cents contenus,
acceptés et refusés : chaque construction de SL0, SL1 et SL2, chaque refus, les
niveaux, les bornes, les échappements. ``tests/test_fipa_sl.cpp`` les joue tous,
et relit chaque contenu accepté à chacun des niveaux. Le fichier se lit ligne
par ligne depuis n'importe quel langage : un autre programme peut le reprendre
tel quel pour vérifier les contenus qu'il écrit ou qu'il lit.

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
   accept
   needs SL2
   | ((forall ?x (p ?x)))

   case sl1-forall-nested
   refuse unsupported forall
   level SL1
   at 1:10
   | ((and p (forall ?x (q ?x))))

   case depth-limit-3-over
   refuse too-deep
   limits depth=3
   at 1:8
   | ((p (f (g a))))

.. list-table::
   :header-rows: 1
   :widths: 32 68

   * - Ligne
     - Sens
   * - ``# ...``, ligne vide
     - ignorée
   * - ``case <nom>``
     - commence un cas ; nom unique, sans espace
   * - ``accept``
     - le contenu est accepté
   * - ``refuse <code> [<construction>]``
     - le contenu est refusé, avec ce code ; avec ``unsupported``, la
       construction en cause
   * - ``level <niveau>``
     - facultatif : le niveau auquel le contenu est lu, ``SL0``, ``SL1``,
       ``query`` ou ``SL2`` ; sinon ``SL2``, toute la langue
   * - ``needs <niveau>``
     - facultatif, après ``accept`` : le plus petit niveau qui accepte ce
       contenu ; à un niveau plus étroit, il est refusé avec ``unsupported``.
       Sinon ``SL0``
   * - ``limits depth=N bytes=N``
     - facultatif : bornes de ce cas ; sinon celles par défaut
   * - ``at L:C``
     - facultatif : position de l'erreur selon gAgent
   * - ``| texte``
     - une ligne du contenu ; plusieurs lignes se joignent par un saut de
       ligne ; ``|`` seul est une ligne vide
   * - ``> texte``
     - facultatif : le texte canonique, quand il diffère du contenu

Sans ligne ``>``, un contenu accepté est déjà canonique : lu puis imprimé, il
redonne le même texte.
