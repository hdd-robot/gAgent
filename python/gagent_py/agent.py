"""
gagent_py.agent - Classe de base pour les agents Python gAgent

Protocole stdin/stdout (une ligne JSON par événement ou réponse).

Protocole v2 (gAgent 2.0, annoncé par "protocol": 2 dans l'événement start) :

  C++ -> Python : chaque événement porte un "id"
    {"event":"start","id":0,"protocol":2,"system_prompt":"...","model":"...",...}
    {"event":"message","id":7,"msg":{"performative":"request","sender":"alice",...}}
    {"event":"tick","id":8}
    {"event":"timeout","id":7}     # le C++ a renoncé à la réponse à 7
    {"event":"stop","id":9}

  Python -> C++ : la réponse rappelle l'id et porte une liste d'actions ;
  sans "re", les actions sont spontanées (self.emit()).
    {"re":7,"actions":[{"action":"send","to":"bob","msg":{...}}, ...]}
    {"actions":[...]}

Protocole v1 (gAgent 1.x, start sans "protocol") : une action par
événement, sans id - {"action":"send",...}. La bibliothèque choisit le
format d'après l'événement start ; le code de l'agent ne change pas.

Actions : noop, send, delete, suspend, wake, call. Un handler renvoie None
(aucune action), une action (dict) ou une liste d'actions.

Outils (protocole v2) : self.tools liste les outils proposés par l'agent
C++ (format MCP : name, description, inputSchema). self.call_tool(nom,
args) construit l'action d'appel ; le résultat arrive dans
on_tool_result(result), qui peut renvoyer des actions comme les autres
handlers :
    {"action":"call","tool":"add","args":{"a":2},"call_id":"c1"}
    {"event":"tool_result","id":12,"call_id":"c1","tool":"add","ok":true,"content":5}

Garde-fou : un outil qui agit sur le monde peut être refusé par un
validateur de l'agent C++ (result.ok faux, result.rejected_by, raison dans
result.error). Si l'agent valide aussi les messages (validate_send), un
send refusé n'est pas envoyé et on_action_rejected(rejection) est appelé.
"""

from __future__ import annotations

import json
import sys
import threading
from typing import Iterable, List, Optional, Union

Action = dict
Result = Union[None, Action, Iterable[Action]]


class ACLMessage:
    """Représentation d'un message FIPA ACL reçu depuis le C++."""

    def __init__(self, data: dict):
        self.performative    = data.get("performative", "not-understood")
        self.sender          = data.get("sender", "")
        self.content         = data.get("content", "")
        self.ontology        = data.get("ontology", "")
        self.language        = data.get("language", "")
        self.conversation_id = data.get("conversation_id", "")
        self.reply_with      = data.get("reply_with", "")
        self.in_reply_to     = data.get("in_reply_to", "")
        self.protocol        = data.get("protocol", "")

    def __repr__(self) -> str:
        return (f"ACLMessage(performative={self.performative!r}, "
                f"sender={self.sender!r}, content={self.content!r})")


class ToolResult:
    """Résultat d'un appel d'outil (événement tool_result)."""

    def __init__(self, data: dict):
        self.call_id = data.get("call_id", "")
        self.tool    = data.get("tool", "")
        self.ok      = bool(data.get("ok", False))
        self.content = data.get("content")      # valeur JSON si ok
        self.error   = data.get("error", "")    # raison sinon
        self.rejected_by = data.get("rejected_by", "")   # validateur, si refus

    def __repr__(self) -> str:
        return (f"ToolResult(tool={self.tool!r}, call_id={self.call_id!r}, ok={self.ok}, "
                f"{'content' if self.ok else 'error'}="
                f"{self.content if self.ok else self.error!r})")


class ActionRejected:
    """Action refusée par un validateur (événement action_rejected)."""

    def __init__(self, data: dict):
        self.action      = data.get("action", "")
        self.args        = data.get("args", {})
        self.error       = data.get("error", "")
        self.rejected_by = data.get("rejected_by", "")

    def __repr__(self) -> str:
        return f"ActionRejected(action={self.action!r}, error={self.error!r})"


