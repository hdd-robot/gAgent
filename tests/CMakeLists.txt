find_package(Boost COMPONENTS thread system filesystem REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(ZMQ REQUIRED libzmq)
find_package(nlohmann_json 3.2 REQUIRED)

# -- Helpers communs -----------------------------------------------------------

function(add_gagent_test target source)
    add_executable(${target} ${source})
    add_dependencies(${target} gagent)
    target_include_directories(${target} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_BINARY_DIR}/src/messaging
        ${ZMQ_INCLUDE_DIRS}
    )
    target_link_libraries(${target} gagent config++ ${ZMQ_LIBRARIES})
    add_test(NAME ${target} COMMAND ${target})
    if(GAGENT_SANITIZE MATCHES "thread")
        # libzmq non instrumentée : voir tests/tsan.supp
        set_tests_properties(${target} PROPERTIES ENVIRONMENT
            "TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tsan.supp halt_on_error=0 die_after_fork=0")
    endif()
endfunction()

# -- Tests ---------------------------------------------------------------------

# test_gagent : démo legacy sans assertions, exclu de CTest
add_executable(test_gagent main.cpp)
add_dependencies(test_gagent gagent)
target_include_directories(test_gagent PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_BINARY_DIR}/src/messaging
    ${ZMQ_INCLUDE_DIRS}
)
target_link_libraries(test_gagent gagent config++ ${ZMQ_LIBRARIES})
add_gagent_test(two_agents_acl     two_agents_acl.cpp)
add_gagent_test(test_nsap          test_nsap.cpp)
add_gagent_test(test_acl           test_acl.cpp)
add_gagent_test(test_platform      test_platform.cpp)
# Le test lance sa propre plateforme (instance privée) quand elle est construite.
if(BUILD_PLATFORM)
    target_compile_definitions(test_platform PRIVATE
        GAGENT_PLATFORM_BIN="$<TARGET_FILE:gAgentPlatform>")
    add_dependencies(test_platform gAgentPlatform)
    set_tests_properties(test_platform PROPERTIES TIMEOUT 60)
endif()
# Propriétés, durées de vie, abonnements à l'AMS et au DF, cluster
if(BUILD_PLATFORM)
    add_gagent_test(test_platform_watch test_platform_watch.cpp)
    target_compile_definitions(test_platform_watch PRIVATE
        GAGENT_PLATFORM_BIN="$<TARGET_FILE:gAgentPlatform>")
    add_dependencies(test_platform_watch gAgentPlatform)
    set_tests_properties(test_platform_watch PROPERTIES TIMEOUT 60)
endif()
# agentmanager et serveur de contrôle d'un esclave : pas de signal sans pid confirmé
if(BUILD_PLATFORM)
    add_gagent_test(test_agent_signals test_agent_signals.cpp)
    target_compile_definitions(test_agent_signals PRIVATE
        GAGENT_PLATFORM_BIN="$<TARGET_FILE:gAgentPlatform>")
    add_dependencies(test_agent_signals gAgentPlatform)
    set_tests_properties(test_agent_signals PROPERTIES TIMEOUT 120)
endif()
add_gagent_test(test_contract_net      test_contract_net.cpp)
# Iterated Contract Net (SC00030H) : rondes de CFP révisés, simulation
add_gagent_test(test_iterated_contract_net test_iterated_contract_net.cpp)
add_gagent_test(test_subscribe_notify  test_subscribe_notify.cpp)
add_gagent_test(test_request           test_request.cpp)
add_gagent_test(test_concurrent_send   test_concurrent_send.cpp)
add_gagent_test(test_mock_transport    test_mock_transport.cpp)
add_gagent_test(test_behaviours        test_behaviours.cpp)
add_gagent_test(test_clock_random      test_clock_random.cpp)
add_gagent_test(test_exit_flush        test_exit_flush.cpp)
# Journal JSON : enveloppe, fichiers par processus, secrets, identifiant des messages
add_gagent_test(test_logger            test_logger.cpp)
add_gagent_test(test_multiprotocol     test_multiprotocol.cpp)
add_gagent_test(test_mailbox_stress    test_mailbox_stress.cpp)
add_gagent_test(test_mailbox           test_mailbox.cpp)
add_gagent_test(test_executor          test_executor.cpp)
# Serveur de migration, signaux, noms en double
add_gagent_test(test_robustness        test_robustness.cpp)
set_tests_properties(test_robustness PROPERTIES TIMEOUT 180)
# Environnement : écritures, lectures, abonnements, instances
add_gagent_test(test_environment       test_environment.cpp)
target_link_libraries(test_environment nlohmann_json::nlohmann_json)
set_tests_properties(test_environment PROPERTIES TIMEOUT 120)

