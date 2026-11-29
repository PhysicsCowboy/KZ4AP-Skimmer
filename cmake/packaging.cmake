# The Windows release package (docs/developing.md, Packaging): a portable ZIP, no installer and no registry writes.
#   cmake --build <dir> --config Release --target package
# writes <dir>/KZ4AP-Skimmer-<version>-win64.zip, the version being project()'s. Its one folder holds kz4ap-skimmer.exe, the Qt
# runtime it needs (windeployqt), the Visual C++ runtime DLLs (app-local), kz4ap-listen.exe and kz4ap-resample.exe (the user guide
# documents both), README.md, docs/user-guide.md, LICENSE and LICENSE-EXCEPTION.md. Every install rule here is in the component
# Runtime, and CPack installs that component alone, so that the dependencies' own install rules (SLEEF, nlohmann/json) stay out.
# Never in it (check_package_contents.cmake fails the package step): the SDRplay API's DLL, which the program loads at run time from
# the user's own SDRplay install, and any known-call list (MASTER.SCP, MASTER.DTA or another .scp/.dta); nor a configuration other than
# Release.

# The check itself, on folders made to hold a forbidden file and a clean one; on every platform, as the check depends on none.
add_test(NAME Package.ContentsCheck COMMAND "${CMAKE_COMMAND}" -DWORK=${CMAKE_CURRENT_BINARY_DIR}/package-check-test
         -DCHECK=${CMAKE_CURRENT_LIST_DIR}/check_package_contents.cmake -P ${CMAKE_CURRENT_LIST_DIR}/test_package_check.cmake)

if(NOT WIN32 OR NOT TARGET kz4ap-skimmer)
  return()
endif()
if(NOT KZ4AP_WINDEPLOYQT)
  message(STATUS "windeployqt not found: no package target")
  return()
endif()

set(KZ4AP_PACKAGE_COMPONENT Runtime)

# The windeployqt options below repeat the build's (app/CMakeLists.txt); the configure step fails if the build's no longer hold
# them, so that the two cannot drift apart unnoticed.
set(KZ4AP_PACKAGE_DEPLOY_OPTIONS --no-translations --no-system-d3d-compiler --no-opengl-sw --no-compiler-runtime
    --exclude-plugins ffmpegmediaplugin)
file(READ "${PROJECT_SOURCE_DIR}/app/CMakeLists.txt" kz4ap_app_cmake)
foreach(kz4ap_option IN ITEMS "--no-translations --no-system-d3d-compiler --no-opengl-sw --no-compiler-runtime"
                              "--exclude-plugins ffmpegmediaplugin")
  string(FIND "${kz4ap_app_cmake}" "${kz4ap_option}" kz4ap_at)
  if(kz4ap_at EQUAL -1)
    message(FATAL_ERROR "app/CMakeLists.txt no longer runs windeployqt with '${kz4ap_option}': bring cmake/packaging.cmake's "
                        "windeployqt options (KZ4AP_PACKAGE_DEPLOY_OPTIONS) into line with the build's")
  endif()
endforeach()
list(JOIN KZ4AP_PACKAGE_DEPLOY_OPTIONS " " KZ4AP_PACKAGE_DEPLOY_OPTIONS_TEXT)

# Release only: the package's Qt DLLs are the release ones (windeployqt --release), which a Debug program cannot use.
install(CODE "
  if(NOT CMAKE_INSTALL_CONFIG_NAME STREQUAL \"Release\")
    message(FATAL_ERROR \"The package is built from the Release configuration only, not '\${CMAKE_INSTALL_CONFIG_NAME}': \"
                        \"cmake --build <dir> --config Release --target package\")
  endif()
" COMPONENT ${KZ4AP_PACKAGE_COMPONENT})

install(TARGETS kz4ap-skimmer kz4ap-listen kz4ap-resample RUNTIME DESTINATION . COMPONENT ${KZ4AP_PACKAGE_COMPONENT})
install(FILES README.md LICENSE LICENSE-EXCEPTION.md DESTINATION . COMPONENT ${KZ4AP_PACKAGE_COMPONENT})
install(FILES docs/user-guide.md DESTINATION docs COMPONENT ${KZ4AP_PACKAGE_COMPONENT})

# The Visual C++ runtime (msvcp140.dll, vcruntime140.dll, vcruntime140_1.dll and the like) next to the programs, so that they run on a
# machine without the Visual C++ Redistributable. The universal CRT is part of Windows 10 and later and is not copied.
set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT ${KZ4AP_PACKAGE_COMPONENT})
include(InstallRequiredSystemLibraries)

# Qt's DLLs and plugins beside the installed program. The options are the build's (app/CMakeLists.txt: no translations, no D3D or
# software OpenGL, no FFmpeg backend, the compiler runtime installed above instead) and, for the package only: no DXC shader compiler
# (dxcompiler.dll and dxil.dll, 15.8 MB at Qt 6.8.3; only Qt's Direct3D 12 rendering compiles shaders, and the widgets draw with
# QPainter), and none of the plugin types the app does not use: imageformats (it loads no image file; PNG for --screenshot is in
# Qt6Gui), iconengines (SVG icons, and with them Qt6Svg), generic (TUIO touch input) and styles (the app sets Fusion, built into
# Qt6Widgets). Then the offscreen platform, which windeployqt leaves out, for runs without an operator (-platform offscreen); without
# it Qt shows an error box and waits (decision log, 2026-11-01 and 2026-11-18).
get_filename_component(KZ4AP_QT_BIN_FOR_PACKAGE "${KZ4AP_WINDEPLOYQT}" DIRECTORY)
set(KZ4AP_PACKAGE_QOFFSCREEN "${KZ4AP_QT_BIN_FOR_PACKAGE}/../plugins/platforms/qoffscreen.dll")
install(CODE "
  set(kz4ap_root \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
  execute_process(
    COMMAND \"${KZ4AP_WINDEPLOYQT}\" --release ${KZ4AP_PACKAGE_DEPLOY_OPTIONS_TEXT}
            --no-system-dxc-compiler --skip-plugin-types imageformats,iconengines,generic,styles
            \"\${kz4ap_root}/kz4ap-skimmer.exe\"
    RESULT_VARIABLE kz4ap_result)
  if(NOT kz4ap_result EQUAL 0)
    message(FATAL_ERROR \"windeployqt failed (\${kz4ap_result})\")
  endif()
  file(INSTALL \"${KZ4AP_PACKAGE_QOFFSCREEN}\" DESTINATION \"\${kz4ap_root}/platforms\")
" COMPONENT ${KZ4AP_PACKAGE_COMPONENT})

# Last: the check of what was installed.
install(CODE "
  set(DIR \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
  include(\"${CMAKE_CURRENT_LIST_DIR}/check_package_contents.cmake\")
" COMPONENT ${KZ4AP_PACKAGE_COMPONENT})

set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_NAME KZ4AP-Skimmer)
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_SYSTEM_NAME win64)
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-${CPACK_SYSTEM_NAME}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${PROJECT_NAME};${KZ4AP_PACKAGE_COMPONENT};/")
include(CPack)
