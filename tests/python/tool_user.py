"""Script factice qui se sert des outils de l'agent C++.

Message « tools? » : répond la liste des outils reçue au démarrage.
{"tool": nom, "args": {...}} → appelle l'outil, puis répond son résultat
(JSON), « refus(<validateur>): <raison> » ou « erreur: <raison> ».
{"send_to": nom, "content": texte} → envoie ce message ; s'il est refusé
par un validateur, répond « rejeté(<validateur>): <raison> ».
"""
import json, os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "python"))
import gagent_py


class ToolUser(gagent_py.Agent):
    def on_start(self):
        self.waiting = {}   # call_id → message à qui répondre

    def on_message(self, msg):
        if msg.content == "tools?":
            names = ",".join(t["name"] for t in self.tools)
            ok = all("description" in t and "inputSchema" in t for t in self.tools)
            return self.reply(msg, "inform", names + (" (format MCP)" if ok else " (format ?)"))
        req = json.loads(msg.content)
        if "send_to" in req:
            self.last = msg
            return self.send(req["send_to"], "inform", req.get("content", ""))
        call = self.call_tool(req["tool"], req.get("args"))
        self.waiting[call["call_id"]] = msg
        return call

    def on_tool_result(self, r):
        msg = self.waiting.pop(r.call_id)
        if r.ok:
            text = json.dumps(r.content)
        elif r.rejected_by:
            text = f"refus({r.rejected_by}): {r.error}"
        else:
            text = "erreur: " + r.error
        return self.reply(msg, "inform", text)

    def on_action_rejected(self, rej):
        return self.reply(self.last, "inform", f"rejeté({rej.rejected_by}): {rej.error}")


ToolUser().run()
