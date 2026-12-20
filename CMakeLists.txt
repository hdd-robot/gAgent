cmake_minimum_required(VERSION 3.15)
project(gAgent VERSION 3.8.0 LANGUAGES CXX)

# Supprimer le warning sur le module FindBoost obsolète (Boost >= 1.82 fournit son propre config)
if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Par défaut, "cmake --install build/" installe dans dist/ à la racine du projet
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/dist" CACHE PATH "Install prefix" FORCE)
endif()

include(GNUInstallDirs)

# Les binaires installes dans dist/bin/ doivent trouver dist/lib/libgagent.so
# sans que l'utilisateur ait a positionner LD_LIBRARY_PATH.
set(CMAKE_INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

option(BUILD_TESTS    "Build test suite"             ON)
option(BUILD_EXAMPLES "Build examples"               ON)
option(BUILD_PLATFORM "Build platform daemon"        ON)
option(BUILD_VIEW     "Build web visualization"      ON)
# Validateur de plans PDDL pour les agents LLM (bibliothèque gagent_splanner),
# avec le planificateur S-Planner installé (find_package(S-Planner)).
option(GAGENT_WITH_SPLANNER "Build gagent_splanner (PDDL plan validator, needs S-Planner)" OFF)
# Planification hiérarchique HTN (bibliothèque gagent_hplanner), avec le
# planificateur H-Planner installé (find_package(H-Planner)).
option(GAGENT_WITH_HPLANNER "Build gagent_hplanner (HTN planning, needs H-Planner)" OFF)
# Planification épistémique (bibliothèque gagent_eplanner), avec le
# planificateur E-Planner installé (find_package(E-Planner)).
option(GAGENT_WITH_EPLANNER "Build gagent_eplanner (epistemic planning, needs E-Planner)" OFF)

# Sanitizers : -DGAGENT_SANITIZE=thread | address | undefined | address,undefined
set(GAGENT_SANITIZE "" CACHE STRING "Sanitizers à activer (thread, address, undefined)")
if(GAGENT_SANITIZE)
    if(GAGENT_SANITIZE MATCHES "thread" AND GAGENT_SANITIZE MATCHES "address")
        message(FATAL_ERROR "GAGENT_SANITIZE : thread et address sont incompatibles")
    endif()
    message(STATUS "Sanitizers actifs : ${GAGENT_SANITIZE}")
    add_compile_options(-fsanitize=${GAGENT_SANITIZE} -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${GAGENT_SANITIZE})
endif()

enable_testing()

add_subdirectory(src)

if(BUILD_TESTS)
    add_subdirectory(tests)
endif()

if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(BUILD_PLATFORM)
    add_subdirectory(platform)
endif()

if(BUILD_VIEW)
    add_subdirectory(view)
endif()

# Copie le template de démarrage dans dist/src/
install(DIRECTORY template/
    DESTINATION src
)

# Bibliothèque Python des agents LLM : dist/python/gagent_py
install(DIRECTORY python/gagent_py
    DESTINATION python
    PATTERN "__pycache__" EXCLUDE
    PATTERN "*.pyc" EXCLUDE
)

# Lecture des journaux JSON : dist/bin/gagent-trace (Python, bibliothèque standard)
install(PROGRAMS python/gagent-trace DESTINATION ${CMAKE_INSTALL_BINDIR})

# Texte de la licence (GPL-3.0-or-later), joint à toute distribution
install(FILES LICENSE DESTINATION .)

# README à la racine de dist/
install(FILES dist-README.md
    DESTINATION .
    RENAME README.md
)
