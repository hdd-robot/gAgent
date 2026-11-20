"""Deux actions par réponse, et une action spontanée émise par un thread."""
import os, sys, threading, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class Multi(gagent_py.Agent):
    def on_start(self):
        def later():
            time.sleep(0.3)
            self.emit(self.send("probe", "inform", "spontané"))
        threading.Thread(target=later, daemon=True).start()

    def on_message(self, msg):
        return [self.send("probe", "inform", "un"), self.send("probe", "inform", "deux")]


Multi().run()
