# Fails if the folder DIR holds a file the release package must never carry (packaging.cmake):
#  - the SDRplay API's DLL (any file whose name begins sdrplay_api, a renamed copy too): the program loads it at run time from the
#    user's own SDRplay install;
#  - a known-call list: MASTER.SCP, MASTER.DTA, any file named master or master.*, or any .scp or .dta file. None ships with the
#    program; the user loads or downloads one (docs/user-guide.md, Known-call lists).
# Names are compared without regard to case. Run by the package's install step, and by itself: cmake -DDIR=<folder> -P <this file>.
if(NOT DIR OR NOT IS_DIRECTORY "${DIR}")
  message(FATAL_ERROR "check_package_contents: DIR is not a folder: '${DIR}'")
endif()
file(GLOB_RECURSE kz4ap_files LIST_DIRECTORIES false RELATIVE "${DIR}" "${DIR}/*")
set(kz4ap_forbidden "")
foreach(kz4ap_file IN LISTS kz4ap_files)
  get_filename_component(kz4ap_name "${kz4ap_file}" NAME)
  string(TOLOWER "${kz4ap_name}" kz4ap_name)
  if(kz4ap_name MATCHES "^sdrplay_api" OR kz4ap_name MATCHES "^master(\\.|$)" OR kz4ap_name MATCHES "\\.(scp|dta)$")
    list(APPEND kz4ap_forbidden "${kz4ap_file}")
  endif()
endforeach()
if(kz4ap_forbidden)
  list(JOIN kz4ap_forbidden ", " kz4ap_forbidden)
  message(FATAL_ERROR "The package must not hold the SDRplay API's DLL or a known-call list; found in ${DIR}: ${kz4ap_forbidden}")
endif()
list(LENGTH kz4ap_files kz4ap_count)
message(STATUS "Package contents checked: ${kz4ap_count} files, no SDRplay API DLL and no known-call list")
