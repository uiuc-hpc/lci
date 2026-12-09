cmake_minimum_required(VERSION 3.12)
project(
  LCI
  VERSION 2.0.0
  DESCRIPTION "Lightweight Communication Interface (LCI)"
  HOMEPAGE_URL "https://github.com/uiuc-hpc/lci")

cmake_policy(SET CMP0079 NEW)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake_modules")

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(TargetSourcesRelative)
include(AddLCI)
include(LCIPackageDependencies)

set(LCI_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
set(LCI_VERSION_MINOR ${PROJECT_VERSION_MINOR})
set(LCI_VERSION_PATCH ${PROJECT_VERSION_PATCH})
set(LCI_VERSION_SUFFIX "-dev")
# Run git describe or git rev-parse to get the hash
execute_process(
  COMMAND git rev-parse --short HEAD
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_VARIABLE LCI_GIT_HASH
  OUTPUT_STRIP_TRAILING_WHITESPACE)
set(LCI_VERSION
    "${LCI_VERSION_MAJOR}.${LCI_VERSION_MINOR}.${LCI_VERSION_PATCH}${LCI_VERSION_SUFFIX}"
)
set(LCI_VERSION_FULL
    "${LCI_VERSION_MAJOR}.${LCI_VERSION_MINOR}.${LCI_VERSION_PATCH}${LCI_VERSION_SUFFIX}-${LCI_GIT_HASH}"
)
string(TIMESTAMP LCI_BUILD_TIMESTAMP "%Y-%m-%d %H:%M:%S" UTC)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  # This is the root project
  set(LCI_ROOT_PROJECT ON)
else()
  # This is a subproject
  set(LCI_ROOT_PROJECT OFF)
endif()

# ##############################################################################
# General Options
# ##############################################################################
# These options should be determined by the top-level project
option(BUILD_SHARED_LIBS "Build using shared libraries" ON)
if(LCI_ROOT_PROJECT)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY
      ${CMAKE_BINARY_DIR}/bin
      CACHE PATH "Output directory")
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY
      ${CMAKE_BINARY_DIR}/lib
      CACHE PATH "Output directory")
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY
      ${CMAKE_BINARY_DIR}/lib
      CACHE PATH "Output directory")
endif()
# ##############################################################################
# LCT options
# ##############################################################################
option(LCI_WITH_LCT_ONLY
       "Only Build the Lightweight Communication Tools (LCT) Library" OFF)

add_library(LCT)
set_target_properties(
  LCT
  PROPERTIES CXX_STANDARD 17
             CXX_STANDARD_REQUIRED ON
             CXX_EXTENSIONS OFF)
