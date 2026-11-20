"""Réfléchit 5 s avant chaque réponse (test de réactivité de l'agent)."""
import os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class Slow(gagent_py.Agent):
    def on_message(self, msg):
        time.sleep(5)
        return self.send("probe", "inform", "réfléchi")


Slow().run()
