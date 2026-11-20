"""
gagent_py.llm — Brancher un vrai LLM sur un agent gAgent, outils compris

Un « fournisseur » traduit entre gAgent et l'API d'un LLM : il envoie la
question et la liste des outils de l'agent C++ dans le format du service,
reconnaît dans la réponse les demandes d'outils, les transforme en actions
« call », renvoie au LLM les résultats (tool_result) et, à la fin, répond au
message ACL d'origine.

    import gagent_py
    from gagent_py.llm import connect, Assistant

    Assistant(connect("ollama", model="llama3")).run()      # agent prêt à l'emploi

ou, dans son propre agent :

    llm = connect("anthropic")

    class MonAgent(gagent_py.Agent):
        def on_message(self, msg):
            return llm.decide(self, msg)
        def on_tool_result(self, result):
            return llm.on_tool_result(self, result)

Fournisseurs :
    "anthropic"  Claude, SDK officiel « anthropic » (pip install anthropic) ;
                 clé : ANTHROPIC_API_KEY ; modèle par défaut claude-opus-5-5.
    "openai"     SDK « openai » (pip install openai) ; clé : OPENAI_API_KEY.
    "ollama"     LLM local (https://ollama.com), via son API compatible
                 OpenAI (SDK « openai ») ; adresse : OLLAMA_BASE_URL ou
                 http://localhost:11434/v1.
    "echo"       sans LLM : renvoie le message reçu (essais, pas de clé).

Le SDK d'un fournisseur n'est importé que si on l'utilise. Pour les tests,
connect(..., client=faux_client) remplace le client du SDK.

Chaque conversation ACL (conversation_id, sinon l'expéditeur) a son propre
historique, gardé en entier ; LLM.forget(conversation_id) l'oublie. Une
panne du LLM (réseau, clé refusée…) donne une réponse « failure » avec la
raison, sans arrêter le script. Le garde-fou reste côté C++ : un outil refusé revient au LLM
comme une erreur, avec la raison, et le LLM peut proposer autre chose.
"""

from __future__ import annotations

import json
import os
from typing import Any, Dict, List, Optional, Tuple

from .agent import ACLMessage, Agent, ToolResult

__all__ = ["connect", "LLM", "Assistant", "Turn"]


# ── Ce que les fournisseurs se partagent ────────────────────────────────────

class Turn:
    """Une réponse du LLM : du texte et/ou des demandes d'outils."""

    def __init__(self, text: str = "", calls: Optional[List[Tuple[str, str, Any]]] = None,
                 refused: bool = False):
        self.text = text
        self.calls = calls or []    # [(identifiant du fournisseur, outil, arguments)]
        self.refused = refused      # le modèle a refusé de répondre


class Backend:
    """Interface d'un fournisseur ; l'historique (state) lui appartient."""

    def start(self, system: str) -> list:
        raise NotImplementedError

    def add_user(self, state: list, text: str) -> None:
        raise NotImplementedError

    def complete(self, state: list, tools: List[dict]) -> Turn:
        """Interroge le LLM et ajoute sa réponse à l'historique."""
        raise NotImplementedError

    def add_tool_results(self, state: list, results: List[Tuple[str, str, bool]]) -> None:
        """results : [(identifiant du fournisseur, contenu, erreur ?)], dans l'ordre des appels."""
        raise NotImplementedError


class AnthropicBackend(Backend):
    """Claude, par le SDK officiel « anthropic » (API Messages)."""

    def __init__(self, model: str = "claude-opus-5-5", max_tokens: int = 16000,
                 client: Any = None, fallbacks: bool = True, **client_kwargs):
        if client is None:
            try:
                import anthropic
            except ImportError as e:
                raise ImportError("fournisseur « anthropic » : pip install anthropic") from e
            client = anthropic.Anthropic(**client_kwargs)
        self.client = client
        self.model = model
        self.max_tokens = max_tokens
        self.fallbacks = fallbacks

    def start(self, system):
        return [{"system": system}]          # state[0] : réglages, puis les messages

    def add_user(self, state, text):
        state.append({"role": "user", "content": text})

    def complete(self, state, tools):
        kwargs: Dict[str, Any] = dict(model=self.model, max_tokens=self.max_tokens,
                                      messages=state[1:])
        if state[0]["system"]:
            kwargs["system"] = state[0]["system"]
        if tools:
            kwargs["tools"] = [{"name": t["name"], "description": t.get("description", ""),
                                "input_schema": t.get("inputSchema", {"type": "object"})}
                               for t in tools]
        if self.fallbacks:
            # En cas de refus pour raison de sécurité, l'API rejoue la requête sur
            # un modèle de repli, dans le même appel.
            kwargs["betas"] = ["server-side-fallback-2026-07-01"]
            kwargs["fallbacks"] = "default"
            response = self.client.beta.messages.create(**kwargs)
        else:
            response = self.client.messages.create(**kwargs)

        # Le contenu complet (blocs de réflexion compris) repart tel quel.
        state.append({"role": "assistant", "content": response.content})
        if response.stop_reason == "refusal":
            return Turn(refused=True)
        text = "".join(getattr(b, "text", "") for b in response.content if b.type == "text")
        calls = [(b.id, b.name, b.input) for b in response.content if b.type == "tool_use"]
        return Turn(text=text, calls=calls)

    def add_tool_results(self, state, results):
        # Tous les résultats d'un tour dans un seul message.
        state.append({"role": "user", "content": [
            {"type": "tool_result", "tool_use_id": pid, "content": content, "is_error": err}
            for pid, content, err in results]})


