"""Source d'une cassette : répond « réponse n°k à <question> » après une
courte réflexion, en reprenant la conversation de la question (reply)."""
import os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class Source(gagent_py.Agent):
    def on_start(self):
        self.count = {}

    def on_message(self, msg):
        k = self.count.get(msg.content, 0) + 1
        self.count[msg.content] = k
        time.sleep(0.05 * k)   # temps de réponse non nul, variable
        return self.reply(msg, "inform", f"réponse n°{k} à {msg.content}")


Source().run()
