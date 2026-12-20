# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [3.8.0] - 2026-12-20

### Compatibilité
- **L'ABI change : les applications doivent être recompilées.** Des classes publiques ont de nouveaux membres ou de nouvelles méthodes virtuelles (`Agent`, `Behaviour`, `Mailbox`, `MessageTemplate`, `AgentEvent`, les initiateurs et participants des protocoles). Le code source existant se compile sans changement.
- Comportements qui changent pour une application existante :
  - une exception dans un behaviour arrête l'agent proprement (il quitte l'AMS et le DF) au lieu de tuer le processus ;
  - la file des messages non réclamés est bornée à 1000 messages ;
  - un envoi vers une file pleine n'attend qu'une fois, puis rend faux tout de suite ; un message de plus de 16 Mio ne part pas ;
  - un initiateur dont le message d'ouverture ne part pas finit tout de suite par `handleFailure()` (contenu `(not-sent <destinataire>)`) au lieu d'attendre son délai ;
  - `:reply-by` en date FIPA est appliqué ; à l'échéance, une demande acceptée reçoit `FAILURE`, `(expired)` ;
  - un `CANCEL` pour une conversation jamais vue reçoit `FAILURE`, `(unknown-conversation)`, et l'initiateur finit alors tout de suite ;
  - Subscribe : un `CANCEL` qui porte `:reply-with` est toujours confirmé par un `INFORM` ; un abonné d'une version précédente (CANCEL sans `:reply-with`) ne reçoit rien de plus qu'avant ;
  - DF par messages : `deregister` et `modify` sont réservés à l'agent inscrit et à la plateforme ;
  - `agentmanager suspend`, `wake` et `kill`, et le serveur de contrôle d'un esclave (`KILL`, `SUSPEND`, `WAKE`), n'envoient le signal que si `/proc` confirme que le pid est encore celui du processus inscrit ; si le pid a été repris, ou si rien ne peut être vérifié, aucun signal ne part, l'agent est retiré de l'AMS et du DF (trace `signal_withheld`), `agentmanager` dit pourquoi et rend un code de sortie non nul (il rendait toujours 0) ; `suspend` et `wake` sont refusés pour un processus inscrit qui n'attend pas ces signaux ; le serveur de contrôle ne signale plus un pid qui n'est pas celui d'un agent inscrit depuis sa machine, et répond `ERROR <raison>` ;
  - AMS par messages : sur un système sans `/proc` lisible, demander un changement d'état ne signale plus le processus ; l'agent est retiré de l'AMS et du DF ;
  - le recruteur ne transmet plus `CFP`, `SUBSCRIBE` ni `PROPOSE` ;
  - `MessageTemplate::conversation("")` ne réclame plus rien ;
  - `agentplatform --ip` : les serveurs TCP n'écoutent que sur cette adresse quand elle est à la machine ;
  - texte ACL : plusieurs destinataires s'écrivent `:receiver (set ...)`, et une valeur qui n'est pas un mot, ou qui est un mot réservé en minuscules, est entre guillemets. Une version 3.7.0 lit ces messages, sauf une valeur égale à un mot réservé en minuscules (`inform`, `set`...), qu'elle ne savait déjà pas lire.
  - journal JSON (`GAGENT_LOG`), pour un programme qui lit les journaux existants :
    - chaque ligne commence par de nouveaux champs, toujours dans cet ordre : `schema` (1), `ts`, `vt_us` (simulation) ou `mono_us`, `seq`, `agent` (s'il est connu), `pid` (hors simulation), `level`, puis `event` ; `event` n'est donc plus le deuxième champ, et une comparaison de lignes entières ne tient plus ;
    - `agent` est un champ de l'enveloppe : l'agent du processus qui écrit la ligne. L'agent dont parle un événement est dans son champ `subject` (c'était `agent`) ;
    - les nombres et les booléens ne sont plus des textes : `"size":1024`, `"id":7`, `"ok":true` (c'était `"1024"`, `"7"`, `"true"`) ; `python_exit` : `"expected":true` ou `false` (c'était `"yes"` ou `"no"`) ;
    - `acl_send` et `acl_recv` : le contenu est entier (il était coupé à 120 caractères), et les champs `msg`, puis `reply_with` et `in_reply_to` quand ils existent, sont insérés avant `content` ; `llm_bad_json`, `llm_bad_action` et `llm_replay_miss` ne sont plus coupés à 200 caractères ;
    - `agent_start` et `agent_stop` n'ont plus de champ `pid` en texte : le pid est celui de l'enveloppe, en nombre ; `signal_withheld` donne le pid visé dans `target_pid` (c'était `pid`) ;
    - `acl_drop`, raison `send-queue-full` : la ligne porte maintenant `from`, `perf`, `conv` et `msg` avant `reason` ; un envoi qui échoue pour une autre raison écrit une ligne `acl_drop`, raison `not-sent` ;
    - `LOG_WARNING`, `LOG_ERROR` et `LOG_CRITICAL` ajoutent une ligne `log` ;
    - la trace de référence `tests/data/sim_delegation_seed42.jsonl` est régénérée ;
  - tout message envoyé porte le paramètre `:X-gagent-msg-id` ; une plateforme qui refuse les paramètres `X-` de la norme ne le lirait pas, et un agent d'une version 3.6 ou antérieure ne lit pas un message qui porte un paramètre `:X-` ;
  - `LOG_JSON` est une instruction (`do { } while (0)`), plus une expression, et ne calcule ses champs que si le JSON est actif : un champ dont le calcul avait un effet de bord ne l'a plus quand le JSON est inactif ;
  - le journal JSON n'est plus défini tout entier dans `Logger.hpp` : un programme qui inclut cet en-tête doit être lié à `libgagent` (c'était déjà le cas de tout programme qui emploie un agent) ;
  - `agentmonitor` et `sendMsgMonitor()` : un message n'est plus coupé à 1024 octets ; la limite est celle d'un datagramme UDP (65507 octets). Un `agentmonitor` d'une version précédente coupe toujours ce qu'il reçoit à 1024.

