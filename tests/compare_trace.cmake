# compare_trace.cmake - exécute un programme qui écrit une trace JSON Lines,
# puis la compare octet pour octet à une trace de référence versionnée.
#
#   cmake -DEXE=<programme> -DARGS="--seed;42" -DOUT=<trace produite>
#         -DREF=<trace de référence> -P compare_trace.cmake
#
# Si un changement voulu modifie la trace (format, protocole...), régénérer la
# référence : <programme> --seed 42 --trace <REF>, et expliquer l'écart dans
# le message de commit.

execute_process(COMMAND ${EXE} ${ARGS} --trace ${OUT}
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
message("${out}")
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "le programme a échoué (code ${rc}) : ${err}")
endif()

execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${OUT} ${REF}
                RESULT_VARIABLE diff)
if(NOT diff EQUAL 0)
    message(FATAL_ERROR "trace différente de la référence ${REF} (produite : ${OUT})")
endif()
message("trace identique à la référence ${REF}")
