# Projet extérieur minimal : gAgent installé, find_package, une seule cible.
# Construit par tests/install_consumer.cmake (test test_install_consumer).
cmake_minimum_required(VERSION 3.15)
project(gagent_consumer CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(gAgent REQUIRED)

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE gAgent::gagent)
