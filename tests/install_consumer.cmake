# install_consumer.cmake - installe gAgent dans un répertoire temporaire, puis
# construit et lance tests/consumer comme le ferait un projet extérieur.
#
#   cmake -DBUILD_DIR=<build de gAgent> -DSRC=<tests/consumer> -DWORK=<répertoire>
#         -P install_consumer.cmake

file(REMOVE_RECURSE ${WORK})

execute_process(COMMAND ${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${WORK}/inst
                RESULT_VARIABLE rc OUTPUT_QUIET ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "installation de gAgent : ${err}")
endif()

execute_process(COMMAND ${CMAKE_COMMAND} -S ${SRC} -B ${WORK}/build
                        -DCMAKE_PREFIX_PATH=${WORK}/inst
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "configuration du projet extérieur :\n${out}\n${err}")
endif()

execute_process(COMMAND ${CMAKE_COMMAND} --build ${WORK}/build
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "construction du projet extérieur :\n${out}\n${err}")
endif()

execute_process(COMMAND ${WORK}/build/consumer
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "le programme extérieur a échoué (code ${rc}) :\n${out}\n${err}")
endif()

file(REMOVE_RECURSE ${WORK})
message("projet extérieur construit et lancé avec gAgent::gagent seul")