class Agent:
    """
    Classe de base pour un agent Python gAgent.

    Attributs disponibles dans on_start() et les handlers :
      self.config         - dict de configuration envoyé par le C++
      self.system_prompt  - prompt système (depuis config ou défaut)
      self.model          - modèle LLM (depuis config ou défaut)
      self.max_tokens     - longueur max de réponse
      self.max_history    - nb max de tours de conversation conservés

    Surcharger les méthodes on_start, on_message, on_tick, on_timeout,
    on_stop. Retourner None (aucune action), une action (dict) ou une
    liste d'actions. self.emit(action) agit spontanément, à tout moment et
    depuis n'importe quel thread (protocole v2).

    Exemple minimal :

        class MonAgent(gagent_py.Agent):
            def on_message(self, msg):
                return self.send(msg.sender, "inform", "réponse : " + msg.content)

        MonAgent().run()
    """

    # -- Actions helpers ----------------------------------------------

    def send(self, to: str, performative: str, content: str, **kwargs) -> dict:
        """Envoyer un message ACL à un autre agent."""
        msg: dict = {"performative": performative, "content": content}
        msg.update(kwargs)
        return {"action": "send", "to": to, "msg": msg}

    def reply(self, original: ACLMessage, performative: str,
              content: str, **kwargs) -> dict:
        """Répondre à un message en conservant le conversation_id."""
        return self.send(
            original.sender, performative, content,
            conversation_id=original.conversation_id,
            in_reply_to=original.reply_with,
            **kwargs,
        )

    def delete(self) -> dict:
        """Demander la suppression de l'agent."""
        return {"action": "delete"}

    def noop(self) -> dict:
        """Ne rien faire."""
        return {"action": "noop"}

    def suspend(self) -> dict:
        """Suspendre l'agent."""
        return {"action": "suspend"}

    def wake(self) -> dict:
        """Réveiller l'agent."""
        return {"action": "wake"}

    def call_tool(self, tool: str, args: Optional[dict] = None,
                  call_id: Optional[str] = None) -> dict:
        """
        Appeler un outil de l'agent C++. Le résultat arrive dans
        on_tool_result() avec le même call_id (par défaut "c1", "c2"...,
        identique d'une exécution à l'autre).
        """
        if call_id is None:
            self._call_seq = getattr(self, "_call_seq", 0) + 1
            call_id = f"c{self._call_seq}"
        return {"action": "call", "tool": tool, "args": args or {}, "call_id": call_id}

    # -- À surcharger -------------------------------------------------

    def on_start(self) -> Result:
        """Appelé une fois au démarrage, après que self.config est disponible."""
        return None

    def on_message(self, msg: ACLMessage) -> Result:
        """Appelé à chaque message ACL reçu."""
        return None

    def on_tick(self) -> Result:
        """Appelé périodiquement quand aucun message n'arrive."""
        return None

    def on_tool_result(self, result: ToolResult) -> Result:
        """Appelé quand un outil appelé par call_tool() a répondu."""
        return None

    def on_action_rejected(self, rejection: ActionRejected) -> Result:
        """Une action (send) a été refusée par un validateur : elle n'a pas eu lieu."""
        return None

    def on_timeout(self, event_id: int) -> None:
        """
        Le C++ a renoncé à la réponse à l'événement <event_id> (trop lente) :
        une réponse envoyée ensuite sera ignorée. Protocole v2 seulement.
        """

    def on_stop(self) -> None:
        """Appelé avant l'arrêt."""

    # -- Actions spontanées -------------------------------------------

    def emit(self, actions: Result) -> None:
        """
        Envoie des actions sans attendre d'événement (protocole v2), par
        exemple depuis un thread du script. Sans effet en protocole v1.
        """
        lst = self._as_list(actions)
        if self.protocol >= 2 and lst:
            self._write({"actions": lst})

    # -- Boucle principale ---------------------------------------------

    def run(self) -> None:
        """Démarre la boucle événementielle (bloquant)."""
        # Valeurs par défaut (écrasées par la config du start event)
        self.config        = {}
        self.system_prompt = ""
        self.model         = "gpt-4o-mini"
        self.max_tokens    = 200
        self.max_history   = 20
        self.protocol      = 1
        self.tools: List[dict] = []
        self.current_event_id: Optional[int] = None

        for raw_line in sys.stdin:
            line = raw_line.strip()
            if not line:
                continue

            try:
                event = json.loads(line)
            except json.JSONDecodeError:
                continue   # ligne illisible : ignorée

            evt = event.get("event", "")
            self.current_event_id = event.get("id")
            result: Result = None

            if evt == "start":
                self.config        = event
                self.protocol      = int(event.get("protocol", 1))
                self.system_prompt = event.get("system_prompt", self.system_prompt)
                self.model         = event.get("model",         self.model)
                self.max_tokens    = event.get("max_tokens",    self.max_tokens)
                self.max_history   = event.get("max_history",   self.max_history)
                self.tools         = event.get("tools", [])
                result = self.on_start()

            elif evt == "message":
                result = self.on_message(ACLMessage(event.get("msg", {})))

            elif evt == "tick":
                result = self.on_tick()

            elif evt == "tool_result":
                result = self.on_tool_result(ToolResult(event))

            elif evt == "action_rejected":
                result = self.on_action_rejected(ActionRejected(event))

            elif evt == "timeout":
                self.on_timeout(event.get("id"))
                continue   # pas de réponse à un timeout

            elif evt == "stop":
                self.on_stop()
                break

            self._respond(self.current_event_id, result)

    # -- Format des réponses ------------------------------------------

    _lock = threading.Lock()

    @staticmethod
    def _as_list(result: Result) -> List[Action]:
        if result is None:
            return []
        if isinstance(result, dict):
            return [result]
        return [a for a in result if a]

    def _respond(self, event_id: Optional[int], result: Result) -> None:
        actions = self._as_list(result)
        if self.protocol >= 2:
            self._write({"re": event_id, "actions": actions})
        else:
            # v1 : exactement une action par événement
            self._write(actions[0] if actions else {"action": "noop"})

    def _write(self, obj: dict) -> None:
        with self._lock:   # emit() peut venir d'un autre thread
            print(json.dumps(obj, ensure_ascii=False), flush=True)
