# Copyright (c) 2026 The LCI Project Authors
# SPDX-License-Identifier: NCSA

# Builds an example against an installed LCI through LCIConfig.cmake.
cmake_minimum_required(VERSION 3.12)
project(lci_install_test LANGUAGES CXX)

# Find LCI in a subdirectory to check that its targets are global.
add_subdirectory(find_lci)

add_executable(hello_world ../../examples/hello_world.cpp)
target_link_libraries(hello_world PRIVATE LCI::lci)
