"""
gagent_py.complete - Une question au LLM, une réponse en texte

Sans agent ni conversation : un prompt système, un texte, une réponse.

    from gagent_py.complete import complete
    print(complete("anthropic", "Résume ce plan.", system="Tu es concis."))

Utilisé par llm::PythonModel (gAgent C++) en ligne de commande :

    echo '{"provider":"echo","prompt":"bonjour"}' | python3 -m gagent_py.complete
    {"text": "[echo] bonjour"}

Entrée (une ligne JSON) : provider, prompt, et au choix system, model,
max_tokens. Sortie (une ligne JSON) : {"text": ...} ou {"error": ...}.
Entrée et sortie sont en UTF-8, quelle que soit la locale.
Fournisseurs : ceux de gagent_py.llm (anthropic, openai, ollama, echo).
"""

from __future__ import annotations

import json
import sys
from typing import Any, Optional

from .llm import connect

__all__ = ["complete"]


def complete(provider: str, prompt: str, system: str = "", model: Optional[str] = None,
             max_tokens: Optional[int] = None, client: Any = None) -> str:
    """Envoie <prompt> au LLM et rend sa réponse ; lève une exception en cas d'échec."""
    kwargs = {}
    if max_tokens:
        kwargs["max_tokens"] = max_tokens
    if client is not None:
        kwargs["client"] = client
    backend = connect(provider, model=model or None, **kwargs).backend
    state = backend.start(system)
    backend.add_user(state, prompt)
    turn = backend.complete(state, [])
    if turn.refused:
        raise RuntimeError("le modèle a refusé de répondre")
    return turn.text


def main() -> int:
    # Entrée et sortie en UTF-8, quelle que soit la locale.
    try:
        req = json.loads(sys.stdin.buffer.read().decode("utf-8"))
        out = {"text": complete(req["provider"], req["prompt"], req.get("system", ""),
                                req.get("model"), req.get("max_tokens"))}
        line = json.dumps(out, ensure_ascii=False).encode("utf-8")
    except Exception as e:  # toute panne devient une réponse d'erreur
        out = {"error": f"{type(e).__name__}: {e}"}
        line = json.dumps(out).encode("ascii")
    sys.stdout.buffer.write(line + b"\n")
    sys.stdout.buffer.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
