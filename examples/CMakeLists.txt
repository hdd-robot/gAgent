find_package(Boost COMPONENTS thread system filesystem REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(ZMQ REQUIRED libzmq)

function(add_gagent_example target source)
    add_executable(${target} ${source})
    add_dependencies(${target} gagent)
    target_include_directories(${target} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_BINARY_DIR}/src/messaging
        ${ZMQ_INCLUDE_DIRS}
    )
    target_link_libraries(${target} gagent config++ ${ZMQ_LIBRARIES})
endfunction()

add_gagent_example(improved_agent      improved_agent.cpp)
add_gagent_example(demo_visualization  demo_visualization.cpp)
add_gagent_example(llm_agent           llm_agent.cpp)
add_gagent_example(sim_delegation     sim_delegation.cpp)

# L'exemple de délégation simulée est aussi un test : sa trace (graine 42)
# doit être identique, octet pour octet, à la référence versionnée.
if(BUILD_TESTS)
    add_test(NAME example_sim_delegation
             COMMAND ${CMAKE_COMMAND}
                     -DEXE=$<TARGET_FILE:sim_delegation>
                     "-DARGS=--seed;42"
                     -DOUT=${CMAKE_CURRENT_BINARY_DIR}/sim_delegation_seed42.jsonl
                     -DREF=${CMAKE_SOURCE_DIR}/tests/data/sim_delegation_seed42.jsonl
                     -P ${CMAKE_SOURCE_DIR}/tests/compare_trace.cmake)
endif()

# Planification PDDL (gagent_splanner) : avec -DGAGENT_WITH_SPLANNER=ON
if(GAGENT_WITH_SPLANNER)
    add_gagent_example(pddl_check      pddl_check.cpp)
    target_link_libraries(pddl_check gagent_splanner)
    target_compile_definitions(pddl_check PRIVATE GAGENT_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_gagent_example(llm_planner     llm_planner.cpp)
    target_link_libraries(llm_planner gagent_splanner)
    target_compile_definitions(llm_planner PRIVATE GAGENT_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    # Expérience de l'article SoftwareX (experiments/llm_guard) : un vrai LLM, une clé
    set(LLM_GUARD_DIR ${CMAKE_SOURCE_DIR}/experiments/llm_guard)
    add_gagent_example(llm_guard_experiment ${LLM_GUARD_DIR}/llm_guard.cpp)
    target_link_libraries(llm_guard_experiment gagent_splanner)
    target_compile_definitions(llm_guard_experiment PRIVATE EXP_DIR="${LLM_GUARD_DIR}")
endif()

# Planification hiérarchique HTN (gagent_hplanner) : avec -DGAGENT_WITH_HPLANNER=ON
if(GAGENT_WITH_HPLANNER)
    add_gagent_example(htn_check       htn_check.cpp)
    target_link_libraries(htn_check gagent_hplanner)
    target_compile_definitions(htn_check PRIVATE GAGENT_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_gagent_example(htn_robot       htn_robot.cpp)
    target_link_libraries(htn_robot gagent_hplanner)
    target_compile_definitions(htn_robot PRIVATE GAGENT_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# Planification épistémique (gagent_eplanner) : avec -DGAGENT_WITH_EPLANNER=ON
if(GAGENT_WITH_EPLANNER)
    add_gagent_example(epistemic_check epistemic_check.cpp)
    target_link_libraries(epistemic_check gagent_eplanner)
    add_gagent_example(epistemic_meeting epistemic_meeting.cpp)
    target_link_libraries(epistemic_meeting gagent_eplanner)
    target_compile_definitions(epistemic_meeting PRIVATE GAGENT_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(epistemic_check PRIVATE GAGENT_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# Les exemples de planification sont aussi des tests (sans clé, sans réseau).
if(GAGENT_WITH_SPLANNER AND BUILD_TESTS)
    add_test(NAME example_pddl_check COMMAND pddl_check)
    set_tests_properties(example_pddl_check PROPERTIES
        PASS_REGULAR_EXPRESSION "refusé par pddl : step 1.*Garde-fou, plan calculé :.*ok=1")
    add_test(NAME example_llm_planner COMMAND llm_planner)
    set_tests_properties(example_llm_planner PROPERTIES
        ENVIRONMENT "GAGENT_LLM=demo"
        TIMEOUT 60
        PASS_REGULAR_EXPRESSION "réponse \\(inform\\) : Tour construite en 4 étapes")
endif()
if(GAGENT_WITH_HPLANNER AND BUILD_TESTS)
    add_test(NAME example_htn_check COMMAND htn_check)
    set_tests_properties(example_htn_check PROPERTIES
        PASS_REGULAR_EXPRESSION "refusé \\(unknown-action\\).*Nouveau plan \\(solved\\) : \\(load box2 lab\\) \\(move lab hall\\)")
    add_test(NAME example_htn_robot COMMAND htn_robot)
    set_tests_properties(example_htn_robot PROPERTIES
        PASS_REGULAR_EXPRESSION "collegue : porte box2.*plan de 0 actions \\(replanification 1\\).*fin : succès.*cuisine : oui")
endif()
if(GAGENT_WITH_EPLANNER AND BUILD_TESTS)
    add_test(NAME example_epistemic_meeting COMMAND epistemic_meeting)
    set_tests_properties(example_epistemic_meeting PROPERTIES
        PASS_REGULAR_EXPRESSION "plan tell_alice_bob tell_alice_carol.*CONFIRM de bob.*CONFIRM de carol.*but atteint.*dave sait si non")
    add_test(NAME example_epistemic_check COMMAND epistemic_check)
    set_tests_properties(example_epistemic_check PROPERTIES
        PASS_REGULAR_EXPRESSION "Plan calculé \\(solved\\) : tell_alice_bob tell_alice_carol.*Subgoals still false: \\(not \\(\\[Kw\\. dave\\] \\(room-a\\)\\)\\).*But atteint : oui")
endif()