class OpenAIBackend(Backend):
    """API Chat Completions d'OpenAI, et API compatibles (Ollama, vLLM…)."""

    def __init__(self, model: str, client: Any = None, max_tokens: Optional[int] = None,
                 **client_kwargs):
        if client is None:
            try:
                import openai
            except ImportError as e:
                raise ImportError("fournisseur « openai » / « ollama » : pip install openai") from e
            client = openai.OpenAI(**client_kwargs)
        self.client = client
        self.model = model
        self.max_tokens = max_tokens

    def start(self, system):
        return [{"role": "system", "content": system}] if system else []

    def add_user(self, state, text):
        state.append({"role": "user", "content": text})

    def complete(self, state, tools):
        kwargs: Dict[str, Any] = dict(model=self.model, messages=state)
        if tools:
            kwargs["tools"] = [{"type": "function", "function": {
                "name": t["name"], "description": t.get("description", ""),
                "parameters": t.get("inputSchema", {"type": "object"})}} for t in tools]
        if self.max_tokens:
            kwargs["max_tokens"] = self.max_tokens
        m = self.client.chat.completions.create(**kwargs).choices[0].message

        tool_calls = list(getattr(m, "tool_calls", None) or [])
        entry: Dict[str, Any] = {"role": "assistant", "content": m.content or ""}
        if tool_calls:
            entry["tool_calls"] = [{"id": c.id, "type": "function",
                                    "function": {"name": c.function.name,
                                                 "arguments": c.function.arguments}}
                                   for c in tool_calls]
        state.append(entry)
        if getattr(m, "refusal", None):
            return Turn(refused=True)
        calls = []
        for c in tool_calls:
            try:
                args = json.loads(c.function.arguments or "{}")
            except json.JSONDecodeError:
                args = _BadArgs(c.function.arguments)
            calls.append((c.id, c.function.name, args))
        return Turn(text=m.content or "", calls=calls)

    def add_tool_results(self, state, results):
        for pid, content, err in results:
            state.append({"role": "tool", "tool_call_id": pid,
                          "content": ("erreur : " + content) if err else content})


class EchoBackend(Backend):
    """Sans LLM : répond le dernier message reçu, sans jamais appeler d'outil."""

    def start(self, system):
        return []

    def add_user(self, state, text):
        state.append(text)

    def complete(self, state, tools):
        return Turn(text="[echo] " + (state[-1] if state else ""))

    def add_tool_results(self, state, results):
        pass


class _BadArgs:
    """Arguments d'outil qui ne sont pas du JSON (renvoyés en erreur au LLM)."""

    def __init__(self, raw):
        self.raw = raw


def connect(provider: str, model: Optional[str] = None, **kwargs) -> "LLM":
    """
    Crée un LLM prêt à brancher sur un agent.

    Arguments communs : system (prompt système ; par défaut celui envoyé par
    l'agent C++), max_rounds (tours d'outils au plus par message, 8),
    client (client du SDK, pour les tests). Les autres arguments vont au
    fournisseur (max_tokens, base_url, api_key…).
    """
    system = kwargs.pop("system", None)
    max_rounds = kwargs.pop("max_rounds", 8)
    p = provider.lower()
    if p == "anthropic":
        backend: Backend = AnthropicBackend(model=model or "claude-opus-5-5", **kwargs)
    elif p == "openai":
        if not model:
            raise ValueError("fournisseur « openai » : préciser model=…")
        backend = OpenAIBackend(model=model, **kwargs)
    elif p == "ollama":
        if not model:
            raise ValueError("fournisseur « ollama » : préciser model=… (ex. « llama3.1 »)")
        if "client" not in kwargs:
            kwargs.setdefault("base_url", os.environ.get("OLLAMA_BASE_URL",
                                                         "http://localhost:11434/v1"))
            kwargs.setdefault("api_key", "ollama")     # exigée par le SDK, ignorée par Ollama
        backend = OpenAIBackend(model=model, **kwargs)
    elif p == "echo":
        backend = EchoBackend()
    else:
        raise ValueError(f"fournisseur inconnu : {provider!r} "
                         "(anthropic, openai, ollama ou echo)")
    return LLM(backend, system=system, max_rounds=max_rounds)


# ── La boucle : question → outils → réponse ─────────────────────────────────