### Ajouté
- Journal JSON, enveloppe fixe : chaque ligne commence par `schema`, `ts`, `vt_us` ou `mono_us` (horloge monotone), `seq` (compteur du processus), `agent`, `pid`, `level` et `event`. `Logger::setAgent()` (appelé par `Agent`) donne l'agent du processus ; `Logger::setContext({{"run", ...}})` ajoute des champs à toutes les lignes. En simulation, ni `pid` ni `mono_us` : une même graine donne toujours la même trace, octet pour octet.
- Journal JSON, valeurs typées : `LogField` écrit les nombres et les booléens tels quels (`{"size", n}`, `{"ok", true}`), `LogField::raw()` un JSON déjà formé, `LogField::ifSet()` un champ omis quand il est vide. `LOG_JSON_WARNING`, `LOG_JSON_ERROR` et `Logger::logJson(niveau, événement, champs)` donnent le niveau. Le code qui appelle `LOG_JSON` ou `logJson(event, {{"k", "v"}...})` se compile sans changement.
- Identifiant unique par message ACL : paramètre `:X-gagent-msg-id`, posé à l'envoi s'il est absent (ZeroMQ et `SimTransport`), transporté avec le message et écrit dans le champ `msg` de `acl_send`, `acl_recv`, `acl_drop` et `acl_unclaimed`, avec `reply_with` et `in_reply_to` quand ils existent. `ACLMessage::getMessageId()`, `ACLMessage::MESSAGE_ID_PARAMETER`, `messaging::acl_new_message_id()`. L'identifiant est court (`m<pid>-<aléa>-<numéro>` en base 36, une quinzaine d'octets) ; après `fork()`, le fils tire le sien. Un message reçu sans identifiant est accepté.
- `GAGENT_LOG_DIR=dossier` et `Logger::setJsonDir()` : un fichier de journal par processus, `dossier/<agent>-<pid>.jsonl` (`<programme>-<pid>.jsonl` sans agent). Chaque ligne est écrite d'un seul appel, sans tampon : rien n'est perdu si le processus s'arrête brutalement. `Logger::setJsonFile()` fait par le code ce que fait `GAGENT_LOG`, qui marche comme avant.
- Contenus entiers dans le journal : avec `GAGENT_LOG_DIR`, une valeur de plus de 64 Kio est écrite à part dans `dossier/blobs/<hash>` (sous un nom provisoire, puis renommée : le fichier est toujours entier) et la ligne garde `<champ>_blob` (le hash) et `<champ>_size` ; sinon elle est écrite en entier dans la ligne.
- Variable `GAGENT_RUN` : sa valeur devient le champ de contexte `run` de toutes les lignes JSON des programmes lancés avec elle, pour relier les journaux de la plateforme et des applications ; un `run` posé par `Logger::setContext()` la remplace.
- `Logger::hideSecret(valeur)` : chaque valeur déclarée est remplacée par `***` partout où elle apparaît dans un texte, dans le journal JSON et dans le journal texte ; `Logger::clearSecrets()`. Les nombres et les booléens ne sont jamais changés, et un secret contenu dans un autre, ou qui en chevauche un autre, ne laisse rien dépasser. `PythonBehaviour` (à son démarrage) et `llm::PythonModel` (à sa construction) déclarent eux-mêmes la valeur des variables de leur configuration (`PythonConfig::env`, `PythonModelConfig::env`) dont le nom contient `KEY`, `TOKEN`, `SECRET` ou `PASSWORD` (majuscules ou minuscules) ; `Logger::isSecretName()` et `Logger::hideSecretVariables()` font de même pour une application. Rien d'autre n'est cherché automatiquement.
- Journal JSON, lignes toujours valides : un nom de champ est protégé comme une valeur ; un nom déjà dans la ligne reçoit un numéro (`content_size_2`) ; un octet qui n'est pas de l'UTF-8 est remplacé par U+FFFD ; un `LogField::raw()` qui n'est pas du JSON est écrit comme un texte ; les nombres gardent leur point quelle que soit la locale du programme.
- `GAGENT_LOG_DIR`, `GAGENT_LOG` et `GAGENT_RUN` sont lues au premier `LOG_JSON` du processus : un `setenv()` au début de `main()` est pris en compte.
- `LOG_WARNING`, `LOG_ERROR` et `LOG_CRITICAL` écrivent aussi une ligne JSON quand le JSON est actif : événement `log`, champs `source` et `message`.
- Page « Événements du journal JSON » (`doc/pages/log_events.rst`, `doc/en/pages/log_events.rst`) : chaque événement, ses champs et leur sens. Le test `test_log_events_doc` vérifie que chaque événement émis par le code, et chacun de ses champs, y figure.
- `gagent-trace` (Python, bibliothèque standard ; `bin/gagent-trace`, `python3 -m gagent_py.trace`) : `merge` fusionne les journaux de plusieurs processus dans l'ordre du temps, `conv <id>` suit une conversation de bout en bout, `check` signale les envois jamais reçus, les demandes sans réponse, les `acl_drop`, les exceptions et les `signal_withheld` (code de sortie 1 s'il y en a), `seq` trace le diagramme de séquence en texte ou en Mermaid. Une demande n'a de réponse que si elle vient de son destinataire ; à la même milliseconde, `merge` départage deux processus par `mono_us`.
- Tests : `test_logger`, `test_trace_tool` (l'outil sur la trace d'une vraie simulation, `tests/trace_scenario.cpp`), `test_log_events_doc` ; secrets de `PythonConfig::env` dans `test_python_behaviour` et de `PythonModelConfig::env` dans `test_text_model` ; signal vers un processus vérifié dans `test_fipa_management`.
- `handleNotSent()` chez les initiateurs (Request, Request-When, Subscribe, Propose, Contract Net, Proxy) : le message d'ouverture n'est pas parti ; par défaut `handleFailure()` avec un `FAILURE` fabriqué, contenu `(not-sent <destinataire>)`. `ProposeInitiator::Outcome::NotSent`. `protocols::sendTraced()` et trace `acl_not_sent` (avec la conversation) pour toute réponse de protocole qui ne part pas.
- `handleCancelUnknown()` chez les initiateurs de Request et de Request-When : le participant ne connaît pas la conversation annulée.
- `Agent::droppedMessages()` : nombre de messages non réclamés jetés ; `Agent::setDroppedHandler()` et `Mailbox::setDropHandler()` : fonction appelée pour chacun. Celle de l'agent s'exécute sur le fil des behaviours, entre deux `action()` : elle peut toucher l'état de l'agent sans verrou ; le fil qui livre les messages ne fait que noter le message jeté.
- Trace `expired_on_arrival` (expéditeur, conversation, acte, échéance) pour un `CFP`, une `PROPOSE` ou un `SUBSCRIBE` ignoré parce qu'arrivé après son `:reply-by`.
- `fipa::sendAgentSignal()` tient le processus par un descripteur (`pidfd_open`) avant de le vérifier dans `/proc`, et envoie le signal par ce descripteur (`pidfd_send_signal`) : un pid repris entre la vérification et l'envoi ne reçoit rien. Sur un noyau sans pidfd, le signal part par le numéro.
- `fipa::checkSignalTarget()` et `fipa::SignalTarget` : ce que `/proc` dit du processus auquel un signal d'état est destiné ; `AgentInfo::start`, date de démarrage du processus inscrit, donnée par `LOOKUP` et `LIST` de l'AMS (un agent d'un esclave la donne dans `REGISTER`) ; trace `signal_withheld`.
- Tests : `DEREGISTER <nom> failed <raison>` devant un AMS qui lit ses commandes comme la version 3.7.0 (il retire l'agent comme pour `DEREGISTER <nom>`), et devant l'AMS actuel avec un mot inconnu après le nom.
- `MessageTemplate::withoutConversation(expéditeur, étiquette, actes)` : la suite d'un échange ouvert sans `:conversation-id`.
- `AMSClient::deregisterFailed(nom, raison)`, commande `DEREGISTER <nom> failed <raison>` de l'AMS et `AgentEvent::reason` : un agent arrêté sur une erreur, et pourquoi.
- `Agent::addBehaviour(std::nullptr_t)` : `addBehaviour(nullptr)` se compile comme avant et n'ajoute rien.
- `fipa::sendAgentSignal()`, `fipa::SignalOutcome`, `fipa::withdrawAgent()`, `fipa::isLocalAgent()` et `fipa::slaveControl()` : le seul chemin par lequel l'AMS par messages, `agentmanager` et le serveur de contrôle d'un esclave signalent un agent. `agentmanager` signale directement un agent de sa propre machine dans un cluster (sur le master, il cherchait un serveur de contrôle qui n'existe pas).
- `fipa::signalExpected()`.
- `Agent::addBehaviour(std::unique_ptr<Behaviour>)` : le behaviour appartient à l'agent, qui le libère dès qu'il est fini. `addBehaviour(Behaviour*)` ne change pas : le behaviour reste à l'appelant.
- `Agent::setUnclaimedLimit(n)`, clé `unclaimed_limit` du fichier de configuration et `PlatformConfig::unclaimedLimit()` : taille de la file des messages que personne ne réclame. `PlatformConfig::fromFile()` lit un fichier donné.
- `MessageTemplate::conversationReplies(id, ouvertures)` : les réponses d'une conversation, sans les actes qui l'ouvrent ni `CANCEL`.
- `ACLMessage::parse(texte, &erreur)` rend la cause d'un refus ; `ACLMessage::MAX_TEXT_SIZE` ; `AgentIdentifier::resolvers`.
- `RequestWhenInitiator::setCancelOnTimeout()` : envoyer `CANCEL` avant d'abandonner au délai.
- `handleExpired()` chez les participants de Request et de Request-When, `ContractNetInitiator::handleResultTimeout()`, `SubscribeInitiator::handleFailure()`.
- `ProxyParticipant::Options::sub_condition_timeout_ms` : attente de la condition d'un `REQUEST_WHEN` transmis par un courtier (0 : sans limite).
- `FipaAMS::releaseWhenDone()`, comme pour `FipaDF` : les appels sont libérés par l'agent dès leur fin.
- `handleExpired()` chez `ContractNetParticipant` et `ProposeResponder` ; `protocols::RecentConversations` et `arrivedTooLate()` (`gagent/protocols/Reply.hpp`).
- `DfAgent::Options::privileged` et `registry` ; `FipaDF::releaseWhenDone()` ; `sl::isLanguageName()` et `ContentLanguage::aliases()`.
- `tests/test_mailbox.cpp`.

### Modifié
- Journal JSON : `LOG_JSON` ne calcule plus ses champs quand le JSON est inactif ; chaque événement a un niveau (`warning` pour une perte ou un refus, `error` pour `acl_error`, `acl_parse_error`, `behaviour_exception` et `sim_livelock`) ; les lignes de plusieurs processus qui partagent `GAGENT_LOG` ne se mélangent plus (une écriture par ligne, fichier ouvert en ajout).
- `acl_send` et `acl_recv` écrivent le contenu entier du message (il était coupé à 120 caractères) ; tout envoi refusé laisse une seule ligne `acl_drop` qui nomme le message : raison `send-queue-full` pour une file pleine, `not-sent` pour un autre échec. `PushCache::send()` prend un quatrième argument facultatif pour laisser cette trace à l'appelant.
- `agentmonitor` et `sendMsgMonitor()` : un message entier jusqu'à 65507 octets (il était coupé à 1024).
- File des messages non réclamés bornée à 1000 messages par défaut ; au-delà, le plus ancien est jeté avec la trace `acl_drop`. Ordre de priorité : `setUnclaimedLimit()`, puis `unclaimed_limit` du fichier de configuration, puis 1000.
- `:reply-by` en date FIPA est appliqué : délai de première réponse des initiateurs de Request et de Request-When, fin de vie d'une demande différée ou gardée chez leurs participants, délai des offres du Contract Net.
- `:reply-by` chez les participants de Contract Net, Propose et Subscribe : un `CFP`, une `PROPOSE` ou un `SUBSCRIBE` arrivé après son échéance est ignoré (trace `expired_on_arrival`) ; une offre différée de Propose et une tâche différée du Contract Net sont abandonnées à l'échéance.
- Request et Request-When : un `CANCEL` pour une conversation jamais vue reçoit `FAILURE`, `(unknown-conversation)` ; pour une conversation déjà finie, toujours pas de réponse.
- `agentplatform --ip` : en mode master, l'AMS et le DF n'écoutent en TCP que sur cette adresse ; en mode esclave, le serveur de contrôle aussi, et les connexions vers le master partent de cette adresse. Sans `--ip`, rien ne change (toutes les interfaces).
- Le recruteur ne transmet plus `CFP`, `SUBSCRIBE` ni `PROPOSE` (`unsupported-act`), comme le courtier ; `canForward()` se surcharge.
- Un `CFP` ou un `SUBSCRIBE` sans `:conversation-id` est accepté, comme la norme le permet : la suite se reconnaît à l'expéditeur et aux étiquettes `:reply-with` / `:in-reply-to`. `MessageTemplate::conversation("")` ne réclame plus rien.
- Subscribe : le publisher confirme un `CANCEL` par un `INFORM` qui reprend son `:reply-with` en `:in-reply-to` ; l'abonné finit donc dès cette confirmation. Un `CANCEL` sans `:reply-with` est traité comme avant.
- `:reply-by` : à l'échéance, le participant qui abandonne une demande acceptée (Request, Request-When, Contract Net) répond `FAILURE`, `(expired)`. Une date relative se compte depuis la réception ; en simulation, l'échéance suit l'horloge virtuelle.
- Abandon au délai (Contract Net, Request-When, courtier) : un seul `CANCEL` d'abandon par conversation ; après un refus, le résultat est attendu encore un délai, puis la conversation finit. `FAILURE`, `(unknown-conversation)` en réponse à un `CANCEL` finit la conversation tout de suite (Request, Request-When, Proxy, courtier).
- Une exception dans un behaviour : l'agent prévient l'AMS avec la raison (événement `dead`, `AgentEvent::reason`) et se retire du DF, y compris quand il tourne dans un exécuteur de l'application.
- La taille maximale d'un message (16 Mio) est vérifiée aussi à l'envoi : trace `acl_drop`, raison `acl_too_large`, `send()` rend faux.
- `agentplatform --ip` avec une adresse qui n'est pas à la machine (NAT, conteneur) : avertissement, et écoute sur toutes les interfaces.
- DF par messages FIPA : `deregister` et `modify` sont réservés à l'agent inscrit et à la plateforme (`unauthorised` sinon).
- Écriture de l'ACL : plusieurs destinataires sont écrits `:receiver (set ...)` ; toute valeur qui n'est pas un mot, ou qui est un mot réservé en minuscules, est entre guillemets (`Proxy`, `Set` restent des mots). Lecture : mots-clés sans tenir compte de la casse, `:x-nom` lu comme `:X-nom`, mots de la norme (`-5`, `a=b`, lettres accentuées), mots réservés acceptés comme valeurs, une chaîne dans un contenu sans guillemets garde ses guillemets, `:addresses` et `:resolvers` gardés.
- `fipa-sl0`, `fipa-sl1` et `fipa-sl2` sont reconnus dans `:language` comme `fipa-sl`.
- Envoi ZeroMQ : un verrou par destinataire ; file pleine, une seule attente de 2 s au plus, puis les messages vers ce destinataire sont perdus sans attendre, avec la trace `acl_drop` (avant : 2 s par message, tous les envois retenus). En cluster, un AMS qui ne répond pas ne fait plus refaire le socket d'un destinataire.
- Une exception sortie de `action()` arrête l'agent proprement (trace `behaviour_exception`, `takeDown()`, retrait de la plateforme) au lieu de tuer le processus.
- Serveurs AMS et DF : cinq secondes au plus pour lire la commande d'un client, 256 Kio au plus par ligne ; `REGISTER_ENDPOINT` ne remplace pas l'adresse d'un agent local en vie tenu par un autre processus.

### Corrigé
- Écritures sur un socket dont le résultat n'était pas lu : `AMSClient::list()`, `listSlaves()`, `DFClient`, la commande envoyée à un esclave, la migration d'un agent et `agentview` écrivent maintenant la demande en entier (reprise après une écriture partielle ou interrompue) et traitent un échec comme une absence de réponse ; une migration dont la demande n'est pas partie n'est plus comptée comme réussie sur une réponse vide. Plus d'avertissement `-Wunused-result` en `Release`.
- `MockBus` (transport de test) : quand une boîte aux lettres s'ouvre pendant qu'un autre fil envoie, les messages déjà en file sont remis avant ceux qui arrivent ; un message récent pouvait passer devant (un `CANCEL` avant sa demande). Tests : `test_mock_transport` ; `test_environment` et `test_robustness` prennent leurs ports TCP hors de la plage des connexions sortantes, et les trois ports d'un environnement TCP sont vérifiés.
- Brokering : un résultat arrivé après un `CANCEL` n'est plus perdu. Le courtier ne confirme l'annulation que si tous les agents l'ont confirmée ; sinon il répond `FAILURE` au `CANCEL`, puis relaie le résultat.
- Brokering : un `REQUEST_WHEN` ou `REQUEST_WHENEVER` transmis par un courtier suit le vrai protocole : attente de la condition sans délai par défaut, toutes les exécutions d'un `REQUEST_WHENEVER` relayées, `CANCEL` de l'initiateur transmis, `CANCEL` envoyé à l'agent quand le courtier abandonne.
- La confirmation d'un `CANCEL` allait aux agents du `:reply-to` de la demande d'origine ; elle va à celui qui a envoyé le `CANCEL` (Request, Request-When, Contract Net, Brokering).
- Recruiting : l'initiateur peut faire partie des agents choisis ; plus généralement un agent peut être initiateur et participant de la même conversation. Un refus d'annuler relance le délai ; un `PROXY` sans `:protocol` est accepté.
- Iterated Contract Net : un CFP révisé reprend langue, ontologie, `:reply-by` (sauf une date absolue déjà passée), `:reply-to` et paramètres `X-` ; un participant gardé mais muet reçoit `REJECT_PROPOSAL` ; un CFP révisé dans une langue non comprise reçoit `NOT_UNDERSTOOD`.
- Contract Net : offres et résultats comptés par agent (un doublon ou un intrus ne fausse plus le compte) ; un gagnant muet est signalé et reçoit `CANCEL`.
- Subscribe : `SUBSCRIBE` et `CANCEL` portent `:receiver` ; notification avant l'`AGREE` gardée ; `FAILURE` traité ; `CANCEL` envoyé quand l'`AGREE` n'arrive pas.
- Request-When : un `INFORM` de `REQUEST_WHENEVER` sans `AGREE` lève le délai de première réponse ; l'acteur de l'action doit être le participant, nommé par son nom d'agent ou par celui de sa file (`unexpected-actor` sinon).
- Propose : le `CANCEL` sans `:protocol` revient au répondant ; l'état des offres répondues est borné.
- ACL : un nom d'agent, de protocole ou un identifiant avec un caractère spécial ou un mot réservé ne rend plus le message illisible ; `createReply()` d'un message sans expéditeur n'écrit plus de destinataire vide ; un octet nul ne coupe plus le message ; antislash suivi d'un saut de ligne accepté dans une chaîne ; lecture en temps proportionnel à la taille, bornée à 16 Mio et 512 parenthèses imbriquées ; tout message reçu illisible laisse la trace `acl_parse_error`.
- Boîte aux lettres : l'aiguillage d'un message en attente n'est plus recalculé à chaque `receive()`.
- Les behaviours finis sont retirés de la liste de l'agent ; les conversations filles du courtier et ses recherches au DF sont libérées à leur fin.
- DF et AMS par messages FIPA : l'abonnement d'un agent mort est retiré (un abonné au nom global `bob@plateforme` est cherché sous son nom court) ; `bob@autre` n'est plus pris pour l'agent local `bob` ; un changement d'état n'envoie un signal que si `/proc` confirme que le pid est encore celui du processus inscrit (même date de démarrage) et que ce processus attend le signal ; si le pid a été repris, ou si `/proc` est illisible, aucun signal ne part : trace `signal_withheld`, et l'agent est seulement retiré de l'AMS et du DF.
- `agentplatform --fipa` : un signal d'arrêt reçu pendant le lancement des agents d'accueil n'est plus perdu.

## [3.7.0] - 2026-12-19

### Ajouté
- FIPA-SL en entier : SL0, SL1 et SL2 de la norme SC00008I. En plus de ce qui était lu, `sl::parse` accepte `implies`, `equiv`, `forall`, `exists`, les opérateurs modaux `B`, `U`, `I`, `PG`, `feasible`, `done` suivi d'une formule, les suites d'actions `;` et les choix `|`. L'arbre (`sl::Node`) a les types correspondants, et les constructeurs `implies`, `equiv`, `forall`, `exists`, `believes`, `uncertain`, `intends`, `persistentGoal`, `feasible`, `done(action, formule)`, `actionSequence`, `actionAlternative`. C'est toujours la syntaxe qui est suivie, pas la sémantique.
- Niveaux de FIPA-SL (`sl::Level`) : `SL0`, `SL1`, `Query` (SL1 plus `=`, les variables, `iota`, `all`, `any` : le sous-ensemble de gAgent 3.6.0) et `SL2` (tout, le défaut). `sl::parse(texte, niveau)` et `sl::language(niveau)` refusent ce qui dépasse le niveau, avec le code `unsupported` et le nom de la construction. `sl::levelOf` donne le plus petit niveau d'un arbre, `sl::check` la première construction au-dessus d'un niveau.
- `(- a b)` : `-` est lu en tête d'un terme fonctionnel, comme les autres opérateurs arithmétiques de la norme.
- `tests/data/fipa-sl/examples.txt` : plus de trois cents contenus, avec deux lignes nouvelles dans le format, `level` (le niveau auquel un cas est lu) et `needs` (le plus petit niveau qui l'accepte).
- DF et AMS par messages FIPA (SC00023K), en plus du protocole texte qui ne change pas : deux agents d'accueil, `df` et `ams`, reçoivent des demandes en protocole `fipa-request`, langue `fipa-sl`, ontologie `fipa-agent-management`, et répondent `AGREE` puis `INFORM` ou `FAILURE`, ou bien `REFUSE` ou `NOT_UNDERSTOOD`, avec les erreurs de la norme. `agentplatform --fipa` les lance ; sans cette option, rien ne change.
- Ontologie `fipa-agent-management` (`gagent/fipa/AgentManagement.hpp`, espace de noms `fipa`) : `DfAgentDescription`, `ServiceDescription`, `Property`, `AmsAgentDescription`, `SearchConstraints`, `ApDescription`, chacun avec sa lecture et son écriture en FIPA-SL. Une description d'agent porte des listes de langues, d'ontologies et de protocoles, pour l'agent et pour chaque service.
- DF : `register`, `deregister`, `modify`, `search`, avec durée de vie (`lease-time`) et `max-results`. Une seule recherche rend les agents qui correspondent à un modèle, avec toutes leurs compétences (leurs services) et leurs propriétés. Abonnement par `fipa-subscribe` : l'abonné est prévenu quand un agent qui correspond arrive, change ou part.
- AMS : `register`, `deregister`, `modify`, `search`, `get-description`. `modify` avec un état suspend, met en attente ou réveille réellement l'agent, par le chemin de `agentmanager suspend` et `wake` ; un changement non pris en charge est refusé. Seuls l'agent lui-même et la plateforme changent une entrée (`unauthorised` sinon).
- Côté agent : `fipa::FipaDF` et `fipa::FipaAMS` (`gagent/fipa/Client.hpp`) envoient ces demandes et rendent la réponse lue à une fonction. `DfAgentDescription::of("alice").skill("aller-vers", {...})` déclare les compétences d'un agent.
- Un seul annuaire pour les deux portes : un service inscrit par un message FIPA est trouvé par `DFClient`, et l'inverse. Les listes entières sont gardées dans des propriétés `fipa:...` et dans une ligne de type `fipa-agent-description`.
- Nom de plateforme FIPA : celui de l'instance (`GAGENT_INSTANCE`), sinon le nom de la machine. Dans les contenus du `df` et de l'`ams`, les agents portent leur nom global `nom@plateforme` ; le nom court et le nom global de la plateforme sont acceptés en entrée, un nom d'une autre plateforme est refusé. `fipa::platformName`, `globalName`, `localName`, `platformOf`. Le nom court reste celui de l'ACL, de `DFClient` et de `AMSClient`.
- En simulation : `fipa::DfAgent` et `fipa::AmsAgent` avec les annuaires en mémoire `MemoryDfDirectory` et `MemoryAmsDirectory` (`gagent/fipa/Agents.hpp`, `Directory.hpp`).
- `SubscribeInitiator::prepareSubscribe()` : complète le `SUBSCRIBE` avant l'envoi, comme `RequestInitiator::prepareRequest()`.
- `tests/data/fipa-agent-management/examples.txt` : un scénario de plus de cinquante demandes au DF et à l'AMS avec leurs réponses attendues, joué par `test_fipa_management`. `test_fipa_platform` joue les mêmes échanges sur une vraie plateforme.
- `ACLMessage` : champ `:reply-to` (FIPA SC00061), les agents à qui répondre à la place de l'expéditeur. `addReplyTo()`, `clearReplyTo()`, `getReplyTo()` ; il est écrit `:reply-to (set (agent-identifier ...) ...)`, et relu. `replyDestinations()` rend les agents à qui répondre : ceux de `:reply-to`, sinon l'expéditeur.
- `ACLMessage` : paramètres définis par l'utilisateur, `:X-...`. `setUserParameter("X-priorite", "5")`, `getUserParameter()`, `getUserParameters()`, `removeUserParameter()`. Ils sont lus, gardés, et réécrits dans l'ordre de leurs noms, entre guillemets quand la valeur n'est pas un mot. Un paramètre inconnu qui ne commence pas par `X-` reste une erreur de lecture.
- `ACLMessage` : `:reply-by` en date FIPA (SC00070). `setReplyByTime(instant)` écrit `20261219T104000000Z` ; `getReplyByTime()` rend l'échéance, y compris pour une date relative (`+00000000T000010000`) ; `dateTimeToString()` et `dateTimeFromString()` font la conversion seule. Le texte libre reste accepté par `setReplyBy()`. Les protocoles n'appliquent toujours pas l'échéance.
- `protocols::sendReply()` (`gagent/protocols/Reply.hpp`) : envoie une réponse aux agents de `:reply-to`, sinon à l'expéditeur.
- Protocoles FIPA Brokering (SC00033H) et Recruiting (SC00034H), `gagent/protocols/Brokering.hpp` et `Recruiting.hpp` : `BrokeringInitiator`, `BrokeringParticipant` (le courtier), `RecruitingInitiator`, `RecruitingParticipant` (le recruteur). L'initiateur envoie un `PROXY` qui dit à quels agents transmettre quel acte ; l'intermédiaire répond `AGREE` ou `REFUSE`, cherche les agents au DF par messages FIPA, puis leur transmet l'acte. Le courtier relaie leurs réponses (avec le paramètre `:X-origin`, qui nomme l'agent) ; le recruteur transmet l'acte avec un `:reply-to`, et les agents répondent directement à l'initiateur ou aux agents qu'il désigne. Issues : `failure-no-match`, `failure-proxy`, `failure-brokering`, délais, annulation par `cancel()`.
- Contenu d'un `PROXY` en FIPA-SL (`gagent/protocols/Proxy.hpp`) : `registeredAgents(modèle)` et `namedAgents({...})` désignent les agents (`all`, `any` ou `iota`), `proxyContent()` et `readProxyContent()` écrivent et lisent le contenu, `messageToSl()` et `messageFromSl()` passent d'un message ACL au terme SL qui le décrit.
- `test_brokering` (simulation) et `test_brokering_platform` (vraie plateforme) ; `test_acl` couvre `:reply-to`, les paramètres `X-` et les dates FIPA.
- Protocole FIPA Request-When (SC00028H), `gagent/protocols/RequestWhen.hpp` : « fais cette action quand cette condition devient vraie ». `RequestWhenInitiator` envoie un `REQUEST_WHEN` dont le contenu, en FIPA-SL, donne l'action puis la condition ; `RequestWhenParticipant` répond `AGREE` ou `REFUSE`, garde la demande, et fait l'action quand la condition est vraie : `INFORM` ou `FAILURE`. `RequestWheneverInitiator` fait de même avec `REQUEST_WHENEVER` : l'action est refaite chaque fois que la condition redevient vraie, jusqu'à l'annulation ou un échec.
- `RequestWhenParticipant` : l'application dit si une condition est vraie (`conditionHolds()`), évaluée à l'acceptation, à une période réglable, et après `conditionChanged()`, qui s'appelle depuis n'importe quel thread. L'action (`performAction()`) répond par `respond()`, tout de suite ou plus tard, depuis n'importe quel thread ; `informDone()`, `informResult()` et `failure()` écrivent le message. Plusieurs demandes sont gardées à la fois. `CANCEL` retire une demande en attente, ou arrête l'action en cours si l'application le peut (`handleCancel()`, `confirmCancel()`).
- `RequestWhenInitiator` : délai de l'`AGREE`, délai du résultat (aucun par défaut), `cancel()`, `setCancelTimeout()`, `setParentConversation()`, `prepareRequest()`. `requestWhenContent()` et `readRequestWhenContent()` écrivent et lisent le contenu ; un contenu mal formé reçoit `NOT_UNDERSTOOD`.
- `test_request_when` : le protocole en simulation, aux instants virtuels exacts, par un courtier et par un recruteur, puis en temps réel avec des appels depuis d'autres threads.
- Protocole FIPA Iterated Contract Net (SC00030H), `gagent/protocols/IteratedContractNet.hpp` : `IteratedContractNetInitiator`. À la fin de chaque ronde, `decideRound()` accepte des offres (`Round::accept`), relance un CFP révisé vers une partie de ceux qui ont proposé (`Round::iterate`, les autres reçoivent `REJECT_PROPOSAL`) ou s'arrête (`Round::stop`). Toutes les rondes ont lieu dans la même conversation, protocole `fipa-iterated-contract-net` ; nombre maximal de rondes, `handleNoAgreement()`, délai des offres à chaque ronde, annulation, `:reply-to` et conversation mère comme le Contract Net.
- `ContractNetParticipant` répond à un nouveau CFP dans sa conversation (ronde suivante) par `prepareProposal()` : il sert le Contract Net et sa version itérée ; le Contract Net simple ne change pas.
- `test_iterated_contract_net` : les rondes en simulation, aux instants virtuels exacts.

### Modifié
- Le lecteur de FIPA-SL est engendré par Flex et Bison (`src/content/fipa_sl.l`, `fipa_sl.y`), comme celui de l'ACL ; le lecteur écrit à la main est supprimé. La grammaire reprend celle de la norme règle par règle. L'analyseur n'a pas d'état global : plusieurs threads lisent en même temps. Bison 3.6 ou plus récent est nécessaire à la compilation.
- `sl::parse(texte)` et `sl::language()` acceptent maintenant toute la langue : un contenu avec `forall`, `B`, `;`... n'est plus refusé. Pour retrouver le comportement de gAgent 3.6.0, donner le niveau : `sl::parse(texte, sl::Level::Query)`, `sl::language(sl::Level::Query)`.
- Messages de refus : `unsupported forall ... : quantificateur forall hors du niveau SL1` remplace `... pas encore pris en charge`. Un mot réservé de SL2 mal placé (`((not B))`, `((p (B bob q)))`) est une erreur `syntax`, à la même position.
- `ACLMessage::createReply()` adresse la réponse aux agents de `:reply-to` quand le message en porte un, et non plus à son expéditeur ; sans `:reply-to`, rien ne change. Les participants de tous les protocoles (Request, Query, Contract Net, Propose, Subscribe, agents `df` et `ams`) envoient leurs réponses à ces agents : la conversation se poursuit avec eux.
- Un `:reply-by` qui est une date FIPA relative (`+00000000T000010000`) est écrit sans guillemets, comme le veut la norme ; il était écrit entre guillemets. Les deux formes sont lues.
- Le lecteur ACL (Flex) est réentrant, comme celui de FIPA-SL : il n'a plus d'état global, et plusieurs threads lisent des messages en même temps.

## [3.6.0] - 2026-12-19

### Ajouté
- Langue de contenu FIPA-SL (`gagent/content/SL.hpp`, espace de noms `sl`) : `sl::parse` lit un contenu et rend un arbre, avec la ligne et la colonne en cas d'erreur ; `sl::print` le réécrit sous une forme canonique. Sous-ensemble lu : SL0 en entier, `not`, `and`, `or`, les expressions `iota`, `all`, `any`, l'égalité `=` et les variables `?x`. C'est la syntaxe de FIPA-SL qui est suivie, pas sa sémantique.
- `languages().add(sl::language())` : l'agent comprend `fipa-sl`, et répond de lui-même `NOT_UNDERSTOOD` à un contenu hors du sous-ensemble. `forall`, `exists`, `implies`, `equiv`, `feasible`, les suites d'actions `;` et `|` et les opérateurs modaux `B`, `U`, `I`, `PG` sont refusés en étant nommés. Rien n'est enregistré par défaut.
- Taille et profondeur d'un contenu SL bornées (`sl::Limits` : 65536 octets et 64 parenthèses imbriquées par défaut).
- Pour le protocole Query en FIPA-SL : `sl::queryIf`, `sl::answerIf`, `sl::readAnswerIf`, `sl::queryRef`, `sl::answerRef`, `sl::readAnswerRef`.
- `tests/data/fipa-sl/examples.txt` : plus de deux cents contenus acceptés et refusés, dans un format texte simple, joués par `test_fipa_sl`. Un autre programme peut reprendre ce fichier pour vérifier ses propres contenus.

## [3.5.0] - 2026-12-18

### Ajouté
- `llm::TextModel` : un texte au LLM, un texte en retour, sans agent ni script (`llm::PythonModel`, par les fournisseurs de `gagent_py`). La cassette (`llm::Cassette`) enregistre les réponses par étiquette et les rejoue à l'identique, sans réseau.
- `gagent_py.complete` : la même question simple, en Python.
- `RequestInitiator::setCancelTimeout()` : un délai à part pour la réponse à un `CANCEL`, compté depuis son envoi. Par défaut, `timeout_ms`, comme avant.

### Modifié
- Paquet Guix : S-Planner au commit `6215ed0` et H-Planner au commit `967d011`, avec leurs corrections ; `HtnPlanner::fromStrings` y passe par `HtnTask::fromStrings` de H-Planner.

### Corrigé
- `llm::PythonModel` et `llm::Cassette` : un texte qui n'est pas de l'UTF-8 valide, ou une réponse dont le champ n'est pas un texte, lève `LlmError` au lieu d'une exception JSON, sans descripteur ni processus laissé derrière.
- `llm::Cassette` en `Auto` : un fichier impossible à écrire est refusé à la construction, au lieu de perdre chaque réponse après avoir payé l'appel.
- `ThreadedBehaviour` : repris comme état d'un `FSMBehaviour` après un arrêt, il relance son thread au lieu de finir aussitôt.
- `llm::PythonModel` : le délai couvre aussi l'envoi de la question ; une longue question jamais lue ne bloque plus sans fin.
- `llm::PythonModel` : l'appel fonctionne aussi quand l'entrée ou la sortie standard du processus est fermée.
- `PlannerBehaviour` arrêté avant sa fin par un composite : les étapes en cours reçoivent `cancelStep()` et `onPlanEnd()` est appelé (plan annulé).
- `llm::Cassette` : au rejeu, une question changée est refusée sans consommer la réponse enregistrée.
- `gagent_py.complete` : entrée et sortie en UTF-8 quelle que soit la locale, et toujours une ligne JSON en sortie.
- `llm::PythonModel` : l'interpréteur est cherché dans le `PATH` donné par la configuration, pas dans celui du processus.

## [3.4.0] - 2026-12-17

### Ajouté
- DF : propriétés libres sur un service (`ServiceInfo::properties`), recherche par propriétés (`searchByProperties`), durée de vie facultative, retrait d'un seul service (`deregisterService`).
- `AMSWatchBehaviour` et `DFWatchBehaviour` : un agent est prévenu des agents nés, suspendus ou morts, et des services ajoutés, modifiés ou retirés.
- `SimExecutor::kill`, `suspend`, `resume` : pannes programmées à un instant virtuel.
- `planning::deorder()` : ordre partiel d'un plan classique (étapes à finir avant chacune).
- `PlannerBehaviour` : étapes simultanées (`PlannerOptions::max_concurrent`, `resources()`, `cancelStep()`, `stepFinished(étape, ok)`), avec `ClassicalPlanBehaviour` ; par défaut, toujours une à la fois.
- `PlannerBehaviour` : observation qui dure (`observationPending()`, puis `worldObserved(faits)`).
- Conversations filles : `setParentConversation()` sur les quatre initiateurs, `cascadeCancel()` chez les participants, `Agent::subConversations()`. Un contractant peut sous-traiter, et l'annulation descend jusqu'au dernier.
- `MessageTemplate::conversationTree()` : tous les messages d'un but.
- `FSMBehaviour::registerTimeout()` : limite de temps d'un état, avec un état de repli.
- Protocole Query (`QueryInitiator`, `QueryParticipant`) et performative `query-if`.
- Langues de contenu : `Agent::languages()`. Une demande dans une langue inconnue ou au contenu invalide reçoit `not-understood`, sans appel au code de l'application.
- `HtnPlanner::fromStrings()` : un problème HTN fabriqué en mémoire, sans fichier.
- DF : `commonLanguage()` (langue comprise par un autre agent) et `searchIf()` (recherche par un test libre).

### Modifié
- La plateforme détecte seule, en moins d'une seconde, la mort d'un agent, et retire ses services du DF, aussi dans un cluster.
- `doSuspend()`, `doWait()` et `doWake()` annoncent l'état de l'agent à l'AMS.
- Réenregistrer un service identique le met à jour au lieu de créer un doublon.

### Corrigé
- Un agent suspendu dont une échéance était passée faisait tourner l'exécuteur à vide.
- Le retrait d'un esclave laissait ses services dans le DF.
- Un `SequentialBehaviour` ou un `FSMBehaviour` arrêté avant sa fin par un composite terminait sans appeler `onEnd()` de l'enfant en cours.
- Un `ThreadedBehaviour` arrêté avant sa fin par un composite bloquait l'agent.

## [3.3.0] - 2026-12-17

### Ajouté
- `RequestParticipant` : réponse différée. `decide()` peut rendre
  `Decision::Defer` : AGREE part tout de suite, `handleDeferred()` lance le
  travail, `respond()` envoie la réponse plus tard, depuis n'importe quel
  thread ; l'agent sert les autres demandes entre-temps. Un CANCEL appelle
  `handleCancel()`, et `confirmCancel()` confirme l'arrêt. Par défaut, rien ne
  change.
- `RequestInitiator` : `cancel()` (thread-safe), `handleCancelConfirmed()`,
  `handleCancelRefused()`, et un délai propre au résultat après l'AGREE
  (`result_timeout_ms`, par défaut égal à `timeout_ms`).
- `ContractNetParticipant` et `ContractNetInitiator` : les mêmes, pour une
  tâche attribuée ; `cancel()` vaut aussi avant le choix d'une offre.
- `ACLMessage` : `:reply-by` (`setReplyBy()`, `getReplyBy()`), jusqu'ici lu
  puis ignoré, est conservé et écrit.
- `SubscribeParticipant` : `notify()` et `notifyOne()` acceptent la langue du
  contenu.
- Test `test_deferred_reply`.

### Modifié
- `RequestParticipant` réclame aussi les CANCEL du protocole `fipa-request` ;
  ils restaient dans la file par défaut.

### Corrigé
- `SubscribeParticipant` : un second abonnement du même agent remplaçait le
  premier, qui ne recevait plus rien. Les abonnements sont tenus par
  conversation ; ceux d'un agent relancé sans avoir annulé sont retirés.
  `subscriberCount()` compte les abonnements.

## [3.2.0] - 2026-12-13

### Ajouté
- `PlannerBehaviour` (coeur de gAgent, sans planificateur) : behaviour
  générique qui suit un plan. Il observe le monde, calcule le plan hors du
  thread de l'agent (`runAsync`, durée simulée en temps virtuel), exécute
  les actions une à une (une action peut durer : `Pending`, puis
  `stepFinished()` depuis n'importe quel thread), compare le monde observé à
  l'état attendu et replanifie après un écart ou un échec. Modes `Offline`
  (plan complet d'avance) et `Online` (nouveau plan avant chaque action),
  politiques `Never`, `OnFailure`, `OnDeviation`, limite `max_replans`,
  annulation (`cancel()`), `exitValue()` pour les `FSMBehaviour`, traces
  `plan_*` et `step_*`. Page `doc/pages/plan_behaviours.rst`.
- `ClassicalPlanBehaviour` (`gagent_splanner`) : le même sur S-Planner,
  vers un but PDDL. Test `test_classical_plan_behaviour`.
- `HtnPlanBehaviour` (`gagent_hplanner`) : le même sur H-Planner ; après un
  écart, il replanifie ce qui reste en gardant la hiérarchie, et
  `restartIfStuck(true)` replanifie les tâches de départ si ce reste n'a pas
  de plan. Exemple `htn_robot`, test `test_htn_plan_behaviour`.
- `EpistemicPlanBehaviour` (`gagent_eplanner`) : le même sur E-Planner ;
  l'état est la croyance de l'agent, mise à jour d'après ce qu'il observe
  (`progress`) ou ce qu'il apprend hors du plan (`believe()`). Exemple
  `epistemic_meeting` (plan exécuté par messages ACL entre quatre agents),
  test `test_epistemic_plan_behaviour`.

### Modifié
- `gagent_hplanner` demande H-Planner 1.0.1 ou plus, et le paquet Guix
  construit H-Planner 1.0.1 : ce qui reste d'un plan garde les sous-tâches
  sans action qu'aucune action exécutée ne suit, ce qui rend juste la
  réparation hiérarchique après une surprise.
- Documentation : l'exemple de retour arrière de `nsap.rst` nomme sa classe
  `BacktrackBehaviour`, pour ne pas la confondre avec `PlannerBehaviour`.

## [3.1.0] - 2026-12-13

### Ajouté
- Module optionnel `gagent_hplanner` (`-DGAGENT_WITH_HPLANNER=ON`) :
  planification hiérarchique (HTN) sur H-Planner 1.0. `HtnPlanner` lit un
  domaine et un problème HDDL, calcule un plan et sa hiérarchie, vérifie un
  plan (avec ou sans ses méthodes), donne l'état attendu après k actions,
  ce qui reste à faire, et replanifie depuis un état observé en gardant la
  hiérarchie. Même montage que `gagent_splanner` : H-Planner (statique, en
  C++20) est copié dans `libgagent_hplanner.so`, dont l'en-tête public reste
  en C++17 et qui n'exporte que l'API de gAgent. Exemple `htn_check`, test
  `test_htn_planner`, page `doc/pages/htn.rst`.
- Module optionnel `gagent_eplanner` (`-DGAGENT_WITH_EPLANNER=ON`) :
  planification épistémique sur E-Planner 0.9. `EpistemicPlanner` lit des
  fichiers EPDDL (ou leurs textes), calcule un plan vers un but sur la
  connaissance des agents, vérifie un plan en expliquant son échec, et suit
  ce que sait chaque agent (holds, apply, progress d'après une
  observation). Même montage que les deux autres modules : E-Planner
  (statique) est copié dans `libgagent_eplanner.so`. Exemple
  `epistemic_check`, test `test_epistemic_planner`, page
  `doc/pages/epistemic.rst`.
- Paquet Guix : S-Planner, H-Planner et E-Planner construits depuis
  Codeberg, modules `gagent_splanner`, `gagent_hplanner` et
  `gagent_eplanner` activés.

## [3.0.0] - 2026-12-12

### Ruptures (migration depuis 2.0.1, détaillée dans `doc/pages/migration_3.rst`)
- La file POSIX `/envqueuemsg` n'existe plus : un programme qui écrivait
  dedans passe par `EnvClient` (ou envoie du JSON sur
  `ipc:///tmp/gagent_env.in`, voir `doc/api/env.rst`).
- `Environnement::readDataFromQueueMsg()` et `Environnement::serve()` sont
  retirés : `open()` et `close()`, ou `start()`.
- `PlatformConfig::ams_socket_path()`, `df_socket_path()` et
  `env_socket_path()` rendent un `std::string` (ajouter `.c_str()` là où
  un `const char*` était attendu).
- Avec `GAGENT_INSTANCE`, les files ACL s'appellent
  `ipc:///tmp/acl.<instance>.<nom>`.
- À son arrêt, un agent efface les entrées d'environnement qu'il a créées
  (plus celles dont il est le dernier auteur) ; `ParallelBehaviour::onEnd()`
  termine aussi les enfants encore actifs ; `EnvWatchBehaviour` est refusé
  sous `SimExecutor`.

### Ajouté
- `experiments/llm_guard/` : expérience de l'article SoftwareX. Un vrai LLM
  (OpenAI) planifie dans le monde des blocs, le garde-fou PDDL contrôle ses
  plans ; programme (cible `llm_guard_experiment`, avec
  `-DGAGENT_WITH_SPLANNER=ON`), problèmes, scripts de lancement et de bilan,
  et journaux bruts des 75 essais du 2 décembre 2026.
- `RequestInitiator::prepareRequest(ACLMessage&)` : appelé juste avant
  l'envoi de la REQUEST, pour en compléter les champs (`:language`,
  `:encoding`...). Le conversation-id est gardé.
- Environnement : des entrées génériques (`id`, `type`, `author`,
  `created_by`, `created_ms`, `modified_ms`, `version`, `expires_ms`,
  `attrs` en JSON). Le numéro de version est global : une écriture,
  un numéro. Une entrée peut être un objet, pas seulement un agent.
- Écritures `put`, `merge` (une valeur `null` retire la clé), `unset`,
  `delete`, avec une durée de vie facultative (`ttl_ms`). L'environnement
  efface lui-même les entrées échues.
- Lectures `GET <id>`, `QUERY <filtre>` (type, préfixe d'id, clé = valeur),
  `SINCE <n>` (tout ce qui a changé depuis la version n, effacements
  compris), `VERSION`, `PEEK_NSAP <seq>` (un instantané sans le restaurer),
  `STATS`, `WRITE <json>` (écriture avec accusé). `GET_AGENTS` exporte en
  plus `type` et `attrs` (toutes les clés).
- Événements : socket PUB de ZeroMQ (`created`, `updated` avec les clés
  changées, `deleted`, `expired`, `reset`). `EnvSubscription` filtre par
  type, préfixe d'id et clés, et rattrape seul ce qu'il a manqué.
- `EnvClient` : écritures (`put`, `putJson`, `merge`, `mergeJson`, `unset`,
  `remove`), lectures et compteur des écritures perdues.
- Auteur noté par l'environnement : le nom de l'agent qui écrit, reconnu
  par le pid de son processus (donné par le noyau), comme l'expéditeur
  d'un message ACL. Chaque entrée garde l'auteur de sa création et de sa
  dernière écriture ; chaque événement porte l'auteur de l'écriture.
- `EnvWatchBehaviour` : behaviour qui dort jusqu'au prochain événement de
  l'environnement (filtre par type, id, préfixe, clés) et le reçoit dans
  la boucle de l'agent, avec les clés changées, leurs valeurs avant et
  après, l'auteur et la version ; modes « une fois » et « toujours ».
  Délai mesuré en local : environ 1 ms.
- Canal de diffusion par espace (`EnvClient::broadcast`) : reçu par tous
  les abonnés et `EnvWatchBehaviour`, sauf ceux qui s'en retirent.
- Journal des événements exporté par la commande `JOURNAL [n]`, taille
  réglable (`Environnement::setJournalSize`, `GAGENT_ENV_JOURNAL`).
- Accès distant à l'environnement en TCP (`GAGENT_ENV_PORT`,
  `GAGENT_ENV_HOST`, `GAGENT_ENV_BIND`).
- `GAGENT_INSTANCE` : plusieurs plateformes sur une machine. Le nom
  s'ajoute aux sockets AMS, DF et environnement, au fichier de
  configuration et aux files ACL des agents. Sans la variable, rien ne
  change.
- Test `test_environment` : chaque défaut et chaque ajout ci-dessus, avec
  de vrais processus.
- `guix.scm` : paquet Guix construit depuis le dépôt (`guix build -f
  guix.scm`, `guix shell -D -f guix.scm`), tests compris ; Boost,
  libconfig, nlohmann-json et ZeroMQ propagés (en-têtes publics).
- `EnvSubscription::resync()` : repartir de l'état complet (un `reset`).
- `Agent::addStopHook()` (fonctions appelées à l'arrêt de l'agent, par
  exemple pour arrêter le thread d'un behaviour) et
  `Agent::leaveEnvironment()` (retire l'entrée publiée par
  `attributUpdated()`).

### Modifié
- Les écritures dans l'environnement passent par ZeroMQ
  (`ipc:///tmp/gagent_env.in`) au lieu de la file POSIX `/envqueuemsg`.
  Le serveur de lecture sert toujours une commande par connexion.
- Retirés : `Environnement::readDataFromQueueMsg()` et
  `Environnement::serve()`, remplacés par `open()` et `close()` (appelés
  par `start()`).
- `PlatformConfig::ams_socket_path()`, `df_socket_path()` et
  `env_socket_path()` rendent un `std::string` (le chemin dépend de
  `GAGENT_INSTANCE`).
- `Agent::attributUpdated()` publie une entrée de type `agent`, effacée à
  l'arrêt de l'agent, à sa migration et à son retrait par un exécuteur, si
  l'agent l'a créée.
- `delete` avec `if_author` (et l'effacement à l'arrêt d'un agent) vise
  les entrées créées par l'envoyeur (`created_by`), plus celles dont il est
  le dernier auteur.
- `ParallelBehaviour::onEnd()` termine aussi (`onEnd()`) les enfants
  encore actifs, par exemple en `WhenDone::ANY`.
- `EnvWatchBehaviour` est refusé sous `SimExecutor` (`std::logic_error`),
  comme `ThreadedBehaviour`.
- Files ACL avec `GAGENT_INSTANCE` : `ipc:///tmp/acl.<instance>.<nom>`
  (au lieu de `acl_<instance>_<nom>`, qui pouvait se confondre avec
  l'agent `<instance>_<nom>` sans instance).
- `EnvAddress::forSpace()` donne une adresse locale (sans
  `GAGENT_ENV_HOST` ni `GAGENT_ENV_PORT`).
- Journal de l'environnement borné aussi en octets (64 Mo) ; files
  d'événements ZeroMQ ramenées à 10 000 messages.
- `agentplatform` refuse de démarrer si une plateforme sert déjà la même
  instance.

### Corrigé
- Environnement : une écriture ne bloque plus l'agent quand la file est
  pleine ou l'environnement absent (elle attend dans une file de 10 000,
  au-delà elle est perdue et comptée,
  `EnvClient::droppedWrites`, un seul message d'erreur). Plus de limite de
  1000 octets (64 Ko par écriture, refus dit au-delà). Plus de coupure
  sur `;` ou `:` dans les valeurs. Toutes les clés sont exportées.
  L'entrée d'un agent arrêté est effacée.
- Environnement : le serveur de lecture sert un thread par client, avec un
  délai de 5 s et une ligne bornée ; un client muet ne bloque plus
  `agentview`. Un second environnement sur le même espace est refusé.
- `agentplatform` retire ses sockets Unix à l'arrêt.
- Documentation : les variables `GAGENT_AMS_SOCK`, `GAGENT_DF_SOCK` et
  `GAGENT_ENV_SOCK`, jamais lues par le code, sont remplacées par
  `GAGENT_INSTANCE`.
- Édition de liens : `libzmq` est transmis par la cible exportée
  `gAgent::gagent` (lien `PUBLIC`, retrouvé par `gAgentConfig.cmake`).
  Un programme qui incluait `AclMQ.hpp` ou `Request.hpp` échouait avec
  « DSO missing from command line ». Test `test_install_consumer` :
  gAgent installé, projet extérieur construit avec `find_package` seul.
- Serveur de migration (`AgentFactory::startMigrationServer`) : un thread
  par connexion, ligne `ARRIVE` lue en 5 s au plus et limitée à 4 Ko ; un
  client muet ou une ligne sans fin ne bloque plus les migrations et
  créations d'agents. Réponses envoyées avec `MSG_NOSIGNAL` : un client
  qui coupe ne tue plus le serveur par SIGPIPE.
- Les agents créés par le serveur de migration ne gardent plus son socket
  d'écoute ni les connexions en cours (le port restait pris après la fin
  du serveur).
- Signaux : le gestionnaire de `initAgentSystem()` n'est plus hérité par
  les agents. Un SIGTERM à un seul agent n'arrête que lui ; Ctrl+C ou
  SIGTERM au lanceur arrêtent chaque agent par `takeDown()` (désinscription
  AMS/DF, file retirée), SIGKILL seulement après 3 s. Un second Ctrl+C
  force l'arrêt d'un agent bloqué.
- Deux agents vivants ne peuvent plus porter le même nom : un agent dont
  le nom est refusé par l'AMS, ou dont la file locale a déjà un lecteur
  vivant, s'arrête avant `setup()` (le second volait les messages du
  premier). `acl_bind` refuse aussi une file lue par un autre processus.
  Nouveaux : `AMSClient::tryRegisterAgent`, `acl_endpoint_in_use`.
- Test `test_robustness` : ces cinq défauts, avec de vrais processus.
- `.gitignore` : deux règles collées ; les fichiers `.pyc` sont de nouveau ignorés.
- `Licence.txt` (copie de `LICENSE`), demandé par SoftwareX.
- Environnement, après relecture :
  - une écriture mal formée (`if_author` qui n'est pas un booléen, JSON
    imbriqué sur plus de 32 niveaux, nom de processus inattendu) est
    refusée au lieu d'arrêter l'environnement ;
  - un `merge` ne fait plus grandir une entrée au-delà de 64 Ko ;
  - les durées de vie suivent une horloge monotone (un changement d'heure
    ne fait plus tout expirer) et sont bornées à 100 ans (plus de
    débordement avec `INT64_MAX`) ;
  - un client lent ne garde plus sa place de lecture au-delà de 5 s pour
    toute sa commande ;
  - `close()` attend la fin des threads de lecture ;
  - deux environnements ouverts au même moment sur un espace : un seul
    l'obtient (verrou) ;
  - `GET` accepte un id en chaîne JSON (id avec retour à la ligne) ;
  - taille des messages limitée sur les sockets d'écriture.
- Client de l'environnement : une valeur en UTF-8 invalide est remplacée
  au lieu de faire échouer, sans message, toutes les publications de
  l'agent ; une écriture de plus de 64 Ko est comptée comme perdue.
- `EnvSubscription` : un abonnement « à partir de maintenant » ne rejoue
  plus le journal quand sa première requête échoue ; `next(0)` lit ce qui
  est déjà arrivé.
- `EnvWatchBehaviour` :
  - l'abonnement est pris dans `onStart()`, donc une écriture faite juste
    après est vue (un watcher `Once` pouvait attendre pour toujours) ;
  - un watcher `Once` repris (état de FSM, séquence) attend un nouvel
    événement ;
  - son thread s'arrête avec l'agent ;
  - sa file est bornée (10 000 événements, puis `reset`).
- Un agent migré retire son entrée de l'environnement de départ.
- `agentplatform` ignore SIGPIPE : un client parti avant la réponse de
  l'AMS ou du DF arrêtait toute la plateforme.
- AMS : le nom d'un agent local mort (crash, `kill -9`) est repris par
  `REGISTER` ; un agent relancé sous le même nom était refusé (et s'arrêtait
  avant `setup()`). Un pid repris par un autre processus est reconnu (date
  de démarrage du processus), un pid inconnu (`-1`) n'est jamais déclaré
  mort, et `LOOKUP` vérifie et retire sous le même verrou.
- `test_platform` lance sa propre plateforme (instance privée) au lieu
  d'être ignoré sans plateforme ; il inscrivait un faux pid, retiré par
  l'AMS comme agent mort.

## [2.0.1] - 2026-11-28

Version de maintenance : aucun changement d'API ni de comportement de la
bibliothèque. Intégration continue, paquet Python, documentation anglaise
complète, figures TikZ, exemples de la documentation mis au modèle 2.0.

### Added - pratiques du projet

- Intégration continue sur Codeberg (`.woodpecker/ci.yaml`) : compilation
  sous Ubuntu 22.04, tous les tests CTest, installation du paquet Python.
- Paquet Python installable : `python/pyproject.toml` (`pip install ./python`,
  extras `anthropic`, `openai`, `tous`).
- `CITATION.cff` pour citer gAgent.

### Added - documentation en anglais

- `doc/en/` : traduction anglaise complète de la documentation (guide,
  tutoriels, référence API), même arborescence que `doc/` ; `make html`
  dans `doc/en/`. Le README anglais renvoie vers ces pages.

### Changed - documentation

- `CONTRIBUTING.md` réécrit en français : signaler un bug, demander de
  l'aide, proposer une modification sur Codeberg, fonctionnement du projet.
- Dépendances complétées dans les README (`pkg-config`, `flex`, `bison`,
  `python3-venv`).
- `pages/logging` : tableau des deux modes de log réparé (il ne
  s'affichait pas).
- Dessins de la documentation en TikZ (30 figures : diagrammes de
  séquence des protocoles, cycle de vie, architecture, plateforme...) à la
  place des dessins en caractères et des graphes Graphviz. Une source par
  figure dans `doc/figures/src/`, avec les étiquettes dans les deux langues
  (`\tr{fr}{en}`) ; `make` dans `doc/figures/` produit les SVG versionnés
  (`doc/figures/fr/`, `doc/en/figures/`). Construire la doc ne demande pas
  LaTeX.
- Exemples de la documentation mis au modèle d'exécution 2.0 (français et
  anglais) : plus de `sleep()` ni d'attente `acl_receive()` dans
  `action()`, mais `block(d)`, `listen()` / `claim()` / `receive()` /
  `blockUntil()` (échanges Alice/Bob, messagerie, ping/pong, multi-machine,
  testeur de l'agent LLM) ; le service lent du protocole Request passe par
  `addThreadedBehaviour()`. Les textes qui disaient les behaviours
  « en parallèle » disent « à tour de rôle ». Exemples complets vérifiés
  à la compilation ; le testeur LLM utilisait un `done_` inexistant.
- Référence API : page `api/comm` retirée (le module `gagent/comm` n'existe
  plus), ainsi que ses mentions dans la vue d'ensemble et l'architecture.
  Copyright et auteur de la doc française mis à jour.
- `doc/conf.py` : `breathe` et `doxygen` facultatifs (la doc se construit
  sans la référence API) ; `doc/en/` exclu de la doc française.

## [2.0.0] - 2026-11-28

Refonte du modèle d'exécution (behaviours coopératifs, un thread par agent
dans un processus par agent), simulation reproductible, protocole Propose,
agents LLM fiables (outils, garde-fou, `LlmAgent`, fournisseurs Python,
enregistrement et rejeu) et validateur de plans PDDL optionnel sur S-Planner
(`gagent_splanner`). Guide de migration : `doc/pages/migration.rst`.

### Changed - licence

- Licence : GNU GPL version 3 ou ultérieure (GPL-3.0-or-later), au lieu de
  MIT. `LICENSE` contient le texte officiel de la GPL 3. Les fichiers
  `udp_client_server`, déjà sous GPL version 2 ou ultérieure, sont
  compatibles.

### Added - validateur de plans PDDL (étape E7b, fin)

- **`gagent_splanner`** (option `-DGAGENT_WITH_SPLANNER=ON`, désactivée
  par défaut ; S-Planner trouvé par `find_package(S-Planner)`) :
  `planning::PddlPlanner` (charger un domaine et un problème, vérifier un
  plan avec explication, calculer un plan, depuis l'état courant si
  besoin), `planning::PddlPlanValidator` (garde-fou : refuse un plan non
  exécutable, avec l'étape fautive et la raison), `planning::addPlanTool`
  (outil `pddl_plan`). En-tête sans type de S-Planner ; S-Planner copié
  dans la bibliothèque, seule l'API de gAgent exportée (script de version).
  Cible CMake `gAgent::gagent_splanner`.
- `test_pddl_planner` (47 assertions : monde des blocs, routes).
- Avec S-Planner à jour : `planning::Query` (état courant et/ou autre but,
  littéraux négatifs compris) pour `validate`, `solve`, le validateur
  (`current_goal`) et l'outil (argument `goal`) ; détail d'un refus
  (`unsatisfied`, `state`, `steps_applied`, `cost`) ; analyse causale
  `PddlPlanner::analyze` (étapes inutiles, liens) et
  `PddlPlanValidator::Options::reject_removable_steps` ; `LoadOptions`
  (`prune_static_actions`, `retry_without_pruning` : un état qui donne
  l'autre valeur à un fait statique dont dépendait une action écartée -
  route qui s'ouvre, blocage qui se lève - fait recharger le problème une
  fois sans élagage, trace `pddl_unpruned_load`). `solve` documente
  `std::invalid_argument`.
- Exemples `pddl_check` (vérifier et calculer des plans, sans LLM) et
  `llm_planner` (agent LLM qui planifie sous le contrôle de S-Planner ; LLM
  de démonstration sans clé, ou `GAGENT_LLM=anthropic|openai|ollama`),
  lancés par CTest. Guide `pages/planning` (installation, utilisation,
  référence, dépannage) et tutoriel 17 ter "Un agent LLM qui planifie".

### Added - fournisseurs LLM pour gagent_py (étape E7b)

- **`gagent_py.llm`** : `connect("anthropic" | "openai" | "ollama" | "echo")`
  traduit entre gAgent et l'API du LLM - outils de l'agent C++ passés au
  format du service, demandes d'outils changées en actions `call`,
  résultats (et refus du garde-fou) renvoyés au LLM, réponse au message
  ACL. `LLM.decide()` / `LLM.on_tool_result()`, agent prêt à l'emploi
  `Assistant`. Historique par conversation, plusieurs outils par tour,
  limite de tours (`max_rounds`), panne ou refus du modèle -> réponse
  `failure`. SDK importé seulement s'il est utilisé ; Anthropic par le SDK
  officiel, `claude-opus-5-5` et repli côté serveur par défaut.
- Noms d'outils : 1 à 64 lettres, chiffres, `_` ou `-` (règle commune aux
  API des LLM ; le point n'est plus accepté).
- `test_python_llm` (16 tests, faux clients) ; `test_llm_agent` : chaîne
  complète C++ <-> `gagent_py.llm` <-> outils <-> garde-fou.

### Added - LlmAgent (étape E7b)

- **`python::LlmAgent`** (`<gagent/python/LlmAgent.hpp>`) : un agent LLM par
  héritage. La sous-classe remplit `configure(cfg)` (obligatoire),
  `declareTools()`, `declareValidators()` et `setupBehaviours()` ;
  `LlmAgent` assemble le `PythonBehaviour`, le registre d'outils et le
  garde-fou. Même agent en mode réel et en simulation (rejeu).
  `PythonBehaviour` reste utilisable directement.
- `examples/llm_agent.cpp` utilise `LlmAgent`.
- `test_llm_agent` (12 assertions) : assemblage, outils et refus en mode
  réel, behaviour C++ à côté du LLM, rejeu en simulation, outils déclarés
  au mauvais endroit.

### Fixed - trace des agents LLM

- Les lignes `llm_request`, `llm_timeout` et `llm_replay_miss` portaient
  deux fois la clé `"event"` (le nom de l'événement, puis le type de
  requête) : `jq` ne gardait que la seconde et `select(.event ==
  "llm_request")` ne trouvait plus ces lignes. Le type de requête est
  désormais dans `"kind"`. `test_python_replay` vérifie qu'aucune ligne ne
  porte deux clés `"event"`.

### Added - garde-fou des agents LLM (étape E7b, pas 3)

- **Le LLM propose, les validateurs vérifient, l'agent exécute.**
  `ToolSpec::world_effect` : un tel outil n'est exécuté que si tous les
  validateurs du registre l'acceptent (`ToolRegistry::addValidator`,
  interface générique `tools::IActionValidator`, `FunctionValidator`).
  Premier refus décisif ; un validateur qui lève une exception refuse ;
  refus rendu au LLM avec sa raison (`rejected_by`, `error`). Validation
  sur le thread de l'agent, avant un éventuel `runAsync`
  (`ToolRegistry::prepare`).
- `PythonConfig::validate_send` (désactivé par défaut) : les messages ACL
  envoyés par le script passent aussi par les validateurs ; refus ->
  message non envoyé, événement `action_rejected` au script.
- `gagent_py` : `ToolResult.rejected_by`, `on_action_rejected()`,
  `ActionRejected`. Traces `action_validated`, `action_rejected`.
- `test_validators` (23 assertions).

### Added - outils pour les agents LLM (étape E7b, pas 2)

- **`tools::ToolRegistry`** (`<gagent/tools/ToolRegistry.hpp>`) : outils
  nommés, décrits au format des outils MCP (`name`, `description`,
  `inputSchema`), indépendants de Python. Vérification minimale des
  arguments (objet JSON, champs requis, types simples), sans nouvelle
  dépendance ; une erreur ou une exception devient un résultat en échec,
  avec la raison. Outil long (`long_running`) exécuté par `runAsync`, avec
  une durée simulée (`sim_duration`).
- **PythonBehaviour** : `PythonConfig::tools` ; liste des outils dans
  l'événement `start` ; action `call` (`tool`, `args`, `call_id`) ; nouvel
  événement `tool_result` (`ok`, `content` ou `error`). Au rejeu, les
  outils s'exécutent réellement. Traces `tool_call`, `tool_result`.
- `gagent_py` : `self.tools`, `call_tool()`, `on_tool_result()`, classe
  `ToolResult`.
- `test_tools` (30 assertions) : registre seul, appels et erreurs en mode
  réel, outil long qui ne bloque pas l'agent, rejeu en simulation avec la
  durée simulée de l'outil.

### Changed - interne

- Le lexeur Flex du parseur FIPA ACL est préfixé (`fipa_acl_`) : plus de
  symboles globaux `yy*` dans `libgagent.so`, donc plus de conflit avec un
  autre lexeur Flex lié au même programme (étape E7b, pas 1).

### Fixed - agents LLM (étape E7a)

- **PythonBehaviour : réponses attribuées au mauvais événement.**
  `action()` attendait la réponse du script 5 s au plus ; une réponse plus
  lente était lue comme la réponse à l'événement suivant, et le décalage
  ne se rattrapait jamais. Chaque événement porte maintenant un identifiant
  et une réponse tardive est ignorée (`llm_late_response`). Pour un script
  v1 (sans identifiant), la réponse tardive suivante est écartée.
- **PythonBehaviour bloquait l'agent** pendant l'attente du script : il est
  désormais coopératif (un thread lit la sortie du script et remet les
  réponses au thread de l'agent).

### Added - agents LLM en simulation (étape E7c)

- **Enregistrer puis rejouer** les échanges d'un `PythonBehaviour` :
  `PythonConfig::record_path` (mode réel) écrit une "cassette" (une ligne
  JSON par échange : question canonique, réponse, temps de réponse) ;
  `PythonConfig::replay_path` la rejoue en simulation, sans script, en temps
  virtuel. Identifiants de conversation remplacés par ceux en cours ;
  question répétée rejouée dans l'ordre ; `replay_latency` pour tirer le
  temps de réponse d'une loi. Traces `llm_replay_open`, `llm_replay_miss`.
  Limite : les actions spontanées (`emit`) ne sont pas enregistrées.
- `test_python_replay` (12 assertions) : enregistrement, rejeu, trace
  identique, question absente, latence tirée d'une loi.

### Added - agents LLM (étape E7a)

- Protocole v2 entre `PythonBehaviour` et le script : `id` par événement,
  `{"re": id, "actions": [...]}`, actions spontanées, événement `timeout`.
  `gagent_py` : réponses en liste, `emit()`, `on_timeout()` ; choix
  automatique v1/v2.
- `PythonConfig` : interpréteur (PATH, venv, conda), arguments, variables
  d'environnement, répertoire de travail, délai par requête, période des
  ticks.
- JSON lu et écrit avec nlohmann/json (nouvelle dépendance système :
  `nlohmann-json3-dev`), à la place de l'analyseur écrit à la main.
- Traces : `python_start`, `python_exit`, `llm_request`, `llm_response`,
  `llm_timeout`, `llm_late_response`, `llm_spontaneous`, `llm_bad_json`,
  `llm_bad_action`, `python_protocol_v1`.
- `test_python_behaviour` (15 assertions, scripts factices dans
  `tests/python/`).

### Added - simulation (étape E3)

- **`SimTransport`** (`include/gagent/messaging/SimTransport.hpp`) : délai
  tiré d'une loi (`laws::constant`, `uniform`, `exponential`, `lognormal`,
  `empirical`), perte indépendante par message, FIFO par lien, modèles par
  lien (`setLink`), statistiques. Chaque lien a son flux aléatoire
  (`Rng::derive(graine, "from->to")`) et tire toujours la perte puis le
  délai. Traces `acl_send`, `acl_recv`, `acl_drop` (`sim_loss`,
  `no_such_agent`).
- **`SimExecutor` complet** : une file d'événements (instant, séquence) -
  livraisons, fins de `runAsync`, actions planifiées ; `run()`,
  `runUntil(t)`, `step()` ; `simTransport()` ; détection de boucle à
  instant constant (`sim_livelock`). Les agents ajoutés sans transport
  reçoivent le `SimTransport` ; les agents sans nom sont nommés
  `agent-<i>`.
- **Garantie de reproductibilité** : même graine et mêmes paramètres ->
  trace JSON Lines identique octet pour octet, dans un même processus ou
  dans deux (`test_sim_determinism`), sur un même binaire et une même
  plateforme.
- **Protocole FIPA Propose** (`include/gagent/protocols/Propose.hpp`) :
  `ProposeInitiator` / `ProposeResponder`, annulation (CANCEL -> INFORM ou
  FAILURE, réponses croisées signalées), décision différée (`Defer` puis
  `respond()`).
- Tests : `test_sim_transport`, `test_propose`, `test_sim_determinism`,
  `test_sim_protocols` (jumeaux simulés de `test_request`,
  `test_contract_net`, `test_subscribe_notify`).

### Fixed - étape E3

- **`runAsync` en simulation** : le résultat était lisible dès l'appel ;
  il n'est désormais publié qu'à t + delta (en temps réel : à la fin du
  calcul).
- **Lecteur ZeroMQ** : livraison par lots de 64 messages au plus, au lieu
  de vider tout l'arriéré avant la première livraison.
- **Conversation-id** : compteur propre à chaque agent (deux simulations
  successives dans un processus produisaient des identifiants différents).
- **`SimExecutor`** : son destructeur ne touche plus aux agents, qui
  peuvent avoir été détruits avant lui.

### Changed - modèle d'exécution (étape E1)

- **Behaviours coopératifs.** Le mode réel garde un processus par agent
  (`fork`) ; dans ce processus, un thread d'agent exécute les behaviours à
  tour de rôle au lieu d'un thread par behaviour (plus de thread de
  contrôle). `action()` ne doit plus bloquer : `block()`, `block(d)`,
  `blockUntil(t)`, réveil par message, échéance ou `restart()`. Un agent à
  4 behaviours passe de 6 threads à 3 (agent, lecteur ZeroMQ, signaux).
- **Plus aucune perte de message entre behaviours d'un même agent.** Une
  boîte aux lettres par file, lue par un seul thread (lecteur ZeroMQ unique
  du processus, `ZmqReader`), aiguille chaque message vers le behaviour qui
  le réclame : conversation-id, puis protocole, puis autre critère, sinon
  file par défaut. Un agent peut héberger Request, Contract Net et
  Subscribe-Notify sous le même nom (`test_multiprotocol`). La limitation
  "agents multi-protocoles" du README est levée.
- **Protocoles** Request, Contract Net et Subscribe-Notify réécrits en
  automates : leurs délais sont des échéances en temps de l'exécuteur.
  API publique inchangée ; `tick_ms` / `poll_ms` deviennent l'attente
  maximale entre deux appels à `action()` (les sous-classes qui comptent ces
  appels continuent de fonctionner). `SubscribeInitiator::cancel()` ajouté.
- **Conversation-id** : `<préfixe>-<nom>-<pid>-<n>` en temps réel (un
  compteur s'ajoute : deux conversations simultanées d'un agent ne
  partagent plus le même identifiant), sans pid en simulation.
- **`WakerBehaviour`** : `onWake()` après le délai en ms, sans attente
  active (l'ancienne version consommait 1 ms de CPU par appel).
  **`TickerBehaviour`** : échéancier absolu, sans dérive ; dépassements
  tracés (`tick_overrun`).
- **`Agent::doDelete()`** depuis un behaviour : l'action en cours se
  termine, puis `takeDown()` est appelé avant la sortie (auparavant, sortie
  immédiate sans `takeDown()`).

### Added - modèle d'exécution (étape E1)

- `Executor`, `RealExecutor` (un agent par processus, pool pour
  `runAsync`), `SimExecutor` minimal (temps virtuel, un thread ; complété
  en E3).
- `Behaviour::listen / claim / unclaim / receive / receiveUnclaimed /
  send / now / runAsync` ; `AsyncResult`, `AsyncOptions` (durée simulée).
- `ThreadedBehaviour` et `Agent::addThreadedBehaviour()` : compatibilité
  pour le code bloquant. `PythonBehaviour` tourne dans son propre thread.
  `acl_receive()` et `transport().receive()` restent utilisables dans un
  agent : ils lisent la file par défaut de sa boîte, sans toucher au socket.
- `ITransport::bindPush()` (optionnel) ; un transport maison sans livraison
  poussée reste utilisable (la boîte appelle `receive()` depuis son thread).
- Horloge : `time::setDefaultClock()`, `IClock::isDeterministic()`.
- Événements de log : `acl_unclaimed`, `async_start`, `async_end`,
  `tick_overrun`, `sim_livelock`.
- Tests : `test_multiprotocol`, `test_mailbox_stress`, `test_executor` ;
  suite propre sous ThreadSanitizer (`tests/tsan.supp`).

### Fixed

- **Dernier message perdu quand un agent se termine** (cause de l'échec
  intermittent de `test_contract_net`, "2 REFUSE reçus", 2 fois sur 50).
  `doDelete()` appelait `transport().flush()` puis `_exit(0)` ; or `acl_flush()`
  se contentait de `zmq_close()`, qui rend la main sans attendre : le linger
  ZMQ n'est respecté que par `zmq_ctx_term()`. `_exit` tuait donc les threads
  d'E/S avant l'envoi du REFUSE ou de l'INFORM final. `acl_flush()` ferme
  maintenant tous les sockets puis termine le contexte, ce qui attend la
  livraison (au plus le linger de 2 s). Contrepartie : un agent qui se termine
  avec un message adressé à un destinataire absent attend jusqu'à 2 s.
  Après correction : 200 exécutions consécutives de `test_contract_net` sans
  échec.

- **Fichier IPC du processus parent supprimé par un agent fils.** Après un
  `fork()`, le fils héritait de la table des sockets PULL du parent ; fermer
  ces entrées supprimait le fichier `/tmp/acl_<nom>` sur lequel le parent
  écoutait encore. Les entrées héritées sont désormais oubliées, sans
  fermeture ni suppression.

- **`acl_receive()` sur un même nom depuis plusieurs threads** : les appels à
  `zmq_poll` / `zmq_msg_recv` sur le même socket PULL étaient concurrents
  (comportement indéfini, un socket ZMQ n'étant pas thread-safe). Ils sont
  maintenant sérialisés par socket, et `acl_unlink()` attend la fin d'une
  lecture en cours avant de fermer le socket. Dans un agent, un seul thread
  lit désormais le socket (voir "Changed").

- **Moniteur UDP** : `sendMsgMonitor()` envoyait toujours 1 024 octets à
  partir d'un message plus court (lecture hors du tampon). Il envoie
  désormais le texte et son zéro final.

- **`OneShotBehaviour` - `action()` n'était jamais exécutée.** L'ordonnanceur
  (`Agent::exthread`) testait `done()` *avant* d'appeler `action()` ; comme
  `OneShotBehaviour::done()` retourne `true`, le behaviour était inerte alors
  qu'il est documenté dans quatre tutoriels. La boucle est désormais
  `do { action(); } while (!done())` : tout behaviour s'exécute au moins une
  fois, ce qui correspond déjà à l'ordre utilisé par `SequentialBehaviour`
  et `FSMBehaviour` pour leurs sous-behaviours.

- **`ParallelBehaviour`** - même inversion `done()`/`action()` sur les enfants :
  un `OneShotBehaviour` enfant n'était jamais exécuté. Les enfants terminés sont
  maintenant suivis explicitement, `onEnd()` n'est appelé qu'une seule fois par
  enfant, et `done()` s'appuie sur cet état.

- **`Agent::getAttribut()`** - retournait systématiquement une chaîne vide sans
  consulter la table des attributs. Retourne maintenant la valeur posée par
  `setAttribut()` (chaîne vide si l'attribut n'existe pas).

- **`Agent::removeBehaviour()`** - déclarée dans `Agent.hpp` mais jamais définie :
  toute utilisation provoquait une erreur de link. Implémentée dans `Agent.cpp`
  (retrait de la liste d'exécution ; à appeler avant `init()`).

- **`WakerBehaviour`** - garde sur un timer déjà à zéro (le décrément d'un
  `unsigned int` nul repartait à `UINT_MAX`).

### Added

- **`test_exit_flush`** - 20 tours : un agent envoie 20 messages puis se
  termine aussitôt par `doDelete()` ; aucun des 400 messages ne doit manquer
  (avant correction : jusqu'à 18 perdus par exécution).

- **Socle temps et hasard (refonte du modèle d'exécution, étape E0)** - aucun
  changement de comportement :
  - `gagent::time` (`include/gagent/time/Clock.hpp`) : `IClock`, `RealClock`,
    `VirtualClock`, `currentClock()` par thread et `ClockScope` ; temps entier
    en microsecondes (`Duration`, `TimePoint`).
  - `gagent::random` (`include/gagent/random/Random.hpp`) : générateur
    xoshiro256** et SplitMix64, flux dérivés par étiquette
    (`Rng::derive(graine, "alice->bob")`), `below()` sans biais, `bernoulli()`.
  - `gagent::laws` (`include/gagent/random/Laws.hpp`) : lois de durée
    `constant`, `uniform`, `exponential`, `lognormal`, `empirical`, arrondies
    à la microseconde.
  - `Logger` : horodatage par `currentClock()` ; sous une `VirtualClock`, champ
    `"vt_us"` après `"ts"` ; `setJsonSink()` pour écrire les lignes JSON dans
    un flux. Format inchangé en temps réel.
  - Option CMake `GAGENT_SANITIZE` (`thread`, `address`, `undefined`).
  - `test_clock_random` - 54 assertions : vecteurs de référence SplitMix64,
    xoshiro256** et FNV-1a, statistiques des lois sur 10^6 tirages, format
    ISO 8601 comparé à `gmtime()`, trace JSON identique octet pour octet à
    graine égale.

- **`test_behaviours`** - 13 assertions couvrant l'exécution unique de
  `OneShotBehaviour` via l'ordonnanceur, `removeBehaviour()`, le cycle
  `addAttribut`/`setAttribut`/`getAttribut`, et les composites
  `ParallelBehaviour` / `SequentialBehaviour` avec enfants `OneShot`.

---

## [1.0.0] - 2026-04-02

### Added

- **`ITransport`** (`include/gagent/messaging/ITransport.hpp`) - interface abstraite
  de transport FIPA : `bind`, `send`, `receive`, `unlink`, `flush`. Permet de brancher
  n'importe quel mécanisme de transport sans toucher aux protocoles.

- **`ZmqTransport`** (`include/gagent/messaging/ZmqTransport.hpp`) - implémentation
  ZeroMQ de `ITransport`. Délègue aux fonctions `acl_*` de `AclMQ.hpp`.
  Instancié automatiquement par `Agent` si aucun transport n'est injecté.

- **`MockTransport` + `MockBus`** (`include/gagent/messaging/MockTransport.hpp`) -
  transport en mémoire partagée pour les tests unitaires. `receive()` retourne
  immédiatement sans bloquer, ce qui permet de piloter les state machines tick par tick.

- **`Agent::transport()`** / **`Agent::setTransport()`** - accès et injection du
  transport de messagerie. Appeler `setTransport()` avant `init()` pour substituer
  `ZmqTransport` par un transport custom (email, HTTP, mock...).

- **`RequestParticipant::prepareAgree()`** - callback conforme FIPA SC00026H §3.4.
  Retourner `true` pour envoyer `AGREE` immédiatement (traitement long), puis laisser
  `handleRequest()` s'exécuter avant d'envoyer `INFORM`/`FAILURE`.

- **`RequestParticipant::onStart()`** - pré-bind du socket de réception dès le
  démarrage du behaviour (évite la perte du premier message).

- **`test_mock_transport`** - 4 scénarios, 17 assertions, temps d'exécution < 0.1s :
  Request sync, Request AGREE+INFORM, Request REFUSE, ContractNet complet.

- **`zmq_log_error()`** (`AclMQ.hpp`) - helper de log JSON pour les erreurs ZMQ
  (`zmq_socket`, `zmq_bind`, `zmq_connect`).

### Changed

- **Protocoles FIPA** (`ContractNet`, `Request`, `SubscribeNotify`) - utilisent
  `this_agent->transport()` au lieu d'appeler directement les fonctions ZMQ.
  Aucun changement d'API pour le code utilisateur existant.

- **`PythonBehaviour`** - utilise `this_agent->transport()` pour `send`/`receive`.

- **`Agent::_init()`** - fork fatal : `fork() == -1` lève `InitializationException`
  au lieu de continuer silencieusement.

- **`AMSClient::write()`** - résultat de `write()` vérifié, retour d'erreur si
  écriture incomplète.

- **`AgentFactory`** - appels `::write()` sur fd de migration marqués `(void)` (réponse
  intentionnellement ignorée, connexion peut être en train de fermer).

- **`acl_receive()`** - retry sur `EINTR` (signal reçu pendant `zmq_poll`) au lieu
  de retourner `nullopt` immédiatement.

- Mode dégradé AMS : l'agent démarre sans exception si l'AMS est absent, log
  `status: degraded_no_ams` au lieu de `status: active`.

### Removed

- **`Agent::control_message()`** - thread mort (boucle infinie sur une POSIX mqueue
  que personne n'écrit). Suppression du thread, de la méthode et de sa déclaration.

- **`SIG_AGENT_INFORM_PARENT`** - macro en collision avec `SIG_AGENT_TRANSIT`
  (même valeur `__SIGRTMIN+7`), jamais utilisée.

- **`CommunicationManager` CORBA** - stubs et infrastructure inutilisés supprimés.

---

## [0.9.0] - 2025-12-13

### Added
- Comprehensive README.md with full documentation
- CMake-based unified build system
- CI/CD pipeline with GitHub Actions
- Logger system for centralized logging
- ErrorHandler with custom exception types
- BehaviourFactory for dynamic behaviour creation
- **CommunicationManager** - Unified communication protocol manager
- **UDPChannel** - Improved non-blocking UDP communication
- **MQChannel** - Enhanced message queue handling
- **CORBAChannel** - Infrastructure for CORBA integration
- CONTRIBUTING.md guidelines
- LICENSE file (MIT)
- .clang-format for code formatting
- Code quality checks in CI
- BUGFIXES.md documentation
- Docker support with multi-stage builds
- Examples with modern C++ practices
- Automated build scripts

### Changed
- Updated C++ standard requirement to C++17
- Improved project structure documentation
- Enhanced build configuration with options
- **AgentCore**: Complete signal handling (SIGINT, SIGTERM, SIGQUIT)
- **Agent**: Graceful agent deletion with proper cleanup
- **Message Queue**: Safe buffer handling without overflows

### Fixed
- **Critical**: Signal handling now properly terminates all child processes
- **Critical**: Agent deletion uses SIGTERM before SIGKILL
- **Critical**: Message queue name generation buffer overflow
- **Critical**: Zombie process prevention with proper waitpid()
- **Critical**: Message queue cleanup on agent termination
- Race conditions in signal handlers
- Memory leaks in message queue name allocation
- Resource cleanup on agent shutdown
- Process group management
- Documentation for build process
- Missing license information

### Security
- Fixed buffer overflow in get_msg_queue_name()
- Added bounds checking for string operations
- Proper null termination in all buffers
- Resource cleanup to prevent leaks

## [0.8.0] - 2023-XX-XX

### Added
- Initial FIPA-compliant agent platform
- UDP-based communication
- Qt5 visualization support
- Behaviour system (Simple, Cyclic, Ticker)
- ACL message parsing
- Directory Facilitator service
- Agent lifecycle management
- CORBA interface support

### Known Issues
- Memory management needs smart pointer migration
- Signal handling incomplete for SIGTERM/SIGINT
- Race conditions in thread synchronization
- TODO: chldpid cleanup in Agent.cpp

