# gagent-py

Côté Python des agents LLM de [gAgent](https://codeberg.org/hdd-robot/gAgent).
Un agent C++ (`PythonBehaviour`, `LlmAgent`) lance un script Python et
dialogue avec lui ; ce paquet fournit ce dialogue (`gagent_py.Agent`) et
des fournisseurs LLM prêts à l'emploi (`gagent_py.llm`).

## Installation

Depuis la racine du dépôt gAgent :

```bash
pip install ./python                 # sans fournisseur réel (mode "echo")
pip install "./python[anthropic]"    # ou [openai] (sert aussi pour Ollama), [tous]
```

## Utilisation

```python
from gagent_py.llm import connect, Assistant
Assistant(connect("anthropic")).run()     # ou "openai", "ollama", "echo"
```

Documentation complète : `doc/pages/python_agent.rst` dans le dépôt gAgent.

## gagent-trace

Le paquet fournit aussi `gagent-trace`, qui lit les journaux JSON de gAgent
(`GAGENT_LOG_DIR`, `GAGENT_LOG`) : fusion des journaux de plusieurs
processus, suivi d'une conversation, recherche de ce qui s'est mal passé,
diagramme de séquence. Bibliothèque standard seulement.

```bash
gagent-trace check logs/            # ou : python3 -m gagent_py.trace check logs/
gagent-trace seq logs/ --format mermaid
```

Documentation : `doc/pages/logging.rst`.

Licence : GPL-3.0-or-later.