class _Conversation:
    def __init__(self, msg: ACLMessage, state: list):
        self.msg = msg                         # message auquel on répondra
        self.state = state                     # historique du fournisseur
        self.order: List[str] = []             # identifiants du tour, dans l'ordre
        self.results: Dict[str, Tuple[str, bool]] = {}
        self.pending: Dict[str, str] = {}      # call_id gAgent → identifiant du fournisseur
        self.rounds = 0
        self.queue: List[ACLMessage] = []      # messages arrivés pendant un tour d'outils


class LLM:
    """
    Relie un fournisseur à un agent gagent_py : decide() pour un message,
    on_tool_result() pour un résultat d'outil. Chaque appel renvoie les
    actions à exécuter (à retourner telles quelles par le handler).
    """

    def __init__(self, backend: Backend, system: Optional[str] = None, max_rounds: int = 8,
                 performative: str = "inform"):
        self.backend = backend
        self.system = system
        self.max_rounds = max_rounds
        self.performative = performative
        self._convs: Dict[str, _Conversation] = {}
        self._by_call: Dict[str, str] = {}     # call_id gAgent → clé de conversation

    @staticmethod
    def _key(msg: ACLMessage) -> str:
        return msg.conversation_id or ("from:" + msg.sender)

    @staticmethod
    def format_message(msg: ACLMessage) -> str:
        """Texte présenté au LLM pour un message ACL (à surcharger au besoin)."""
        return f"Message FIPA ACL de {msg.sender} ({msg.performative}) : {msg.content}"

    def decide(self, agent: Agent, msg: ACLMessage) -> List[dict]:
        key = self._key(msg)
        conv = self._convs.get(key)
        if conv and conv.pending:          # un tour d'outils est en cours
            conv.queue.append(msg)
            return []
        if conv is None:
            system = self.system if self.system is not None else getattr(agent, "system_prompt", "")
            conv = self._convs[key] = _Conversation(msg, self.backend.start(system))
        conv.msg = msg
        conv.rounds = 0
        self.backend.add_user(conv.state, self.format_message(msg))
        return self._step(agent, key)

    def on_tool_result(self, agent: Agent, result: ToolResult) -> List[dict]:
        key = self._by_call.pop(result.call_id, None)
        conv = self._convs.get(key) if key else None
        if conv is None or result.call_id not in conv.pending:
            return []                      # résultat d'un appel qui n'est pas le nôtre
        pid = conv.pending.pop(result.call_id)
        if result.ok:
            conv.results[pid] = (json.dumps(result.content, ensure_ascii=False), False)
        else:
            conv.results[pid] = (result.error, True)
        if conv.pending:
            return []                      # attendre les autres résultats du tour
        self._flush_results(conv)
        return self._step(agent, key)

    def forget(self, conversation_id: str) -> None:
        """Oublie l'historique d'une conversation terminée (l'historique n'est pas tronqué)."""
        self._convs.pop(conversation_id, None)

    def _flush_results(self, conv: _Conversation) -> None:
        results = [(pid, *conv.results[pid]) for pid in conv.order]
        conv.order, conv.results = [], {}
        self.backend.add_tool_results(conv.state, results)

    def _step(self, agent: Agent, key: str) -> List[dict]:
        conv = self._convs[key]
        while True:
            if conv.rounds >= self.max_rounds:
                return self._finish(agent, key, "failure",
                                    f"trop d'appels d'outils (plus de {self.max_rounds} tours)")
            conv.rounds += 1
            try:
                turn = self.backend.complete(conv.state, getattr(agent, "tools", []))
            except Exception as e:   # réseau, clé refusée, quota… : l'agent répond quand même
                return self._finish(agent, key, "failure", f"erreur du LLM : {e}")
            if turn.refused:
                return self._finish(agent, key, "failure", "le modèle a refusé de répondre")
            if not turn.calls:
                return self._finish(agent, key, self.performative, turn.text)

            actions = []
            for pid, tool, args in turn.calls:
                conv.order.append(pid)
                if isinstance(args, _BadArgs):     # erreur locale : pas d'appel à gAgent
                    conv.results[pid] = ("arguments : JSON invalide", True)
                    continue
                call = agent.call_tool(tool, args if isinstance(args, dict) else {})
                conv.pending[call["call_id"]] = pid
                self._by_call[call["call_id"]] = key
                actions.append(call)
            if actions:
                return actions
            self._flush_results(conv)              # tout le tour était en erreur locale

    def _finish(self, agent: Agent, key: str, performative: str, text: str) -> List[dict]:
        conv = self._convs[key]
        actions = [agent.reply(conv.msg, performative, text)]
        while conv.queue and not conv.pending:     # messages arrivés entre-temps
            actions += self.decide(agent, conv.queue.pop(0))
        return actions


class Assistant(Agent):
    """Agent prêt à l'emploi : chaque message va au LLM, avec les outils de l'agent C++."""

    def __init__(self, llm: LLM):
        self.llm = llm

    def on_message(self, msg):
        return self.llm.decide(self, msg)

    def on_tool_result(self, result):
        return self.llm.on_tool_result(self, result)
