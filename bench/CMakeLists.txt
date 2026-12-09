add_library(kz4ap_bench_lib
  src/bank_json.cpp
  src/channel_recorder.cpp
  src/audio_options.cpp
  src/labels.cpp
  src/noise_mask.cpp
  src/report.cpp
  src/scoring.cpp
  src/viterbi_json.cpp
)
target_include_directories(kz4ap_bench_lib PUBLIC src)
target_link_libraries(kz4ap_bench_lib PUBLIC kz4ap::engine nlohmann_json::nlohmann_json)
if(MSVC)
  target_compile_options(kz4ap_bench_lib PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap_bench_lib PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(kz4ap-bench src/main.cpp)
target_link_libraries(kz4ap-bench PRIVATE kz4ap_bench_lib)

# The callsign stage over a recording, or over a log of a decoder's events (docs/signal-processing.md, section 11).
add_executable(kz4ap-calls src/calls_main.cpp)
target_link_libraries(kz4ap-calls PRIVATE kz4ap_bench_lib)
if(MSVC)
  target_compile_options(kz4ap-calls PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-calls PRIVATE -Wall -Wextra -Wpedantic)
endif()

# A recording's copy at a decoder's rate, as the engine reads it: resampled, mirrored if asked (docs/signal-processing.md, A.1).
add_executable(kz4ap-resample src/resample_main.cpp)
target_link_libraries(kz4ap-resample PRIVATE kz4ap::engine)
if(MSVC)
  target_compile_options(kz4ap-resample PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-resample PRIVATE -Wall -Wextra -Wpedantic)
endif()

# How fast one station's carrier fades, on a span of a recording: Doppler spread, slow fading, mark and gap lengths (text-level-1).
add_executable(kz4ap-fading src/fading_main.cpp)
target_link_libraries(kz4ap-fading PRIVATE kz4ap::engine)
if(MSVC)
  target_compile_options(kz4ap-fading PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-fading PRIVATE -Wall -Wextra -Wpedantic)
endif()

# The offline check of one recording before any result relies on it (rec-check-1, the owner's ruling of 2026-12-09):
# repeats (splices), clipped codes, zero and frozen runs, the FT8 slot-grid timeline, the run report as a hint, and a
# verdict (src/recording_check.hpp; docs/developing.md, "kz4ap-recording-check").
add_library(kz4ap_recording_check_lib STATIC src/recording_check.cpp)
target_include_directories(kz4ap_recording_check_lib PUBLIC src)
target_include_directories(kz4ap_recording_check_lib SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/pocketfft)
target_compile_definitions(kz4ap_recording_check_lib PRIVATE POCKETFFT_NO_MULTITHREADING)
target_link_libraries(kz4ap_recording_check_lib PUBLIC kz4ap::engine)
add_executable(kz4ap-recording-check src/recording_check_main.cpp)
target_link_libraries(kz4ap-recording-check PRIVATE kz4ap_recording_check_lib)
foreach(target kz4ap_recording_check_lib kz4ap-recording-check)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endforeach()

# The error signs the segmental decoder would read in decoded text with its characters' times (a bench result's --symbol-times,
# a live --decoded file): each run of E's that could be one, with its timing, read or not (error-sign-1).
add_executable(kz4ap-error-signs src/error_signs_main.cpp)
target_link_libraries(kz4ap-error-signs PRIVATE kz4ap_bench_lib)
if(MSVC)
  target_compile_options(kz4ap-error-signs PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-error-signs PRIVATE -Wall -Wextra -Wpedantic)
endif()

# One station of a recording as audio, to check a decoding by ear (docs/signal-processing.md, A.13). It writes
# a file only.
add_executable(kz4ap-listen src/listen_main.cpp)
target_link_libraries(kz4ap-listen PRIVATE kz4ap::engine)
if(MSVC)
  target_compile_options(kz4ap-listen PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-listen PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Decodes recorded oracle channels with the C++ bank decoder into the prototype's decoded-file format.
add_executable(kz4ap-bank-replay src/replay.cpp)
target_link_libraries(kz4ap-bank-replay PRIVATE kz4ap_bench_lib)
if(MSVC)
  target_compile_options(kz4ap-bank-replay PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-bank-replay PRIVATE -Wall -Wextra -Wpedantic)
  find_package(Threads REQUIRED)
  target_link_libraries(kz4ap-bank-replay PRIVATE Threads::Threads)
endif()

# Measures the spectrum noise estimate's mask: the mask-bias table b_mask,k in white noise and the mask's acceptance on
# a stream (Plan B, B4b).
add_executable(kz4ap-noise-mask src/noise_mask_main.cpp)
target_link_libraries(kz4ap-noise-mask PRIVATE kz4ap_bench_lib)
if(MSVC)
  target_compile_options(kz4ap-noise-mask PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-noise-mask PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Generates the new decoder's compiled-in tables (plan 1b, Ruling 65). It links the engine's sources without the
# generated tables, so it builds before any table exists (Ruling 72, N6), through its own static archive of
# kz4ap_engine_core's objects (Ruling 76): the linker takes from an archive only the objects the tool needs, so engine
# code that reads a generated table (the decoder's, through OmegaBarTable::compiled()) stays out of the
# tool, where linking the object library itself would take every object and leave those references unresolved.
# kz4ap_engine stays one archive of the core objects and the generated tables (engine/CMakeLists.txt).
add_library(kz4ap_viterbi_tables_core STATIC $<TARGET_OBJECTS:kz4ap_engine_core>)
target_include_directories(kz4ap_viterbi_tables_core PUBLIC ${PROJECT_SOURCE_DIR}/engine/include)
target_compile_features(kz4ap_viterbi_tables_core PUBLIC cxx_std_20)
target_link_libraries(kz4ap_viterbi_tables_core PRIVATE sleef)
add_executable(kz4ap-viterbi-tables src/viterbi_tables_main.cpp)
target_link_libraries(kz4ap-viterbi-tables PRIVATE kz4ap_viterbi_tables_core)
if(MSVC)
  target_compile_options(kz4ap-viterbi-tables PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-viterbi-tables PRIVATE -Wall -Wextra -Wpedantic)
  find_package(Threads REQUIRED)
  target_link_libraries(kz4ap-viterbi-tables PRIVATE Threads::Threads)
endif()

# The word-space reader run again on a decode made with the reader off (word-gap-2): its settings measured without decoding again.
add_executable(kz4ap-word-spaces src/word_spaces_main.cpp)
target_link_libraries(kz4ap-word-spaces PRIVATE kz4ap_bench_lib)
if(MSVC)
  target_compile_options(kz4ap-word-spaces PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-word-spaces PRIVATE -Wall -Wextra -Wpedantic)
endif()

# The word-space reader's character model, from decoded text with its characters' times, written as the generated
# engine/src/segmental/word_lm_table.cpp (word-gap-2). Like kz4ap-viterbi-tables it links the engine's objects without the
# generated tables.
add_executable(kz4ap-word-lm src/word_lm_main.cpp)
target_link_libraries(kz4ap-word-lm PRIVATE kz4ap_viterbi_tables_core nlohmann_json::nlohmann_json)
if(MSVC)
  target_compile_options(kz4ap-word-lm PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap-word-lm PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(kz4ap_bench_tests
  tests/audio_options_test.cpp
  tests/bank_json_test.cpp
  tests/bench_run_test.cpp
  tests/channel_recorder_test.cpp
  tests/cpu_time_test.cpp
  tests/fading_tool_test.cpp
  tests/labels_test.cpp
  tests/noise_mask_test.cpp
  tests/recording_check_test.cpp
  tests/report_test.cpp
  tests/scoring_test.cpp
  tests/viterbi_json_test.cpp
)
# report_test reads the app's --decoded file as the app writes it (app/core/decoded_file.hpp).
target_link_libraries(kz4ap_bench_tests PRIVATE kz4ap_bench_lib kz4ap_recording_check_lib kz4ap_app_core GTest::gtest_main)
# bank_json_test reads the bank decoder's golden values with the engine tests' helper; bench_run_test makes its
# recording with the engine tests' signals (test_signals.hpp).
target_include_directories(kz4ap_bench_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/tests/bank
                                                    ${PROJECT_SOURCE_DIR}/engine/tests)
# bench_run_test shapes its noise in frequency with the engine's FFT (by a path of its own: a file named "version" in
# that folder would stand in for the standard header if the folder were on the include path).
target_compile_definitions(kz4ap_bench_tests PRIVATE POCKETFFT_NO_MULTITHREADING)
# bench_run_test runs kz4ap-bench itself, so it is built first; viterbi_json_test reads the statistics files that the
# Python reductions' tests read too (training/tests/data/search-stats).
# fading_tool_test runs kz4ap-fading the same way, and recording_check_test kz4ap-recording-check.
add_dependencies(kz4ap_bench_tests kz4ap-bench kz4ap-fading kz4ap-recording-check)
target_compile_definitions(kz4ap_bench_tests PRIVATE
  KZ4AP_BANK_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/engine/tests/data/bank"
  KZ4AP_BENCH_EXE="$<TARGET_FILE:kz4ap-bench>"
  KZ4AP_FADING_EXE="$<TARGET_FILE:kz4ap-fading>"
  KZ4AP_RECORDING_CHECK_EXE="$<TARGET_FILE:kz4ap-recording-check>"
  KZ4AP_SEARCH_STATS_FIXTURES="${PROJECT_SOURCE_DIR}/training/tests/data/search-stats")
gtest_discover_tests(kz4ap_bench_tests)

# kz4ap-bench refuses the new decoder's --set, --genie and --stats options that it cannot run before it reads the
# recording: exit status 2 and one message (tests/bench_refusal.cmake; it needs no recording and writes nothing).
add_test(NAME Bench.RefusesTheNewDecodersOptionsItCannotRunBeforeReadingTheRecording
         COMMAND ${CMAKE_COMMAND} -DBENCH=$<TARGET_FILE:kz4ap-bench>
                 -DRECORDING=${CMAKE_CURRENT_BINARY_DIR}/no-such-recording.wav
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/bench_refusal.cmake)

# kz4ap-bank-replay refuses a --set rekey_after_s or rekey_timeout_s that is not positive once, before it reads the
# suite: exit status 1 and one message (tests/replay_refusal.cmake; it needs no suite and writes nothing).
add_test(NAME BankReplay.RefusesANonPositiveReKeyTimeOnceBeforeReadingTheSuite
         COMMAND ${CMAKE_COMMAND} -DREPLAY=$<TARGET_FILE:kz4ap-bank-replay>
                 -DSUITE=${CMAKE_CURRENT_BINARY_DIR}/no-such-suite
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_refusal.cmake)
