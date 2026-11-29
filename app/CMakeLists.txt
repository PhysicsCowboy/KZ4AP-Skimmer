# The app's logic without Qt, and its tests: always built, so CI covers them on a machine without Qt.
add_library(kz4ap_app_core
  core/app_settings.cpp
  core/cpu_meter.cpp
  core/decoded_file.cpp
  core/delivery_watch.cpp
  core/display_feed.cpp
  core/known_call_download.cpp
  core/listen_feed.cpp
  core/plain_decoder.cpp
  core/receiver_audio.cpp
  core/track_table.cpp
  core/recording_name.cpp
  core/signal_follow.cpp
  core/waterfall.cpp
  core/wav_recorder.cpp
)
target_include_directories(kz4ap_app_core PUBLIC core)
target_link_libraries(kz4ap_app_core PUBLIC kz4ap::engine PRIVATE nlohmann_json::nlohmann_json)
# The program's version, for the User-Agent of the known-call list's download (known_call_download.hpp).
target_compile_definitions(kz4ap_app_core PRIVATE KZ4AP_VERSION="${PROJECT_VERSION}")
if(MSVC)
  target_compile_options(kz4ap_app_core PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap_app_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(kz4ap_app_tests
  tests/waterfall_test.cpp
  tests/track_table_test.cpp
  tests/display_feed_test.cpp
  tests/cpu_meter_test.cpp
  tests/decoded_file_test.cpp
  tests/delivery_watch_test.cpp
  tests/recording_name_test.cpp
  tests/known_call_download_test.cpp
  tests/app_settings_test.cpp
  tests/signal_follow_test.cpp
  tests/listen_feed_test.cpp
  tests/receiver_audio_test.cpp
  tests/wav_recorder_test.cpp
)
target_link_libraries(kz4ap_app_tests PRIVATE kz4ap_app_core nlohmann_json::nlohmann_json GTest::gtest_main)
gtest_discover_tests(kz4ap_app_tests)

# The desktop app itself, only where Qt 6 Widgets is found: point CMake at it with CMAKE_PREFIX_PATH, for example
#   cmake --preset windows -DCMAKE_PREFIX_PATH=<Qt>/6.8.3/msvc2022_64
# Without Qt everything else configures, builds and tests as usual.
find_package(Qt6 QUIET COMPONENTS Widgets Network)
if(NOT Qt6Widgets_FOUND OR NOT Qt6Network_FOUND)
  message(STATUS "Qt 6 Widgets and Network not found: kz4ap-skimmer is not built")
  return()
endif()
message(STATUS "Qt ${Qt6Widgets_VERSION} found: building kz4ap-skimmer")

# The parts with Qt but no window: the known-call list's download (tested below against a local server, no internet) and the
# settings kept between runs (tested on files in a temporary folder).
add_library(kz4ap_app_qt STATIC
  src/audio_output.cpp
  src/audio_output.hpp
  src/known_call_downloader.cpp
  src/known_call_downloader.hpp
  src/settings_store.cpp
  src/settings_store.hpp
  src/sound_card_input.cpp
  src/sound_card_input.hpp
  src/spot_server.cpp
  src/spot_server.hpp
)
set_target_properties(kz4ap_app_qt PROPERTIES AUTOMOC ON)
target_include_directories(kz4ap_app_qt PUBLIC src)
target_link_libraries(kz4ap_app_qt PUBLIC kz4ap_app_core Qt6::Network)
# The program's version, for the spot server's sh/version.
target_compile_definitions(kz4ap_app_qt PRIVATE KZ4AP_VERSION="${PROJECT_VERSION}")
# Listening through the sound card (audio_output.hpp) needs Qt Multimedia; without it the app builds the same, and listening can
# write only to a file (--listen-wav).
find_package(Qt6 QUIET COMPONENTS Multimedia)
if(Qt6Multimedia_FOUND)
  message(STATUS "Qt Multimedia found: listening plays through the sound card")
  target_link_libraries(kz4ap_app_qt PUBLIC Qt6::Multimedia)
  target_compile_definitions(kz4ap_app_qt PUBLIC KZ4AP_HAVE_QT_MULTIMEDIA)
else()
  message(STATUS "Qt Multimedia not found: listening writes only to a file (--listen-wav)")
endif()

# The windows, as a library: the program links it, and so does a test of the windows' live inputs (offscreen, stand-ins for the sound
# card and the radio).
add_library(kz4ap_app_windows STATIC
  src/main_window.cpp
  src/main_window.hpp
  src/plain_window.cpp
  src/plain_window.hpp
  src/receiver_audio_bar.cpp
  src/receiver_audio_bar.hpp
  src/call_list_model.cpp
  src/call_list_model.hpp
  src/track_list_model.cpp
  src/track_list_model.hpp
  src/waterfall_widget.cpp
  src/waterfall_widget.hpp
)
set_target_properties(kz4ap_app_windows PROPERTIES AUTOMOC ON)
target_include_directories(kz4ap_app_windows PUBLIC src)
target_link_libraries(kz4ap_app_windows PUBLIC kz4ap_app_qt Qt6::Widgets)

add_executable(kz4ap-skimmer src/main.cpp)
set_target_properties(kz4ap-skimmer PROPERTIES AUTOMOC ON WIN32_EXECUTABLE ON)
target_link_libraries(kz4ap-skimmer PRIVATE kz4ap_app_windows)

# The windows' live inputs, offscreen: the SDR and receiver audio in two windows at once, two receiver-audio inputs at once, and the
# window's spot server on the loopback; a WAV stand-in for the sound card and a stand-in for the radio (no device or radio is opened).
add_executable(kz4ap_app_window_tests tests/window_inputs_test.cpp)
set_target_properties(kz4ap_app_window_tests PROPERTIES AUTOMOC ON)
target_link_libraries(kz4ap_app_window_tests PRIVATE kz4ap_app_windows GTest::gtest)
target_include_directories(kz4ap_app_window_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/tests)
add_dependencies(kz4ap_app_window_tests kz4ap-skimmer)
gtest_discover_tests(kz4ap_app_window_tests DISCOVERY_MODE PRE_TEST)

add_executable(kz4ap_app_qt_tests tests/known_call_downloader_test.cpp tests/settings_store_test.cpp tests/audio_output_test.cpp
               tests/spot_server_test.cpp tests/sound_card_input_test.cpp)
set_target_properties(kz4ap_app_qt_tests PROPERTIES AUTOMOC ON)
target_link_libraries(kz4ap_app_qt_tests PRIVATE kz4ap_app_qt GTest::gtest)
# spot_server_test.cpp replays a recording made with the engine tests' keyed signals.
target_include_directories(kz4ap_app_qt_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/tests)
# It runs beside kz4ap-skimmer, whose build puts Qt's DLLs there; its tests are listed when ctest runs, after that.
add_dependencies(kz4ap_app_qt_tests kz4ap-skimmer)
gtest_discover_tests(kz4ap_app_qt_tests DISCOVERY_MODE PRE_TEST)

foreach(target kz4ap_app_qt kz4ap_app_windows kz4ap-skimmer kz4ap_app_qt_tests kz4ap_app_window_tests)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endforeach()

# Windows: Qt's DLLs next to the program, so that it runs from the build tree with no change to PATH. Of Qt Multimedia's backends
# only the Windows one (WASAPI, which main.cpp selects): the FFmpeg backend's plugin and libraries (18.9 MB at Qt 6.8.3) play no part in
# a sound stream.
if(WIN32)
  get_target_property(KZ4AP_QMAKE Qt6::qmake IMPORTED_LOCATION)
  get_filename_component(KZ4AP_QT_BIN "${KZ4AP_QMAKE}" DIRECTORY)
  find_program(KZ4AP_WINDEPLOYQT windeployqt HINTS "${KZ4AP_QT_BIN}" NO_DEFAULT_PATH)
  if(KZ4AP_WINDEPLOYQT)
    add_custom_command(TARGET kz4ap-skimmer POST_BUILD
      COMMAND "${KZ4AP_WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw --no-compiler-runtime
              --exclude-plugins ffmpegmediaplugin
              "$<TARGET_FILE:kz4ap-skimmer>"
      COMMENT "Copying Qt's DLLs next to kz4ap-skimmer")
  endif()
  # The offscreen platform too, which windeployqt leaves out: runs without an operator use it (QT_QPA_PLATFORM=offscreen), and
  # without it Qt shows an error box on the desktop and waits (decision log, 2026-11-01 and 2026-11-18).
  set(KZ4AP_QOFFSCREEN "${KZ4AP_QT_BIN}/../plugins/platforms/qoffscreen.dll")
  if(EXISTS "${KZ4AP_QOFFSCREEN}")
    add_custom_command(TARGET kz4ap-skimmer POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:kz4ap-skimmer>/platforms"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${KZ4AP_QOFFSCREEN}" "$<TARGET_FILE_DIR:kz4ap-skimmer>/platforms/"
      COMMENT "Copying Qt's offscreen platform next to kz4ap-skimmer")
  endif()
endif()
