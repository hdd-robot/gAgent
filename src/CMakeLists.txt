find_package(Boost COMPONENTS thread system filesystem REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(ZMQ REQUIRED libzmq)
# Cible importée de libzmq, liée en PUBLIC : AclMQ.hpp (en-tête public)
# appelle ZeroMQ dans des fonctions inline, donc tout programme qui l'inclut
# doit être lié à libzmq. gAgentConfig.cmake recrée cette cible chez
# l'utilisateur. Préfixe propre à gAgent : pas de conflit avec un
# PkgConfig::ZMQ du projet appelant.
pkg_check_modules(gAgent_ZMQ REQUIRED IMPORTED_TARGET libzmq)
find_package(FLEX REQUIRED)
find_package(BISON REQUIRED)
# JSON du protocole PythonBehaviour (paquet nlohmann-json3-dev ; en-têtes seuls,
# utilisés uniquement dans la bibliothèque)
find_package(nlohmann_json 3.2 REQUIRED)

# Le répertoire de sortie doit exister avant que Bison/Flex s'exécutent
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/messaging)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/content)

# Flex/Bison
BISON_TARGET(FipaAclParser
    messaging/fipa_acl.y
    ${CMAKE_CURRENT_BINARY_DIR}/messaging/fipa_acl_parser.cpp
    DEFINES_FILE ${CMAKE_CURRENT_BINARY_DIR}/messaging/fipa_acl_parser.hpp
    COMPILE_FLAGS "--warnings=all"
)
FLEX_TARGET(FipaAclLexer
    messaging/fipa_acl.l
    ${CMAKE_CURRENT_BINARY_DIR}/messaging/fipa_acl_lexer.cpp
)
ADD_FLEX_BISON_DEPENDENCY(FipaAclLexer FipaAclParser)

# Langue de contenu FIPA-SL. Sa grammaire demande Bison 3.6 (messages d'erreur
# écrits par la grammaire, %define parse.error custom).
if(BISON_VERSION VERSION_LESS 3.6)
    message(FATAL_ERROR "Bison 3.6 ou plus récent est nécessaire (trouvé : ${BISON_VERSION})")
endif()
BISON_TARGET(FipaSlParser
    content/fipa_sl.y
    ${CMAKE_CURRENT_BINARY_DIR}/content/fipa_sl_parser.cpp
    DEFINES_FILE ${CMAKE_CURRENT_BINARY_DIR}/content/fipa_sl_parser.hpp
    COMPILE_FLAGS "--warnings=all"
)
FLEX_TARGET(FipaSlLexer
    content/fipa_sl.l
    ${CMAKE_CURRENT_BINARY_DIR}/content/fipa_sl_lexer.cpp
)
ADD_FLEX_BISON_DEPENDENCY(FipaSlLexer FipaSlParser)

set(SRCS
    core/Agent.cpp
    core/AgentFactory.cpp
    core/AgentCore.cpp
    core/AgentID.cpp
    core/AgentService.cpp
    core/Behaviour.cpp
    core/PlannerBehaviour.cpp
    core/Executor.cpp
    core/DFAgentDescription.cpp
    core/DFService.cpp
    messaging/ACLMessage.cpp
    messaging/AclMQ.cpp
    messaging/Mailbox.cpp
    messaging/SimTransport.cpp
    messaging/FipaAclDriver.cpp
    random/Laws.cpp
    time/Clock.cpp
    env/Environnement.cpp
    env/VisualAgent.cpp
    env/EnvWatchBehaviour.cpp
    utils/ErrorHandler.cpp
    utils/Logger.cpp
    utils/udp_client_server.cpp
    platform/AMSClient.cpp
    platform/DFClient.cpp
    platform/PlatformConfig.cpp
    platform/PlatformSocket.cpp
    platform/PlatformWatch.cpp
    platform/EnvClient.cpp
    python/PythonBehaviour.cpp
    python/LlmAgent.cpp
    llm/TextModel.cpp
    tools/ToolRegistry.cpp
    content/SL.cpp
    fipa/AgentManagement.cpp
    fipa/Directory.cpp
    fipa/Agents.cpp
    fipa/Client.cpp
    protocols/Proxy.cpp
    ${BISON_FipaAclParser_OUTPUTS}
    ${FLEX_FipaAclLexer_OUTPUTS}
    ${BISON_FipaSlParser_OUTPUTS}
    ${FLEX_FipaSlLexer_OUTPUTS}
)

add_library(gagent SHARED ${SRCS})

target_include_directories(gagent
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/messaging
        ${CMAKE_CURRENT_BINARY_DIR}
        ${CMAKE_CURRENT_BINARY_DIR}/messaging
        ${CMAKE_CURRENT_SOURCE_DIR}/content
        ${CMAKE_CURRENT_BINARY_DIR}/content
        ${CMAKE_SOURCE_DIR}/include/gagent/core
        ${CMAKE_SOURCE_DIR}/include/gagent/comm
        ${CMAKE_SOURCE_DIR}/include/gagent/env
        ${CMAKE_SOURCE_DIR}/include/gagent/utils
        ${CMAKE_SOURCE_DIR}/include/gagent/platform
        ${CMAKE_CURRENT_SOURCE_DIR}/platform
        ${Boost_INCLUDE_DIRS}
)

target_link_libraries(gagent
    PUBLIC  Boost::system Boost::thread PkgConfig::gAgent_ZMQ
    PRIVATE Threads::Threads config++ rt nlohmann_json::nlohmann_json
)

# -- Installation ------------------------------------------------------------
include(CMakePackageConfigHelpers)

