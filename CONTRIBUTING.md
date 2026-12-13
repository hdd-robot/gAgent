# Contribuer à gAgent

Merci de votre intérêt pour gAgent. Ce document dit comment signaler un
problème, demander de l'aide et proposer une modification.

Le dépôt de référence est sur Codeberg :
<https://codeberg.org/hdd-robot/gAgent>. Les tickets, les demandes de
fusion (pull requests) et les discussions s'y font. Les tickets se
lisent sans compte ; il faut un compte Codeberg (gratuit) pour en ouvrir.

## Signaler un bug

Ouvrez un ticket : <https://codeberg.org/hdd-robot/gAgent/issues>.
Cherchez d'abord si le problème est déjà signalé. Un bon ticket donne :

- la version de gAgent (`git describe --tags`, ou la version du CHANGELOG) ;
- le système, le compilateur et la version de CMake ;
- les commandes lancées et ce qui s'est passé (message d'erreur complet,
  sortie de `ctest --output-on-failure`) ;
- si possible, un petit programme qui reproduit le problème. Un
  programme qui tourne en simulation (`SimTransport`) ou avec
  `MockTransport` est l'idéal : il se rejoue à l'identique.

Pour une faille de sécurité (en particulier en mode cluster), écrivez
plutôt directement au mainteneur, sans ticket public.

## Demander de l'aide

Ouvrez un ticket avec l'étiquette « question ». Lisez d'abord la
documentation (`doc/`, construite avec Sphinx) : le guide de démarrage
`QUICKSTART.md`, les tutoriels et le guide de migration vers la
version 2 (`doc/pages/migration.rst`).

## Proposer une modification

1. Pour un changement important (nouvelle fonction, changement d'API),
   ouvrez d'abord un ticket pour en discuter.
2. Faites un fork sur Codeberg, puis clonez-le :
   `git clone https://codeberg.org/VOTRE_COMPTE/gAgent.git`
3. Créez une branche : `git checkout -b ma-modification`
4. Modifiez le code, ajoutez un test, mettez à jour la documentation
   et la section `[Unreleased]` du `CHANGELOG.md`.
5. Vérifiez que tout compile sans avertissement et que tous les tests
   passent (voir plus bas).
6. Poussez la branche et ouvrez une demande de fusion vers `master`.

L'intégration continue (Woodpecker, `.woodpecker/ci.yaml`) compile le
projet et lance tous les tests sur chaque demande de fusion. Elle doit
être verte avant la fusion.

## Préparer l'environnement

### Dépendances

```bash
# Ubuntu / Debian
sudo apt install build-essential cmake pkg-config flex bison \
    libboost-all-dev libconfig++-dev libzmq3-dev nlohmann-json3-dev \
    python3 python3-venv
```

Les bibliothèques tierces sont installées par le système et trouvées par
CMake (`find_package`) ; elles ne sont jamais copiées dans le dépôt.

Le module optionnel `gagent_splanner` (validation de plans PDDL) demande
en plus S-Planner installé, et l'option `-DGAGENT_WITH_SPLANNER=ON`. Le
module optionnel `gagent_hplanner` (planification hiérarchique HTN) demande
H-Planner installé, un compilateur C++20 pour ce seul module, et l'option
`-DGAGENT_WITH_HPLANNER=ON`. Le module optionnel `gagent_eplanner`
(planification épistémique) demande E-Planner installé, et l'option
`-DGAGENT_WITH_EPLANNER=ON`.

### Compiler et tester

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

### Sanitizers

```bash
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DGAGENT_SANITIZE=thread   # ou address, undefined, address,undefined
cmake --build build-tsan -j"$(nproc)"
cd build-tsan && setarch -R ctest --output-on-failure   # ThreadSanitizer : désactiver l'ASLR sur les noyaux récents
```

### Paquet Python

Le côté Python des agents LLM (`python/gagent_py`) s'installe avec pip :

```bash
pip install ./python               # ou "./python[anthropic]", "./python[openai]"
```

## Règles d'écriture du code

- **C++17**, mis en forme avec `.clang-format` (`clang-format -i fichier.cpp`).
- **Noms** : classes en `PascalCase`, fonctions et méthodes en
  `camelCase`, variables locales en `snake_case`, constantes en
  `UPPER_SNAKE_CASE`, espaces de noms en minuscules.
- **Mémoire** : pointeurs intelligents et RAII, pas de `new` / `delete` nus.
- **Erreurs** : exceptions pour les cas exceptionnels, `std::optional`
  pour une valeur qui peut manquer ; documenter les erreurs possibles.
- **Concurrence** : un `action()` de behaviour ne doit jamais bloquer
  l'agent (voir `doc/pages/behaviours.rst`) ; un calcul long passe par
  `runAsync`. Documenter ce qui est sûr entre threads.
- **Documentation** : commentaires Doxygen pour toute l'API publique.

## Tests

- Un test par fichier dans `tests/`, déclaré dans `tests/CMakeLists.txt`
  avec `add_gagent_test`.
- Préférer `MockTransport` ou la simulation (`SimTransport`, horloge
  simulée) aux vrais processus : le test est rapide et reproductible.
- Tester aussi les cas d'échec (message refusé, délai dépassé, agent absent).
- Aucun test ne doit appeler un vrai LLM ni demander une clé d'API :
  utiliser le fournisseur `echo`, un faux client ou le rejeu
  (`replay_path`).

## Messages de commit

Une seule ligne, en français, qui dit ce que fait le commit (par
exemple : « Protocole Propose : délai de réponse configurable »).

## Fonctionnement du projet

gAgent est développé au LISV (UVSQ, Université Paris-Saclay) et maintenu
par Halim Djerroud. Le mainteneur relit les tickets et les demandes de
fusion et décide de leur intégration. La réponse vient en général sous
deux semaines ; ce délai n'est pas garanti. Les versions suivent le
versionnage sémantique (`MAJEUR.MINEUR.CORRECTIF`) et sont décrites dans
`CHANGELOG.md`.

## Code de conduite

Soyez respectueux et bienveillants. Les critiques portent sur le code,
jamais sur les personnes. Le mainteneur peut fermer une discussion ou
bloquer un compte qui ne respecte pas cette règle.

## Licence

En contribuant, vous acceptez que votre contribution soit publiée sous la
licence GNU GPL version 3 ou ultérieure (GPL-3.0-or-later), comme le reste
du projet.
