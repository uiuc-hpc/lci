# Copyright (c) 2025-2026 The LCI Project Authors
# SPDX-License-Identifier: NCSA

if(LCI_USE_CUDA)
  target_sources_relative(LCI PRIVATE accelerator_cuda.cpp)
endif()

if(LCI_USE_HIP)
  target_sources_relative(LCI PRIVATE accelerator_hip.cpp)
  lci_link_package(LCI PRIVATE hip::host PACKAGE hip CONFIG HINTS "${hip_DIR}")
  lci_link_package(LCI PRIVATE hsa-runtime64::hsa-runtime64
                   PACKAGE hsa-runtime64 CONFIG HINTS "${hsa-runtime64_DIR}")

  # ROCm HIP headers rely on anonymous struct/union extensions that trigger
  # pedantic warnings with clang-family compilers.
  target_compile_options(
    LCI
    PRIVATE
      $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>,$<CXX_COMPILER_ID:CrayClang>>>:-Wno-gnu-anonymous-struct>
      $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>,$<CXX_COMPILER_ID:CrayClang>>>:-Wno-nested-anon-types>
  )
endif()