if(GAGENT_SANITIZE MATCHES "thread")
    # ThreadSanitizer ne prend pas en charge fork() depuis un processus déjà
    # multi-thread ('dup thread with used id') : test_exit_flush lie son
    # socket - donc démarre les threads ZeroMQ - avant de forker ses agents.
    set_tests_properties(test_exit_flush PROPERTIES DISABLED TRUE)
endif()
add_gagent_test(test_sim_transport     test_sim_transport.cpp)
add_gagent_test(test_propose           test_propose.cpp)
add_gagent_test(test_sim_determinism   test_sim_determinism.cpp)
add_gagent_test(test_sim_protocols     test_sim_protocols.cpp)
add_gagent_test(test_sim_faults        test_sim_faults.cpp)
add_gagent_test(test_plan_concurrency  test_plan_concurrency.cpp)
add_gagent_test(test_sub_conversations test_sub_conversations.cpp)
add_gagent_test(test_fsm_timeout       test_fsm_timeout.cpp)
# Protocole Query et langues de contenu
add_gagent_test(test_query_language    test_query_language.cpp)
# Langue de contenu FIPA-SL : fichier d'exemples, arbre, Query
add_gagent_test(test_fipa_sl           test_fipa_sl.cpp)
target_compile_definitions(test_fipa_sl PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# DF et AMS par messages FIPA (SC00023K) : ontologie, agents d'accueil, fichier d'exemples
add_gagent_test(test_fipa_management   test_fipa_management.cpp)
target_compile_definitions(test_fipa_management PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# Les mêmes agents df et ams sur une vraie plateforme (agentplatform --fipa)
if(BUILD_PLATFORM)
    add_gagent_test(test_fipa_platform test_fipa_platform.cpp)
    target_compile_definitions(test_fipa_platform PRIVATE
        GAGENT_PLATFORM_BIN="$<TARGET_FILE:gAgentPlatform>")
    add_dependencies(test_fipa_platform gAgentPlatform)
    set_tests_properties(test_fipa_platform PROPERTIES TIMEOUT 120)
endif()
# Brokering et Recruiting (SC00033H, SC00034H), :reply-to dans les participants
add_gagent_test(test_brokering         test_brokering.cpp)
# Les mêmes protocoles sur une vraie plateforme (agentplatform --fipa)
if(BUILD_PLATFORM)
    add_gagent_test(test_brokering_platform test_brokering_platform.cpp)
    target_compile_definitions(test_brokering_platform PRIVATE
        GAGENT_PLATFORM_BIN="$<TARGET_FILE:gAgentPlatform>")
    add_dependencies(test_brokering_platform gAgentPlatform)
    set_tests_properties(test_brokering_platform PROPERTIES TIMEOUT 120)
endif()
# Réponse différée et annulation : Request, Contract Net
add_gagent_test(test_deferred_reply    test_deferred_reply.cpp)
# Request-When et Request-Whenever (SC00028H) : action faite quand une condition devient vraie
add_gagent_test(test_request_when      test_request_when.cpp)

# Projet extérieur : gAgent installé, find_package(gAgent) et gAgent::gagent
# seuls suffisent (libzmq transmis par la cible exportée).
add_test(NAME test_install_consumer
         COMMAND ${CMAKE_COMMAND}
                 -DBUILD_DIR=${CMAKE_BINARY_DIR}
                 -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/consumer
                 -DWORK=${CMAKE_CURRENT_BINARY_DIR}/install_consumer
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/install_consumer.cmake)
set_tests_properties(test_install_consumer PROPERTIES TIMEOUT 300)

# PythonBehaviour v2 : scripts factices dans tests/python/ (pas de vrai LLM)
add_gagent_test(test_python_behaviour  test_python_behaviour.cpp)
target_compile_definitions(test_python_behaviour PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_python_behaviour nlohmann_json::nlohmann_json)
add_gagent_test(test_python_replay     test_python_replay.cpp)
target_compile_definitions(test_python_replay PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_python_replay nlohmann_json::nlohmann_json)
add_gagent_test(test_tools             test_tools.cpp)
target_compile_definitions(test_tools PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_tools nlohmann_json::nlohmann_json)
add_gagent_test(test_validators        test_validators.cpp)
target_compile_definitions(test_validators PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_validators nlohmann_json::nlohmann_json)
add_gagent_test(test_text_model        test_text_model.cpp)
target_compile_definitions(test_text_model PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_gagent_test(test_llm_agent         test_llm_agent.cpp)
target_compile_definitions(test_llm_agent PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_llm_agent nlohmann_json::nlohmann_json)
# Fournisseurs LLM de gagent_py (faux clients : ni réseau, ni clé)
add_test(NAME test_python_llm
         COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/python/test_llm_providers.py)

# gagent-trace : fusion, conversation, vérifications et diagramme de séquence,
# sur la trace d'une vraie simulation (trace_scenario, SimExecutor).
add_executable(trace_scenario trace_scenario.cpp)
add_dependencies(trace_scenario gagent)
target_include_directories(trace_scenario PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(trace_scenario gagent)
add_test(NAME test_trace_tool
         COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/python/test_trace_tool.py
                 $<TARGET_FILE:trace_scenario> ${CMAKE_CURRENT_BINARY_DIR}/trace_tool)
# Chaque événement du journal JSON émis par le code est décrit dans la
# documentation (doc/pages/log_events.rst et doc/en/pages/log_events.rst).
add_test(NAME test_log_events_doc
         COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/python/test_log_events_doc.py ${CMAKE_SOURCE_DIR})

# Validateur de plans PDDL (gagent_splanner) : avec -DGAGENT_WITH_SPLANNER=ON
if(GAGENT_WITH_SPLANNER)
    add_gagent_test(test_pddl_planner  test_pddl_planner.cpp)
    target_compile_definitions(test_pddl_planner PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(test_pddl_planner gagent_splanner nlohmann_json::nlohmann_json)
    add_gagent_test(test_classical_plan_behaviour test_classical_plan_behaviour.cpp)
    target_link_libraries(test_classical_plan_behaviour gagent_splanner)
    add_gagent_test(test_deorder test_deorder.cpp)
    target_link_libraries(test_deorder gagent_splanner)
endif()

# Planification hiérarchique HTN (gagent_hplanner) : avec -DGAGENT_WITH_HPLANNER=ON
if(GAGENT_WITH_HPLANNER)
    add_gagent_test(test_htn_planner   test_htn_planner.cpp)
    target_compile_definitions(test_htn_planner PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(test_htn_planner gagent_hplanner)
    add_gagent_test(test_htn_plan_behaviour test_htn_plan_behaviour.cpp)
    target_compile_definitions(test_htn_plan_behaviour PRIVATE GAGENT_TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data")
    target_link_libraries(test_htn_plan_behaviour gagent_hplanner)
endif()

# Planification épistémique (gagent_eplanner) : avec -DGAGENT_WITH_EPLANNER=ON
if(GAGENT_WITH_EPLANNER)
    add_gagent_test(test_epistemic_planner test_epistemic_planner.cpp)
    target_compile_definitions(test_epistemic_planner PRIVATE GAGENT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(test_epistemic_planner gagent_eplanner)
    add_gagent_test(test_epistemic_plan_behaviour test_epistemic_plan_behaviour.cpp)
    target_compile_definitions(test_epistemic_plan_behaviour PRIVATE GAGENT_TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data")
    target_link_libraries(test_epistemic_plan_behaviour gagent_eplanner)
endif()
