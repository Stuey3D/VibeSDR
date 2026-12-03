# strip-deb-staging.cmake — CPACK_PRE_BUILD_SCRIPTS: strip every ELF in the .deb's staging tree, keep the unstripped
# copies OUTSIDE the package.
#
# ★★★ WHY (12-03): the armhf package reached 101.5 MB, over build-deb.sh's 99 MB guard — GitHub, which hosts the apt
#     repository, refuses a file over 100 MB, so nothing new could ship. Measured on beta100-local36 (armhf, gzip):
#     the three big executables carried ~20 MB of symbol tables between them (the two vibeserver builds and the bundled
#     cloudflared, whose Go symbols alone were 11 MB of its 37 MB). None of it is used at run time.
# ★★ WHAT IS STRIPPED, AND HOW
#      executables (vibeserver, the ARMv6 vibeserver, cloudflared, sdrplay_apiService, rx888-probe …)
#                                  --strip-unneeded: .symtab and debug info go; .dynsym, .ARM.attributes,
#                                  .note.gnu.build-id and every byte of code and data stay.
#      shared libraries (*.so*)    --strip-debug ONLY: their symbol tables stay, so OpenRSP's libsdrplay_api keeps
#                                  every export vibeserver dlsym()s (build-deb.sh counts them afterwards).
#    Found by the ELF magic, not by a list, so a helper added later is stripped too. Symlinks are left alone.
# ★★ THE UNSTRIPPED COPIES go to $VIBE_DEBUG_OUT (build-deb.sh: /out/debug, i.e. ~/vibeout/<arch>/debug on the build
#    machine), at the same relative paths as in the package, with MANIFEST.txt (path, sizes, GNU build ID). They are
#    never in the .deb and never published; a crash report's "exe+0x…" is symbolised against them:
#      addr2line -Cfe ~/vibeout/armhf/debug/usr/bin/vibeserver 0x…
# ★ Runs where the package is built, with the build's own cross binutils (CPACK_VIBE_STRIP = CMAKE_STRIP:
#   arm-linux-gnueabihf-strip, aarch64-linux-gnu-strip, or the native strip in the amd64 / i386 containers).
# ★ A strip that fails is FATAL — never a package with half its binaries stripped and nobody told.
cmake_minimum_required(VERSION 3.20)

set(_stage "${CPACK_TEMPORARY_INSTALL_DIRECTORY}")
if(NOT _stage OR NOT IS_DIRECTORY "${_stage}")
  message(FATAL_ERROR "strip-deb-staging: no staging directory (CPACK_TEMPORARY_INSTALL_DIRECTORY='${_stage}')")
endif()
if(NOT CPACK_VIBE_STRIP OR NOT EXISTS "${CPACK_VIBE_STRIP}")
  message(FATAL_ERROR "strip-deb-staging: no strip tool (CPACK_VIBE_STRIP='${CPACK_VIBE_STRIP}')")
endif()
if(DEFINED ENV{VIBE_DEBUG_OUT} AND NOT "$ENV{VIBE_DEBUG_OUT}" STREQUAL "")
  set(_dbg "$ENV{VIBE_DEBUG_OUT}")
else()
  set(_dbg "${CPACK_PACKAGE_DIRECTORY}/debug")
endif()
file(REMOVE_RECURSE "${_dbg}")   # ★ never a stale copy beside a new package
file(MAKE_DIRECTORY "${_dbg}")

file(GLOB_RECURSE _files LIST_DIRECTORIES false "${_stage}/*")
list(SORT _files)
set(_manifest "# unstripped copies of the ELF files in ${CPACK_PACKAGE_FILE_NAME}.deb — NOT in the package\n")
string(APPEND _manifest "# path\tbytes unstripped\tbytes in package\tGNU build ID\n")
set(_n 0)
set(_before 0)
set(_after 0)
set(_have_main FALSE)
foreach(_f IN LISTS _files)
  if(IS_SYMLINK "${_f}")
    continue()
  endif()
  file(READ "${_f}" _magic LIMIT 4 HEX)
  if(NOT _magic STREQUAL "7f454c46")
    continue()
  endif()
  # ★ The staging tree may carry a sub-directory above the package root; take the path from the FIRST usr/ on
  #   (a greedy regex took it from the last /lib/ and filed usr/lib/vibeserver/… under lib/vibeserver/…).
  file(RELATIVE_PATH _rel "${_stage}" "${_f}")
  string(FIND "/${_rel}" "/usr/" _at)
  if(_at GREATER -1)
    string(SUBSTRING "/${_rel}" ${_at} -1 _rel)
    string(SUBSTRING "${_rel}" 1 -1 _rel)
  endif()
  if(_rel STREQUAL "usr/bin/vibeserver")
    set(_have_main TRUE)
  endif()
  get_filename_component(_name "${_f}" NAME)
  if(_name MATCHES "\\.so(\\.[0-9]+)*$")
    set(_how --strip-debug)
  else()
    set(_how --strip-unneeded)
  endif()
  file(SIZE "${_f}" _s0)
  get_filename_component(_reldir "${_rel}" DIRECTORY)
  file(COPY "${_f}" DESTINATION "${_dbg}/${_reldir}")
  execute_process(COMMAND "${CPACK_VIBE_STRIP}" ${_how} "${_f}" RESULT_VARIABLE _rc ERROR_VARIABLE _err)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "strip-deb-staging: ${CPACK_VIBE_STRIP} ${_how} ${_rel} failed: ${_err}")
  endif()
  file(SIZE "${_f}" _s1)
  set(_id "-")
  if(CPACK_VIBE_READELF)
    execute_process(COMMAND "${CPACK_VIBE_READELF}" -n "${_f}" OUTPUT_VARIABLE _notes ERROR_QUIET)
    if(_notes MATCHES "Build ID: ([0-9a-f]+)")
      set(_id "${CMAKE_MATCH_1}")
    endif()
  endif()
  string(APPEND _manifest "${_rel}\t${_s0}\t${_s1}\t${_id}\n")
  math(EXPR _n "${_n} + 1")
  math(EXPR _before "${_before} + ${_s0}")
  math(EXPR _after "${_after} + ${_s1}")
  message(STATUS "strip-deb-staging: ${_rel} ${_how}: ${_s0} -> ${_s1} bytes")
endforeach()
if(NOT _have_main)
  # ★ The guard against stripping the wrong tree: the server itself must have been among the files.
  message(FATAL_ERROR "strip-deb-staging: usr/bin/vibeserver was not found under ${_stage} — nothing trustworthy stripped")
endif()
file(WRITE "${_dbg}/MANIFEST.txt" "${_manifest}")
math(EXPR _saved "${_before} - ${_after}")
file(WRITE "${_dbg}/strip-summary.txt" "${_n} ${_before} ${_after} ${_saved}\n")
message(STATUS "strip-deb-staging: ${_n} ELF file(s), ${_before} -> ${_after} bytes (${_saved} saved); unstripped copies in ${_dbg}")
