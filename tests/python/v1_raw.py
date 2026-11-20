"""Script protocole v1 brut (sans gagent_py) : une action par événement,
sans id. Lent (4 s) sur « lent » pour tester le rattrapage du décalage."""
import json, sys, time

for line in sys.stdin:
    ev = json.loads(line)
    kind = ev.get("event")
    if kind == "stop":
        break
    if kind == "message":
        content = ev["msg"]["content"]
        if content == "lent":
            time.sleep(4)
        out = {"action": "send", "to": "probe",
               "msg": {"performative": "inform", "content": "v1 : " + content}}
    else:
        out = {"action": "noop"}
    print(json.dumps(out), flush=True)
