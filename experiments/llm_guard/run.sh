#!/bin/bash
# run.sh <modèle> <problème> <outil 0|1> <n> : lance n essais, un dossier par essai
# dans results/<modèle>/<problème>-t<outil>/<i>/ (sortie, journal du LLM, durée).
# Il faut OPENAI_API_KEY, et gAgent construit avec -DGAGENT_WITH_SPLANNER=ON
# (exécutable : $GAGENT_BUILD/examples/llm_guard_experiment, GAGENT_BUILD=build par défaut).
set -e
X=$(cd "$(dirname "$0")" && pwd)
EXE=${GAGENT_BUILD:-$X/../../build}/examples/llm_guard_experiment
: "${OPENAI_API_KEY:?définir OPENAI_API_KEY}"
M=$1; P=$2; T=$3; N=$4
F=$X/pddl/$P.pddl
INIT=$(grep -o "(:init.*)" $F | sed 's/(:init //; s/)$//')
GOAL=$(grep -o "(:goal.*" $F | sed 's/(:goal //; s/))$//')
REQ="Construis la configuration demandée. État initial : $INIT. But : $GOAL."
for i in $(seq 1 $N); do
  D=$X/results/$M/$P-t$T/$i; mkdir -p $D; rm -f $D/*
  S=$(date +%s.%N)
  GAGENT_EXP_LOG=$D/llm.jsonl PYTHONPATH=$X/hook GAGENT_LLM_MODEL=$M timeout 220 $EXE $F $T "$REQ" > $D/out.txt 2>&1 || true
  python3 -c "import sys; print(round(float(sys.argv[1]) - float(sys.argv[2]), 3))" "$(date +%s.%N)" "$S" > $D/wall.txt
done