set_target_properties(LCT PROPERTIES CXX_VISIBILITY_PRESET hidden)
set_target_properties(LCT PROPERTIES OUTPUT_NAME lct)
set(CMAKE_THREAD_PREFER_PTHREAD TRUE)
set(THREADS_PREFER_PTHREAD_FLAG TRUE)
find_package(Threads REQUIRED)
target_include_directories(LCT PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
lci_link_package(LCT PUBLIC Threads::Threads PACKAGE Threads)
add_subdirectory(lct)
# Header-only queues used by LCT; needed by LCT-only builds too
add_subdirectory(third_party/ConcurrencyFreaks)
add_subdirectory(third_party/lprq)

if(NOT LCI_WITH_LCT_ONLY)
  # ############################################################################
  # Add the actual LCI library
  # ############################################################################

  add_library(LCI)
  set_target_properties(
    LCI
    PROPERTIES CXX_STANDARD 17
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)
  target_link_libraries(LCI PUBLIC LCT)
  if(UNIX AND NOT APPLE)
    target_link_libraries(LCI PRIVATE rt)
  endif()
  set_target_properties(LCI PROPERTIES OUTPUT_NAME lci)

  option(LCI_BUILD_WARN_AS_ERROR "Build with warnings as errors"
         ${LCI_ROOT_PROJECT})
  if(LCI_BUILD_WARN_AS_ERROR)
    target_compile_options(LCI PRIVATE -Wall -Wextra -Wpedantic -Werror)
    # Disable unused private field warning for clang because we use them for
    # padding
    target_compile_options(
      LCI
      PRIVATE
        $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>,$<CXX_COMPILER_ID:CrayClang>>:-Wno-unused-private-field>
    )
  endif()

  # ############################################################################
  # What parts of LCI to build
  # ############################################################################
  option(LCI_WITH_EXAMPLES "Build LCI examples" ${LCI_ROOT_PROJECT})
  option(LCI_WITH_TESTS "Build LCI tests" ${LCI_ROOT_PROJECT})
  option(LCI_WITH_BENCHMARKS "Build LCI benchmarks" ${LCI_ROOT_PROJECT})
  option(LCI_WITH_DOC "Build LCI documentation" ${LCI_ROOT_PROJECT})
  option(LCI_WITH_TOOLS "Build LCI tools" ${LCI_ROOT_PROJECT})
  option(LCI_WITH_SHM "Build experimental shared-memory transport" OFF)

  # ############################################################################
  # Figure out which network backend to use
  # ############################################################################
  set(LCI_NETWORK_BACKENDS_DEFAULT ibv ofi)

  # check the alias LCI_SERVER
  if(LCI_SERVER)
    message(
      WARNING "LCI_SERVER is deprecated. Use LCI_NETWORK_BACKENDS instead.")
    set(LCI_NETWORK_BACKENDS_DEFAULT ${LCI_SERVER})
  endif()

  set(LCI_NETWORK_BACKENDS
      ${LCI_NETWORK_BACKENDS_DEFAULT}
      CACHE STRING "Network backends to build.")
  string(REPLACE "," ";" LCI_NETWORK_BACKENDS "${LCI_NETWORK_BACKENDS}")

  set(LCI_OFI_PROVIDER_HINT_DEFAULT
      ""
      CACHE
        STRING
        "If using the ofi(libfabric) backend, provide a hint for the provider to use"
  )

  set(LCI_NETWORK_BACKENDS_ENABLED "")
  message(STATUS "Looking for network backends ${LCI_NETWORK_BACKENDS_ENABLED}")
  foreach(BACKEND ${LCI_NETWORK_BACKENDS})
    message(STATUS "Looking for ${BACKEND} backend")
    string(TOUPPER ${BACKEND} BACKEND)
    find_package(${BACKEND})

    if(NOT ${BACKEND}_FOUND)
      message(STATUS "Did not find ${BACKEND} backend")
      continue()
    endif()

    message(STATUS "Found ${BACKEND} backend")
    list(APPEND LCI_NETWORK_BACKENDS_ENABLED ${BACKEND})
    set(LCI_BACKEND_ENABLE_${BACKEND} ON)

    if(BACKEND STREQUAL UCX)
      lci_link_package(LCI PRIVATE ucx::ucp PACKAGE UCX CONFIG HINTS
                                                    "${UCX_DIR}")
    else()
      lci_link_package(LCI PRIVATE ${BACKEND}::${BACKEND} PACKAGE ${BACKEND})
    endif()
  endforeach()

  if(NOT LCI_NETWORK_BACKENDS_ENABLED)
    message(FATAL_ERROR "Cannot find any backends. Give up!")
  endif()

  # ############################################################################
  # LCI Optimization Options
  # ############################################################################

  # debug
  option(LCI_DEBUG "LCI Debug Mode" OFF)

  # performance counter
  option(LCI_USE_PERFORMANCE_COUNTER "Use performance counter" ${LCI_DEBUG})

  # cache line
  set(LCI_CACHE_LINE
      64
      CACHE STRING "Size of cache line (bytes)")

  # TCMalloc
  option(LCI_USE_TCMALLOC "Use TCMalloc for memory allocation" ON)
  if(LCI_USE_TCMALLOC)
    find_package(TCMalloc)
    if(NOT TCMALLOC_FOUND)
      message(
        WARNING
          "TCMalloc is not found; Performance may be degraded. Consider installing TCMalloc."
      )
    else()
      target_link_libraries(LCI PRIVATE ${Tcmalloc_LIBRARIES})
    endif()
  endif()

  # memory allocation with alignment
  option(LCI_CONFIG_USE_ALIGNED_ALLOC "Enable memory alignment" ON)

  option(LCI_USE_REG_CACHE "Whether to compile the registration cache code" OFF)
  if(LCI_USE_REG_CACHE AND APPLE)
    # Some UCS code is not compatible with MacOS
    message(FATAL_ERROR "LCI_USE_REG_CACHE cannot be enabled on MacOS")
  endif()

  # packet size/number
  set(LCI_PACKET_SIZE_DEFAULT
      8192
      CACHE STRING "Size of packet")
  set(LCI_PACKET_NUM_DEFAULT
      65536
      CACHE STRING "Number of packets")

  # maximum number of sends, recvs, and cqes for backend
  set(LCI_BACKEND_MAX_SENDS_DEFAULT
      64
      CACHE STRING "Max posted sends")
  set(LCI_BACKEND_MAX_RECVS_DEFAULT
      4096
      CACHE STRING "Max posted recvs")
  set(LCI_BACKEND_MAX_CQES_DEFAULT
      65536
      CACHE STRING "Max posted cqes")
  set(LCI_BACKEND_MAX_POLLS
      32
      CACHE STRING "Max number of cqes to poll at one time")

  # matching table backend
  set(LCI_USE_MT_BACKEND_DEFAULT
      "hashqueue"
      CACHE STRING "The default matching table backend to use.")
  set_property(CACHE LCI_USE_MT_BACKEND_DEFAULT PROPERTY STRINGS hash queue
                                                         hashqueue)

  # ibv thread domain
  option(LCI_USE_IBV_TD_DEFAULT
         "Try to lock the IBV queue pair before access it." ON)

  # progress endpoint
  option(LCI_USE_PRG_ENDPOINT_DEFAULT
         "Enable the progress specific network endpoint by default." ON)

  # optimize for native
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag("-march=native" COMPILER_SUPPORTS_MARCH_NATIVE)
  option(LCI_OPTIMIZE_FOR_NATIVE "Build with -march=native"
         ${COMPILER_SUPPORTS_MARCH_NATIVE})
  if(LCI_OPTIMIZE_FOR_NATIVE)
    if(COMPILER_SUPPORTS_MARCH_NATIVE)
      set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=native")
    else()
      message(
        FATAL_ERROR
          "LCI_OPTIMIZE_FOR_NATIVE is set explicitly but the C compiler doesn't support -march=native"
      )
    endif()
  endif()

  # avx
  option(LCI_USE_AVX "Use GCC vector extension for the immediate field" OFF)
  if(LCI_USE_AVX)
    check_cxx_compiler_flag("-mavx" COMPILER_SUPPORTS_MAVX)
    if(NOT COMPILER_SUPPORTS_MAVX)
      message(
        FATAL_ERROR
          "COMPILER_SUPPORTS_MAVX is set explicitly but the C compiler doesn't support -mavx"
      )
    endif()
  endif()
  if(LCI_USE_AVX)
    target_compile_options(LCI PRIVATE -mavx)
  endif()

  # rendezvous protocol
  set(LCI_USE_RDV_PROTOCOL_DEFAULT
      writeimm
      CACHE STRING "The default rendezvous protocol to use (write, writeimm).")
  set_property(CACHE LCI_USE_RDV_PROTOCOL_DEFAULT PROPERTY STRINGS write
                                                           writeimm)

  # max single message size
  set(LCI_USE_MAX_SINGLE_MESSAGE_SIZE_DEFAULT
      0x7FFFFFFF
      CACHE STRING "Default single low-level message max size")

  # papi
  find_package(PAPI)
  option(LCI_USE_PAPI "Use PAPI to collect hardware counters" ${PAPI_FOUND})
  if(LCI_USE_PAPI)
    if(NOT PAPI_FOUND)
      message(FATAL_ERROR "LCI_USE_PAPI is enabled but papi is not found")
    endif()
    lci_link_package(LCI PRIVATE Papi::papi PACKAGE PAPI)
  endif()

  # ############################################################################
  mark_as_advanced(
    LCI_CONFIG_USE_ALIGNED_ALLOC
    LCI_PACKET_SIZE_DEFAULT
    LCI_BACKEND_MAX_SENDS_DEFAULT
    LCI_BACKEND_MAX_RECVS_DEFAULT
    LCI_BACKEND_MAX_CQES_DEFAULT
    LCI_PACKET_NUM_DEFAULT
    LCI_CACHE_LINE
    LCI_USE_RDV_PROTOCOL_DEFAULT
    LCI_USE_MAX_SINGLE_MESSAGE_SIZE_DEFAULT)

  # ############################################################################
  # GPU related options
  # ############################################################################
  option(LCI_USE_CUDA "Build with GPU Direct Communication (CUDA) support" OFF)
  option(LCI_USE_HIP "Build with GPU Direct Communication (HIP/ROCm) support"
         OFF)

  # Check for mutual exclusion between CUDA and HIP
  if(LCI_USE_CUDA AND LCI_USE_HIP)
    message(
      FATAL_ERROR
        "LCI_USE_CUDA and LCI_USE_HIP cannot be enabled simultaneously. "
        "Please choose one GPU vendor at compile time. "
        "For heterogeneous clusters with different GPU vendors, "
        "compile separate binaries for each node type.")
  endif()

  if(LCI_USE_CUDA)
    include(CudaHelpers)
    # Read CMAKE_CUDA_STANDARD or CMAKE_CXX_STANDARD and store in
    # LCI_CUDA_STANDARD
    infer_cuda_standard(LCI_CUDA_STANDARD)

    set(LCI_CUDA_STANDARD
        "${LCI_CUDA_STANDARD}"
        CACHE STRING "The CUDA C++ standard to use (17, 20, etc.)" FORCE)

    # Enable the CUDA language and find the CUDA toolkit
    enable_cuda_language_and_find_cuda_toolkit()

    # Populate the LCI_CUDA_ARCH list, defaulting to all major GPU archs if
    # unset
    populate_cuda_archs_list(LCI_CUDA_ARCH)

    set(LCI_CUDA_ARCH
        "${LCI_CUDA_ARCH}"
        CACHE
          STRING
          "Comma (or semicolon) separated list of CUDA architectures to build for (e.g. 60,70,80,90)"
          FORCE)

    # Handle the case where CUDA::cuda_driver is a stub
    # https://github.com/spack/spack/issues/42825
    get_target_property(CUDA_DRIVER_LIB CUDA::cuda_driver LOCATION)
    if(CUDA_DRIVER_LIB MATCHES "/stubs/")
      message(STATUS "CUDA::cuda_driver appears to be a stub")
      lci_link_package(LCI PUBLIC CUDA::cuda_driver PACKAGE CUDAToolkit)
    else()
      lci_link_package(LCI PRIVATE CUDA::cuda_driver PACKAGE CUDAToolkit)
    endif()

    set_target_cuda_standard(LCI STANDARD ${LCI_CUDA_STANDARD})
    set_target_cuda_architectures(LCI ARCHITECTURES ${LCI_CUDA_ARCH})
    set_target_cuda_warnings_and_errors(LCI WARN_AS_ERROR
                                        ${LCI_BUILD_WARN_AS_ERROR})
  endif()

  if(LCI_USE_HIP)
    include(HipHelpers)
    # Read CMAKE_HIP_STANDARD or CMAKE_CXX_STANDARD and store in
    # LCI_HIP_STANDARD
    infer_hip_standard(LCI_HIP_STANDARD)

    set(LCI_HIP_STANDARD
        "${LCI_HIP_STANDARD}"
        CACHE STRING "The HIP C++ standard to use (17, 20, etc.)" FORCE)

    # Enable the HIP language and find the HIP/ROCm toolkit
    enable_hip_language_and_find_hip()

    # Populate the LCI_HIP_ARCH list, defaulting to common HIP archs if unset
    populate_hip_archs_list(LCI_HIP_ARCH)

    set(LCI_HIP_ARCH
        "${LCI_HIP_ARCH}"
        CACHE
          STRING
          "Comma (or semicolon) separated list of HIP architectures to build for (e.g. gfx90a,gfx942)"
          FORCE)

    set_target_hip_standard(LCI STANDARD ${LCI_HIP_STANDARD})
    set_target_hip_architectures(LCI ARCHITECTURES ${LCI_HIP_ARCH})
    set_target_hip_warnings_and_errors(LCI WARN_AS_ERROR
                                       ${LCI_BUILD_WARN_AS_ERROR})

    message(STATUS "LCI_HIP_STANDARD = ${LCI_HIP_STANDARD}")
    message(STATUS "LCI_HIP_ARCH = ${LCI_HIP_ARCH}")
  endif()

  # ############################################################################
  # LCI Testing related options
  # ############################################################################
  set(LCI_USE_CTEST_LAUNCHER
      ${CMAKE_CURRENT_SOURCE_DIR}/lcrun
      CACHE STRING "exective to be used in ctest")
  set(LCI_USE_CTEST_ARGS
      ""
      CACHE STRING "arguments to be used in ctest")

  # ############################################################################
  # Add Subdirectories
  # ############################################################################
  add_subdirectory(src)
  add_subdirectory(third_party)

  if(LCI_ROOT_PROJECT)
    # only build the following if this is the root project
    enable_testing()
  endif() # if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)

  if(LCI_WITH_EXAMPLES)
    add_subdirectory(examples)
  endif()
  if(LCI_WITH_BENCHMARKS)
    add_subdirectory(benchmarks)
  endif()
  if(LCI_WITH_TESTS)
    add_subdirectory(tests)
  endif()
  if(LCI_WITH_DOC)
    add_subdirectory(docs)
  endif()
  if(LCI_WITH_TOOLS)
    add_subdirectory(tools)
  endif()
endif() # if(NOT LCI_WITH_LCT_ONLY)

# ##############################################################################
# Special treatment for FetchContent
# ##############################################################################

if(NOT LCI_ROOT_PROJECT)
  # For autofetch LCI
  add_library(LCI::LCT ALIAS LCT)
  add_library(LCI::lct ALIAS LCT)
  if(NOT LCI_WITH_LCT_ONLY)
    add_library(LCI::LCI ALIAS LCI)
    add_library(LCI::lci ALIAS LCI)
  endif()
  set(LCI_VERSION
      ${LCI_VERSION}
      PARENT_SCOPE)
endif()

# ##############################################################################
# Install
# ##############################################################################
option(LCI_FETCHCONTENT_INSTALL "Install LCI when using FetchContent" ON)
if(LCI_ROOT_PROJECT OR LCI_FETCHCONTENT_INSTALL)
  get_target_property(LCT_TYPE LCT TYPE)
  if(LCT_TYPE STREQUAL "STATIC_LIBRARY" AND CMAKE_VERSION VERSION_LESS 3.17)
    message(WARNING "CMake < 3.17 exports broken targets for static libraries; "
                    "the installed LCIConfig.cmake will not work.")
  endif()
  lci_config_dependencies(LCI_CONFIG_DEPENDENCIES)
  lci_pkgconfig_libs(LCT LCT_PKGCONFIG_LIBS)
  lci_pkgconfig_libs_private(LCT LCT_PKGCONFIG_LIBS_PRIVATE)
  configure_file(liblct.pc.in liblct.pc @ONLY)
  if(NOT LCI_WITH_LCT_ONLY)
    lci_pkgconfig_libs(LCI LCI_PKGCONFIG_LIBS)
    lci_pkgconfig_libs_private(LCI LCI_PKGCONFIG_LIBS_PRIVATE)
    if(TARGET lci-ucx)
      # A shared library: linkers do not search -L paths for dependencies of
      # shared libraries, so it cannot be private.
      string(APPEND LCI_PKGCONFIG_LIBS " -llci-ucx")
    endif()
    configure_file(liblci.pc.in liblci.pc @ONLY)
  endif()

  write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/LCIConfigVersion.cmake"
    COMPATIBILITY ExactVersion)
  configure_package_config_file(
    LCIConfig.cmake.in LCIConfig.cmake
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/LCI"
    PATH_VARS CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_LIBDIR)
  install(
    TARGETS LCT
    EXPORT LCITargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  install(
    DIRECTORY lct/api/ ${CMAKE_CURRENT_BINARY_DIR}/lct/api/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING
    PATTERN "*.h")
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/liblct.pc"
          DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
  install(
    DIRECTORY cmake_modules/
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/LCI
    FILES_MATCHING
    PATTERN "*.cmake")

  if(NOT LCI_WITH_LCT_ONLY)
    install(
      TARGETS LCI
      EXPORT LCITargets
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
      LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
    if(TARGET lci-ucx)
      install(
        TARGETS lci-ucx
        EXPORT LCITargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    install(
      DIRECTORY src/api/ ${CMAKE_CURRENT_BINARY_DIR}/src/api/
                src/binding/generated/
      DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
      FILES_MATCHING
      PATTERN "*.hpp")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/liblci.pc"
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
    install(PROGRAMS lcrun DESTINATION ${CMAKE_INSTALL_BINDIR})
  endif()
  install(
    EXPORT LCITargets
    FILE LCITargets.cmake
    NAMESPACE LCI::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/LCI)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/LCIConfig.cmake"
                "${CMAKE_CURRENT_BINARY_DIR}/LCIConfigVersion.cmake"
          DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/LCI)
  # Earlier releases installed LCIConfig.cmake to ${CMAKE_INSTALL_LIBDIR}/cmake.
  # Forward from there so LCI_DIR set to that directory keeps working, and so
  # installing over an earlier release replaces its stale files.
  foreach(_lci_file IN ITEMS LCIConfig LCIConfigVersion)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/compat/${_lci_file}.cmake"
         "include(\"\${CMAKE_CURRENT_LIST_DIR}/LCI/${_lci_file}.cmake\")\n")
  endforeach()
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/compat/LCIConfig.cmake"
                "${CMAKE_CURRENT_BINARY_DIR}/compat/LCIConfigVersion.cmake"
          DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake)
endif()
