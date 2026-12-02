# Experiment: a real LLM plans, the PDDL guard checks

This experiment is reported in the SoftwareX article on gAgent. It measures
what the action guard of `LlmAgent` does with a real language model: how
often the first plan written by the model is wrong, whether the model
corrects it after the guard has returned the reason of the refusal, and
whether an invalid plan can reach execution.

The agent is a variant of `examples/llm_planner.cpp` (`llm_guard.cpp`):

- tool `execute_plan`, which acts on the world and is therefore checked by
  `PddlPlanValidator` (domain `pddl/blocks-domain.pddl`);
- optionally the tool `pddl_plan` (argument `1`), which asks S-Planner for
  a plan. With argument `0` the model must write its plan itself.

The request gives the model the initial state and the goal in PDDL.

| Problem       | Initial state                               | Goal                  | Optimal plan |
|---------------|---------------------------------------------|-----------------------|--------------|
| `p1-tower`    | a, b, c on the table                        | a on b on c           | 4 actions    |
| `p2-sussman`  | c on a; a, b on the table (Sussman anomaly) | a on b on c           | 6 actions    |
| `p3-reverse5` | a on b on c on d on e                       | e on d on c on b on a | 10 actions   |

## Results (2 December 2026)

OpenAI models `gpt-5.4-mini` and `gpt-5.5`, default parameters; gAgent 2.0.1.
Raw data: `results/<model>/<problem>-t<tool>/<run>/`, with `out.txt`
(output of the agents), `llm.jsonl` (each call to the model: new input,
tool calls, text, tokens) and `wall.txt` (duration in seconds).


| model        | problem-tool   | runs | 1st plan accepted | runs with rejection | rejections | goal reached | used pddl_plan | median LLM calls | median time (s) | tokens |
|--------------|----------------|------|-------------------|---------------------|------------|--------------|----------------|------------------|-----------------|--------|
| gpt-5.4-mini | p1-tower-t0    | 10   | 9                 | 1                   | 1          | 10           | 0              | 2                | 2.4             | 7073   |
| gpt-5.4-mini | p1-tower-t1    | 5    | 5                 | 0                   | 0          | 5            | 5              | 3                | 3.2             | 6741   |
| gpt-5.4-mini | p2-sussman-t0  | 10   | 2                 | 8                   | 8          | 10           | 0              | 3                | 3.2             | 10575  |
| gpt-5.4-mini | p2-sussman-t1  | 5    | 5                 | 0                   | 0          | 5            | 5              | 3                | 3.6             | 6954   |
| gpt-5.4-mini | p3-reverse5-t0 | 10   | 6                 | 4                   | 17         | 7            | 0              | 2                | 2.6             | 21465  |
| gpt-5.4-mini | p3-reverse5-t1 | 5    | 5                 | 0                   | 0          | 5            | 5              | 3                | 3.5             | 7734   |
| gpt-5.5      | p1-tower-t0    | 10   | 10                | 0                   | 0          | 10           | 0              | 2                | 4.3             | 7292   |
| gpt-5.5      | p2-sussman-t0  | 10   | 10                | 0                   | 0          | 10           | 0              | 2                | 5.7             | 8886   |
| gpt-5.5      | p3-reverse5-t0 | 10   | 10                | 0                   | 0          | 10           | 0              | 2                | 8.6             | 11142  |


In short:

- Without `pddl_plan`, the first plan of `gpt-5.4-mini` was wrong in 13 of
  30 runs (8 of 10 on the Sussman anomaly). After the refusal, the model
  corrected its plan in 10 of these 13 runs. In the 3 other runs
  (`p3-reverse5`), it gave up after several refusals and reported the
  failure to the client.
- `gpt-5.5` wrote a correct plan at the first attempt in all 30 runs.
- With `pddl_plan`, `gpt-5.4-mini` always asked S-Planner for a plan first
  (15 of 15 runs) and reached the goal.
- In all 75 runs, no invalid plan was executed.

The answers of a language model are not deterministic, so a new run will
not give exactly the same numbers; the raw logs above are the data of the
article.

## Running it again

gAgent must be built with S-Planner, and the Python bridge needs the
`openai` package (`pip install ./python[openai]`).

```
cmake -S . -B build -DGAGENT_WITH_SPLANNER=ON && cmake --build build -j
export OPENAI_API_KEY=...
cd experiments/llm_guard
./run.sh gpt-5.4-mini p2-sussman 0 10     # model, problem, pddl_plan tool (0|1), runs
python3 analyse.py                        # table above, from results/
```

`run.sh` overwrites `results/<model>/<problem>-t<tool>/`. The calls to the
model are recorded by `hook/sitecustomize.py`, loaded through `PYTHONPATH`;
it wraps the OpenAI client and changes nothing else.
