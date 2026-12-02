"""
analyse.py - Bilan des essais de run.sh (un tableau par modèle et condition).

    python3 analyse.py [results]

Pour chaque essai, à partir du journal du LLM (llm.jsonl) et de la sortie :
  - verdict du garde-fou sur le premier plan écrit par le modèle ;
  - nombre de plans refusés ;
  - but atteint (un plan a été exécuté, donc accepté par le garde-fou) ;
  - appels à l'outil pddl_plan, appels au modèle, durée, jetons.
"""
import json
import os
import statistics as st
import sys

R = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "results")


def essai(d):
    out = open(os.path.join(d, "out.txt"), encoding="utf8").read()
    log = os.path.join(d, "llm.jsonl")
    recs = [json.loads(l) for l in open(log, encoding="utf8")] if os.path.exists(log) else []
    # Réponse de gAgent à chaque appel d'outil : dernier message 'tool' de la requête suivante.
    replies = [r["last_in"][-1]["content"] for r in recs
               if r["last_in"] and r["last_in"][-1].get("role") == "tool"]
    verdicts = [not x.startswith("erreur") for x in replies
                if x.startswith("erreur") or x.startswith('{"executed"')]
    return dict(
        first_ok=verdicts[0] if verdicts else None,
        rejected=sum("refusé par pddl" in x for x in replies),
        executed="[constructeur] exécute le plan" in out,
        asked=sum(c["name"] == "pddl_plan" for r in recs for c in r["calls"]),
        calls=len(recs),
        wall=float(open(os.path.join(d, "wall.txt")).read()),
        tokens=sum((r.get("usage") or {}).get("total_tokens", 0) for r in recs),
    )


cols = ["model", "problem-tool", "runs", "1st plan accepted", "runs with rejection",
        "rejections", "goal reached", "used pddl_plan", "median LLM calls",
        "median time (s)", "tokens"]
print(" | ".join(cols))
for m in sorted(os.listdir(R)):
    for cond in sorted(os.listdir(os.path.join(R, m))):
        base = os.path.join(R, m, cond)
        runs = [essai(os.path.join(base, i)) for i in sorted(os.listdir(base), key=int)]
        row = [m, cond, len(runs),
               sum(r["first_ok"] is True for r in runs),
               sum(r["rejected"] > 0 for r in runs),
               sum(r["rejected"] for r in runs),
               sum(r["executed"] for r in runs),
               sum(r["asked"] > 0 for r in runs),
               st.median(r["calls"] for r in runs),
               round(st.median(r["wall"] for r in runs), 1),
               sum(r["tokens"] for r in runs)]
        print(" | ".join(str(v) for v in row))
