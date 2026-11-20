
####### Expanded from @PACKAGE_INIT@ by configure_package_config_file() #######
####### Any changes to this file will be overwritten by the next CMake run ####
####### The input file was gAgentConfig.cmake.in                            ########

get_filename_component(PACKAGE_PREFIX_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../" ABSOLUTE)

macro(set_and_check _var _file)
  set(${_var} "${_file}")
  if(NOT EXISTS "${_file}")
    message(FATAL_ERROR "File or directory ${_file} referenced by variable ${_var} does not exist !")
  endif()
endmacro()

macro(check_required_components _NAME)
  foreach(comp ${${_NAME}_FIND_COMPONENTS})
    if(NOT ${_NAME}_${comp}_FOUND)
      if(${_NAME}_FIND_REQUIRED_${comp})
        set(${_NAME}_FOUND FALSE)
      endif()
    endif()
  endforeach()
endmacro()

####################################################################################

# Boost par son propre fichier de configuration (BoostConfig.cmake, Boost
# 1.70 et plus) plutôt que par l'ancien module FindBoost, retiré de CMake
# 3.30 (politique CMP0167). find_package ouvre une portée de politiques pour
# ce fichier : le projet appelant n'est pas modifié. Le réglage précède
# include() : une macro garde les politiques en vigueur à sa définition.
if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()
include(CMakeFindDependencyMacro)
find_dependency(Boost COMPONENTS system thread)

include("${CMAKE_CURRENT_LIST_DIR}/gAgentTargets.cmake")
check_required_components(gAgent)