install(TARGETS gagent
    EXPORT  gAgentTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

# En-têtes de planning/ : celui d'un module, seulement avec son option.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/gagent
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    PATTERN "planning" EXCLUDE
)
if(GAGENT_WITH_SPLANNER)
    install(FILES ${CMAKE_SOURCE_DIR}/include/gagent/planning/PddlPlanner.hpp
                  ${CMAKE_SOURCE_DIR}/include/gagent/planning/ClassicalPlanBehaviour.hpp
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/gagent/planning
    )
endif()
if(GAGENT_WITH_HPLANNER)
    install(FILES ${CMAKE_SOURCE_DIR}/include/gagent/planning/HtnPlanner.hpp
                  ${CMAKE_SOURCE_DIR}/include/gagent/planning/HtnPlanBehaviour.hpp
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/gagent/planning
    )
endif()
if(GAGENT_WITH_EPLANNER)
    install(FILES ${CMAKE_SOURCE_DIR}/include/gagent/planning/EpistemicPlanner.hpp
                  ${CMAKE_SOURCE_DIR}/include/gagent/planning/EpistemicPlanBehaviour.hpp
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/gagent/planning
    )
endif()

# -- gagent_splanner (optionnel) ---------------------------------------------
# Validateur de plans PDDL et outil de planification, sur S-Planner. S-Planner
# (bibliothèque statique) est copié dans libgagent_splanner.so : il n'est
# nécessaire qu'à la compilation. Seule l'API de gAgent est exportée
# (--exclude-libs et script de version) : le code de S-Planner reste interne,
# pour ne gêner aucun autre code du programme.
if(GAGENT_WITH_SPLANNER)
    find_package(S-Planner 0.1 REQUIRED)
    add_library(gagent_splanner SHARED planning/PddlPlanner.cpp planning/ClassicalPlanBehaviour.cpp)
    target_link_libraries(gagent_splanner
        PUBLIC  gagent
        PRIVATE splanner::splanner nlohmann_json::nlohmann_json
    )
    set(_gagent_splanner_map ${CMAKE_CURRENT_SOURCE_DIR}/planning/gagent_splanner.map)
    target_link_options(gagent_splanner PRIVATE
        "LINKER:--exclude-libs,ALL"
        "LINKER:--version-script=${_gagent_splanner_map}"
    )
    set_target_properties(gagent_splanner PROPERTIES LINK_DEPENDS ${_gagent_splanner_map})
    install(TARGETS gagent_splanner
        EXPORT  gAgentTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )
    message(STATUS "gagent_splanner : activé (S-Planner ${S-Planner_VERSION})")
endif()

# -- gagent_hplanner (optionnel) ---------------------------------------------
# Planification hiérarchique (HTN), sur H-Planner. Même montage que
# gagent_splanner : H-Planner (bibliothèque statique) est copié dans
# libgagent_hplanner.so et n'est nécessaire qu'à la compilation ; seule l'API
# de gAgent est exportée. H-Planner est en C++20 : HtnPlanner.cpp est compilé
# en C++20 (exigence transmise par hplanner::hplanner), l'en-tête public
# HtnPlanner.hpp reste en C++17 et n'expose aucun type de H-Planner.
if(GAGENT_WITH_HPLANNER)
    find_package(H-Planner 1.0.1 REQUIRED)
    add_library(gagent_hplanner SHARED planning/HtnPlanner.cpp planning/HtnPlanBehaviour.cpp)
    target_link_libraries(gagent_hplanner
        PUBLIC  gagent
        PRIVATE hplanner::hplanner
    )
    set(_gagent_hplanner_map ${CMAKE_CURRENT_SOURCE_DIR}/planning/gagent_hplanner.map)
    target_link_options(gagent_hplanner PRIVATE
        "LINKER:--exclude-libs,ALL"
        "LINKER:--version-script=${_gagent_hplanner_map}"
    )
    set_target_properties(gagent_hplanner PROPERTIES LINK_DEPENDS ${_gagent_hplanner_map})
    install(TARGETS gagent_hplanner
        EXPORT  gAgentTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )
    message(STATUS "gagent_hplanner : activé (H-Planner ${H-Planner_VERSION})")
endif()

# -- gagent_eplanner (optionnel) ---------------------------------------------
# Planification épistémique, sur E-Planner. Même montage que gagent_splanner :
# E-Planner (bibliothèque statique) est copié dans libgagent_eplanner.so et
# n'est nécessaire qu'à la compilation ; seule l'API de gAgent est exportée.
if(GAGENT_WITH_EPLANNER)
    find_package(E-Planner 0.9 REQUIRED)
    add_library(gagent_eplanner SHARED planning/EpistemicPlanner.cpp planning/EpistemicPlanBehaviour.cpp)
    target_link_libraries(gagent_eplanner
        PUBLIC  gagent
        PRIVATE eplanner::eplanner
    )
    set(_gagent_eplanner_map ${CMAKE_CURRENT_SOURCE_DIR}/planning/gagent_eplanner.map)
    target_link_options(gagent_eplanner PRIVATE
        "LINKER:--exclude-libs,ALL"
        "LINKER:--version-script=${_gagent_eplanner_map}"
    )
    set_target_properties(gagent_eplanner PROPERTIES LINK_DEPENDS ${_gagent_eplanner_map})
    install(TARGETS gagent_eplanner
        EXPORT  gAgentTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )
    message(STATUS "gagent_eplanner : activé (E-Planner ${E-Planner_VERSION})")
endif()

install(EXPORT gAgentTargets
    FILE      gAgentTargets.cmake
    NAMESPACE gAgent::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/gAgent
)

configure_package_config_file(
    ${CMAKE_SOURCE_DIR}/cmake/gAgentConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/gAgentConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/gAgent
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/gAgentConfigVersion.cmake
    VERSION     ${PROJECT_VERSION}
    COMPATIBILITY AnyNewerVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/gAgentConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/gAgentConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/gAgent
)
