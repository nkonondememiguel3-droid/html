# ui_fetch_archive(<name> URL <url> SHA256 <hash> FILE <file name>)
#
# Downloads a pinned release archive once into UI_DEPS_DIR (default
# <source>/.deps, shared by every preset), retrying flaky connections,
# then declares it for FetchContent with the same hash. An archive already
# in the cache is reused only if its hash matches, so the cache can be
# filled by hand when the network is down.
include(FetchContent)

set(UI_DEPS_DIR "${CMAKE_SOURCE_DIR}/.deps" CACHE PATH
    "Where downloaded third-party archives are kept")

function(ui_fetch_archive name)
  cmake_parse_arguments(A "" "URL;SHA256;FILE;SOURCE_SUBDIR" "" ${ARGN})
  set(file "${UI_DEPS_DIR}/${A_FILE}")
  set(ok FALSE)
  if(EXISTS "${file}")
    file(SHA256 "${file}" have)
    if(have STREQUAL A_SHA256)
      set(ok TRUE)
    endif()
  endif()
  foreach(attempt RANGE 1 5)
    if(ok)
      break()
    endif()
    message(STATUS "Downloading ${A_FILE} (attempt ${attempt})")
    file(DOWNLOAD "${A_URL}" "${file}.part" STATUS st TIMEOUT 600
         INACTIVITY_TIMEOUT 60)
    list(GET st 0 code)
    if(code EQUAL 0)
      file(SHA256 "${file}.part" have)
      if(have STREQUAL A_SHA256)
        file(RENAME "${file}.part" "${file}")
        set(ok TRUE)
      else()
        message(WARNING "${A_FILE}: hash mismatch (${have})")
      endif()
    endif()
    file(REMOVE "${file}.part")
  endforeach()
  if(NOT ok)
    message(FATAL_ERROR "Could not download ${A_URL}. Put the file at "
            "${file} (SHA-256 ${A_SHA256}) and configure again.")
  endif()
  set(extra)
  if(A_SOURCE_SUBDIR)
    set(extra SOURCE_SUBDIR ${A_SOURCE_SUBDIR})
  endif()
  FetchContent_Declare(${name} URL "${file}" URL_HASH SHA256=${A_SHA256}
                       DOWNLOAD_EXTRACT_TIMESTAMP TRUE ${extra} SYSTEM)
endfunction()

# ui_fetch_file(<var> URL <url> SHA256 <hash> FILE <file name>)
#
# The same for a single file (a header-only library): downloaded once into
# UI_DEPS_DIR, kept only if its hash matches; <var> receives its folder.
function(ui_fetch_file var)
  cmake_parse_arguments(A "" "URL;SHA256;FILE" "" ${ARGN})
  set(file "${UI_DEPS_DIR}/${A_FILE}")
  set(ok FALSE)
  if(EXISTS "${file}")
    file(SHA256 "${file}" have)
    if(have STREQUAL A_SHA256)
      set(ok TRUE)
    endif()
  endif()
  foreach(attempt RANGE 1 5)
    if(ok)
      break()
    endif()
    message(STATUS "Downloading ${A_FILE} (attempt ${attempt})")
    file(DOWNLOAD "${A_URL}" "${file}.part" STATUS st TIMEOUT 300
         INACTIVITY_TIMEOUT 60)
    list(GET st 0 code)
    if(code EQUAL 0)
      file(SHA256 "${file}.part" have)
      if(have STREQUAL A_SHA256)
        file(RENAME "${file}.part" "${file}")
        set(ok TRUE)
      else()
        message(WARNING "${A_FILE}: hash mismatch (${have})")
      endif()
    endif()
    file(REMOVE "${file}.part")
  endforeach()
  if(NOT ok)
    message(FATAL_ERROR "Could not download ${A_URL}. Put the file at "
            "${file} (SHA-256 ${A_SHA256}) and configure again.")
  endif()
  set(${var} "${UI_DEPS_DIR}" PARENT_SCOPE)
endfunction()
