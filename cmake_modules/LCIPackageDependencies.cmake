# Copyright (c) 2026 The LCI Project Authors
# SPDX-License-Identifier: NCSA

include_guard(GLOBAL)

# Append the link flags of a library file to <out>, as -L<dir> -l<name> when the
# file name allows it.
function(_lci_append_library_flags path out)
  set(flags ${${out}})
  if(path MATCHES "^(.*)/lib([^/]+)\\.(so|a|dylib)$")
    list(APPEND flags "-L${CMAKE_MATCH_1}" "-l${CMAKE_MATCH_2}")
  else()
    list(APPEND flags "${path}")
  endif()
  set(${out}
      ${flags}
      PARENT_SCOPE)
endfunction()

# Append the link flags of <item> (a target, path, or flag) to <out>, following
# the link interface of imported targets.
function(_lci_append_link_flags item out)
  set(flags ${${out}})
  if(item MATCHES "^\\$<LINK_ONLY:(.+)>$")
    set(item "${CMAKE_MATCH_1}")
  endif()
  # CMake < 3.17 tags items linked from another directory with ::@<addr>
  string(REGEX REPLACE "::@<[^>]*>$" "" item "${item}")
  get_property(
    recorded GLOBAL
    PROPERTY LCI_LINK_FLAGS_${item}
    SET)
  if(recorded)
    get_property(item_flags GLOBAL PROPERTY LCI_LINK_FLAGS_${item})
    list(APPEND flags ${item_flags})
  elseif(item MATCHES "^::@" OR item MATCHES "^\\$<")
    # Directory scope marker or unsupported generator expression
  elseif(TARGET ${item})
    get_target_property(imported ${item} IMPORTED)
    # Non-imported targets are LCI's own libraries, listed in the .pc files.
    if(imported)
      get_target_property(type ${item} TYPE)
      if(NOT type STREQUAL "INTERFACE_LIBRARY")
        get_target_property(location ${item} IMPORTED_LOCATION)
        get_target_property(configs ${item} IMPORTED_CONFIGURATIONS)
        if(NOT location AND configs)
          list(GET configs 0 config)
          get_target_property(location ${item} IMPORTED_LOCATION_${config})
        endif()
        if(location)
          _lci_append_library_flags("${location}" flags)
        endif()
      endif()
      get_target_property(deps ${item} INTERFACE_LINK_LIBRARIES)
      foreach(dep IN LISTS deps)
        _lci_append_link_flags("${dep}" flags)
      endforeach()
    endif()
  elseif(item MATCHES "::")
    message(FATAL_ERROR "Link flags of ${item} are unknown here; "
                        "link it with lci_link_package().")
  elseif(IS_ABSOLUTE "${item}")
    _lci_append_library_flags("${item}" flags)
  elseif(item MATCHES "^-")
    list(APPEND flags "${item}")
  elseif(item)
    list(APPEND flags "-l${item}")
  endif()
  set(${out}
      ${flags}
      PARENT_SCOPE)
endfunction()

# Like target_link_libraries(<target> <scope> <items>...) for items from an
# external package, plus what the installed LCIConfig.cmake and pkg-config files
# need to re-resolve them. PACKAGE gives the find_dependency() arguments; for
# PRIVATE items they are only used when <target> is a static library.
function(lci_link_package target scope)
  cmake_parse_arguments(ARG "" "" "PACKAGE" ${ARGN})
  target_link_libraries(${target} ${scope} ${ARG_UNPARSED_ARGUMENTS})

  set(args)
  foreach(arg IN LISTS ARG_PACKAGE)
    list(APPEND args "\"${arg}\"")
  endforeach()
  list(JOIN args " " args)
  set_property(
    GLOBAL APPEND PROPERTY LCI_PACKAGE_DEPENDENCIES_${target}_${scope}
                           "find_dependency(${args})")

  # Items may not be visible from the top-level directory, so record their flags
  # here.
  foreach(item IN LISTS ARG_UNPARSED_ARGUMENTS)
    set(flags)
    _lci_append_link_flags("${item}" flags)
    set_property(GLOBAL PROPERTY LCI_LINK_FLAGS_${item} "${flags}")
    if(scope STREQUAL "PUBLIC")
      set_property(GLOBAL APPEND PROPERTY LCI_PKGCONFIG_LIBS_${target} ${flags})
    endif()
  endforeach()
endfunction()

# Set <out> to the find_dependency() calls needed by the installed targets.
function(lci_config_dependencies out)
  set(calls)
  foreach(target IN ITEMS LCT LCI)
    if(NOT TARGET ${target})
      continue()
    endif()
    set(scopes PUBLIC)
    get_target_property(type ${target} TYPE)
    if(type STREQUAL "STATIC_LIBRARY")
      list(APPEND scopes PRIVATE)
    endif()
    foreach(scope IN LISTS scopes)
      get_property(scope_calls GLOBAL
                   PROPERTY LCI_PACKAGE_DEPENDENCIES_${target}_${scope})
      list(APPEND calls ${scope_calls})
    endforeach()
  endforeach()
  list(REMOVE_DUPLICATES calls)
  string(REPLACE ";" "\n  " calls "${calls}")
  set(${out}
      "${calls}"
      PARENT_SCOPE)
endfunction()

# Set <out> to the pkg-config Libs flags of the PUBLIC packages of <target>.
function(lci_pkgconfig_libs target out)
  get_property(flags GLOBAL PROPERTY LCI_PKGCONFIG_LIBS_${target})
  list(REMOVE_DUPLICATES flags)
  string(REPLACE ";" " " flags "${flags}")
  set(${out}
      "${flags}"
      PARENT_SCOPE)
endfunction()

# Set <out> to the pkg-config Libs.private flags of <target>.
function(lci_pkgconfig_libs_private target out)
  set(flags)
  get_target_property(libs ${target} LINK_LIBRARIES)
  foreach(lib IN LISTS libs)
    _lci_append_link_flags("${lib}" flags)
  endforeach()
  list(REMOVE_DUPLICATES flags)
  string(REPLACE ";" " " flags "${flags}")
  set(${out}
      "${flags}"
      PARENT_SCOPE)
endfunction()
