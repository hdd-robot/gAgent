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
add_gagent_example(sim_negotiation     sim_negotiation.cpp)

# L'exemple de négociation simulée est aussi un test : sa trace (graine 42)
# doit être identique, octet pour octet, à la référence versionnée.
if(BUILD_TESTS)
    add_test(NAME example_sim_negotiation
             COMMAND ${CMAKE_COMMAND}
                     -DEXE=$<TARGET_FILE:sim_negotiation>
                     "-DARGS=--seed;42"
                     -DOUT=${CMAKE_CURRENT_BINARY_DIR}/sim_negotiation_seed42.jsonl
                     -DREF=${CMAKE_SOURCE_DIR}/tests/data/sim_negotiation_seed42.jsonl
                     -P ${CMAKE_SOURCE_DIR}/tests/compare_trace.cmake)
endif()
