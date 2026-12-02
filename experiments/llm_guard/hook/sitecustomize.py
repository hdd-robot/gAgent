# Journalise chaque appel Chat Completions (requête nouvelle + réponse) dans $GAGENT_EXP_LOG.
import os, json, time
LOG = os.environ.get("GAGENT_EXP_LOG")
if LOG:
    try:
        import openai.resources.chat.completions as _c
        _orig = _c.Completions.create
        def create(self, *a, **kw):
            t = time.time()
            r = _orig(self, *a, **kw)
            m = r.choices[0].message
            rec = {"t": round(time.time() - t, 3),
                   "last_in": [x for x in kw.get("messages", [])[-3:] if x.get("role") in ("user", "tool")],
                   "content": m.content,
                   "calls": [{"name": c.function.name, "args": c.function.arguments} for c in (m.tool_calls or [])],
                   "usage": getattr(r, "usage", None) and r.usage.model_dump()}
            with open(LOG, "a") as f:
                f.write(json.dumps(rec, ensure_ascii=False) + "\n")
            return r
        _c.Completions.create = create
    except Exception as e:
        open(LOG + ".err", "a").write(repr(e) + "\n")
