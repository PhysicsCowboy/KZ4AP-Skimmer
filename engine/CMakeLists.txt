# The bank decoder's sources (milestone 2c); later tasks add to this list.
set(KZ4AP_BANK_SOURCES
  src/bank/filters.cpp
  src/bank/noise.cpp
  src/bank/keying.cpp
  src/bank/fit.cpp
  src/bank/vecmath.cpp
  src/bank/vecmath_sse2.cpp
  src/bank/vecmath_avx.cpp
  src/bank/vecmath_avx2.cpp
  src/bank/vecmath_avx512.cpp
  src/bank/periodicity.cpp
  src/bank/selection.cpp
  src/bank/channel.cpp
)

# The new decoder's sources (first prototype); later tasks add to this list.
set(KZ4AP_VITERBI_SOURCES
  src/viterbi/morse_tree.cpp
  src/viterbi/symbol_prior.cpp
  src/viterbi/fist.cpp
  src/viterbi/observation.cpp
  src/viterbi/search.cpp
  src/viterbi/hiss.cpp
  src/viterbi/front_filter.cpp
  src/viterbi/mark_template.cpp
  src/viterbi/systematic.cpp
  src/viterbi/amplitude.cpp
  src/viterbi/long_run.cpp
  src/viterbi/newborn.cpp
)

# The generated tables (plan 1b, Ruling 72, N6): sources written by kz4ap-viterbi-tables
# (bench/src/viterbi_tables_main.cpp) and committed. The tool links a static archive of kz4ap_engine_core's objects
# only (bench/CMakeLists.txt; Ruling 76), so it builds before any of them exists; no source the tool needs may read a
# generated table (OmegaBarTable::compiled() is defined in the generated omega_bar_table.cpp itself).
set(KZ4AP_GENERATED_SOURCES
  src/viterbi/omega_bar_table.cpp
  src/segmental/word_lm_table.cpp
)

# Every engine source except the generated tables, as an object library; kz4ap_engine is it plus the generated tables.
add_library(kz4ap_engine_core OBJECT
  src/morse.cpp
  src/wav_reader.cpp
  src/utc_time.cpp
  src/resampler.cpp
  src/recording_reader.cpp
  src/audio_input.cpp
  src/receiver_audio_source.cpp
  src/listen.cpp
  src/live_listen.cpp
  src/spectrum.cpp
  src/impulse_blanker.cpp
  src/channelizer.cpp
  src/channel_follower.cpp
  src/signal_detector.cpp
  src/classical_decoder.cpp
  src/engine.cpp
  src/cpu_time.cpp
  src/decoder_name.cpp
  src/file_iq_source.cpp
  src/stream_runner.cpp
  src/track_evidence.cpp
  src/keying_coherence.cpp
  src/callsign.cpp
  src/spots.cpp
  src/cluster_session.cpp
  src/matched_front_end.cpp
  src/frequency_tracker.cpp
  src/bank_decoder.cpp
  src/viterbi_decoder.cpp
  src/segmental_decoder.cpp
  src/worker_pool.cpp
  src/iq_recorder.cpp
  src/radio_trace.cpp
  src/delivery_clock.cpp
  src/sample_numbering.cpp
  src/sdrplay_source.cpp
  src/segmental/error_sign.cpp
  src/segmental/evidence.cpp
  src/segmental/fast_math.cpp
  src/segmental/search.cpp
  src/segmental/word_space.cpp
  ${KZ4AP_BANK_SOURCES}
  ${KZ4AP_VITERBI_SOURCES}
)
target_include_directories(kz4ap_engine_core PUBLIC include PRIVATE src)
target_include_directories(kz4ap_engine_core SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/pocketfft)
# The SDRplay API (design section 4): its headers, if the machine has them, give src/sdrplay_source.cpp its real form; its
# library is only ever loaded at run time, never linked, and without the headers everything else builds as usual.
if(WIN32)
  set(KZ4AP_SDRPLAY_HINTS "C:/Program Files/SDRplay/API/inc")
else()
  set(KZ4AP_SDRPLAY_HINTS /usr/local/include)
endif()
option(KZ4AP_WITH_SDRPLAY "Build the radio's source against the SDRplay API's headers, if they are found" ON)
if(KZ4AP_WITH_SDRPLAY)
  find_path(KZ4AP_SDRPLAY_INCLUDE_DIR sdrplay_api.h HINTS ${KZ4AP_SDRPLAY_HINTS}
            DOC "The folder of the SDRplay API's sdrplay_api.h")
endif()
if(KZ4AP_WITH_SDRPLAY AND KZ4AP_SDRPLAY_INCLUDE_DIR)
  message(STATUS "SDRplay API headers: ${KZ4AP_SDRPLAY_INCLUDE_DIR}")
  set_source_files_properties(src/sdrplay_source.cpp PROPERTIES
    COMPILE_DEFINITIONS KZ4AP_HAVE_SDRPLAY_HEADERS
    INCLUDE_DIRECTORIES "${KZ4AP_SDRPLAY_INCLUDE_DIR}")
  if(NOT WIN32)
    target_link_libraries(kz4ap_engine_core PUBLIC ${CMAKE_DL_LIBS})
  endif()
else()
  message(STATUS "SDRplay API headers not found: the radio is not available in this build")
endif()
target_compile_features(kz4ap_engine_core PUBLIC cxx_std_20)
# SLEEF's generated sleef.h and its static library (the duration fit's exp and log, src/bank/vecmath.hpp).
# Each vecmath_<set>.cpp is compiled for its instruction set and run only where vecmath.cpp finds it at run
# time; everything else stays plain x86-64.
target_include_directories(kz4ap_engine_core SYSTEM PRIVATE ${sleef_BINARY_DIR}/include)
target_link_libraries(kz4ap_engine_core PRIVATE sleef)
# The stream runner's thread.
find_package(Threads REQUIRED)
target_link_libraries(kz4ap_engine_core PUBLIC Threads::Threads)
if(MSVC)
  set_source_files_properties(src/bank/vecmath_avx.cpp PROPERTIES COMPILE_OPTIONS /arch:AVX)
  set_source_files_properties(src/bank/vecmath_avx2.cpp PROPERTIES COMPILE_OPTIONS /arch:AVX2)
  # As SLEEF builds its own AVX-512 code with MSVC: AVX2 code generation and AVX-512F intrinsics only (/arch:AVX512
  # would also emit AVX-512 CD, BW, DQ and VL instructions, which vecmath.cpp does not check for).
  set_source_files_properties(src/bank/vecmath_avx512.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2;/D__AVX512F__")
else()
  set_source_files_properties(src/bank/vecmath_avx.cpp PROPERTIES COMPILE_OPTIONS -mavx)
  set_source_files_properties(src/bank/vecmath_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
  set_source_files_properties(src/bank/vecmath_avx512.cpp PROPERTIES COMPILE_OPTIONS -mavx512f)
endif()
if(MSVC)
  target_compile_options(kz4ap_engine_core PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap_engine_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(kz4ap_engine ${KZ4AP_GENERATED_SOURCES})
add_library(kz4ap::engine ALIAS kz4ap_engine)
target_link_libraries(kz4ap_engine PUBLIC kz4ap_engine_core)
if(MSVC)
  target_compile_options(kz4ap_engine PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(kz4ap_engine PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(kz4ap_engine_tests
  tests/morse_test.cpp
  tests/wav_reader_test.cpp
  tests/spectrum_test.cpp
  tests/channelizer_test.cpp
  tests/channel_follower_test.cpp
  tests/signal_detector_test.cpp
  tests/classical_decoder_test.cpp
  tests/engine_test.cpp
  tests/stream_runner_test.cpp
  tests/track_evidence_test.cpp
  tests/keying_coherence_test.cpp
  tests/callsign_test.cpp
  tests/worker_pool_test.cpp
  tests/iq_recorder_test.cpp
  tests/radio_trace_test.cpp
  tests/delivery_clock_test.cpp
  tests/sample_numbering_test.cpp
  tests/gap_fill_test.cpp
  tests/live_start_test.cpp
  tests/matched_front_end_test.cpp
  tests/frequency_tracker_test.cpp
  tests/listen_test.cpp
  tests/live_listen_test.cpp
  tests/audio_input_test.cpp
  tests/receiver_audio_source_test.cpp
  tests/impulse_blanker_test.cpp
  tests/spots_test.cpp
  tests/cluster_session_test.cpp
)
target_link_libraries(kz4ap_engine_tests PRIVATE kz4ap::engine GTest::gtest_main)
# worker_pool_test.cpp tests the pool, which is private to the engine.
target_include_directories(kz4ap_engine_tests PRIVATE src)
gtest_discover_tests(kz4ap_engine_tests)
# The spots' SNR correction measured on its whole jittered grid, 48 cases, printed (docs/signal-processing.md, A.16); about a minute on
# the Windows PC. Labeled measurement: the default test presets exclude it (without KZ4AP_MEASUREMENT the test runs every 4th case).
add_test(NAME SpotSnr.Measurement COMMAND kz4ap_engine_tests --gtest_filter=SpotSnr.TheEnginesLevelOnAKeyedCarrierOfKnownSnr)
set_tests_properties(SpotSnr.Measurement PROPERTIES ENVIRONMENT KZ4AP_MEASUREMENT=1 LABELS measurement)
# The live receiver-audio path's CPU per second of stream, printed (docs/signal-processing.md, A.1, "Receiver audio"); KZ4AP_RX_AUDIO_WAV names
# a receiver-audio WAV for its whole-pipeline part. Labeled measurement (without KZ4AP_MEASUREMENT the test skips).
add_test(NAME ReceiverAudioCpu.Measurement COMMAND kz4ap_engine_tests --gtest_filter=ReceiverAudioCpu.MsPerSecondOfStream)
set_tests_properties(ReceiverAudioCpu.Measurement PROPERTIES ENVIRONMENT KZ4AP_MEASUREMENT=1 LABELS measurement)
# A gap in a radio's stream filled with zeros or spliced out, scored in the 5 s after it (docs/signal-processing.md, A.9b, "Gaps in
# the radio's stream"), printed. Labeled measurement (without KZ4AP_MEASUREMENT the test skips).
add_test(NAME GapFill.Measurement COMMAND kz4ap_engine_tests --gtest_filter=GapFill.Measurement)
set_tests_properties(GapFill.Measurement PROPERTIES ENVIRONMENT KZ4AP_MEASUREMENT=1 LABELS measurement)
# The clock check replayed over the first radio trace (build/trace-1/trace.csv, git-ignored; KZ4AP_RADIO_TRACE for another), with
# losses cut into it. Desktop only: registered only where the trace is (KZ4AP_RADIO_TRACE_CSV, by default the repository's
# build/trace-1/trace.csv; a worktree has none unless pointed at it). Labeled measurement, so the default run leaves it out; with
# KZ4AP_MEASUREMENT set, a missing trace fails the test. Results: build/trace-1-analysis/sc3-trace-replay.log (docs/decision-log.md).
set(KZ4AP_RADIO_TRACE_CSV "${PROJECT_SOURCE_DIR}/build/trace-1/trace.csv" CACHE FILEPATH "a radio callback trace for DeliveryClock.TraceReplay")
if(EXISTS "${KZ4AP_RADIO_TRACE_CSV}")
  add_test(NAME DeliveryClock.TraceReplay COMMAND kz4ap_engine_tests --gtest_filter=DeliveryClock.TraceReplay)
  set_tests_properties(DeliveryClock.TraceReplay PROPERTIES ENVIRONMENT
                       "KZ4AP_MEASUREMENT=1;KZ4AP_RADIO_TRACE=${KZ4AP_RADIO_TRACE_CSV}" LABELS measurement)
endif()

# SdrplaySource against a stand-in for the API's library: where the API's headers are, on Windows, with no service or radio
# needed.
if(WIN32 AND KZ4AP_WITH_SDRPLAY AND KZ4AP_SDRPLAY_INCLUDE_DIR)
  add_library(kz4ap_fake_sdrplay SHARED tests/sdrplay_fake_api.cpp)
  target_include_directories(kz4ap_fake_sdrplay PRIVATE "${KZ4AP_SDRPLAY_INCLUDE_DIR}")
  add_executable(kz4ap_sdrplay_tests tests/sdrplay_source_test.cpp)
  target_link_libraries(kz4ap_sdrplay_tests PRIVATE kz4ap::engine GTest::gtest_main)
  target_compile_definitions(kz4ap_sdrplay_tests PRIVATE KZ4AP_FAKE_SDRPLAY_DLL="$<TARGET_FILE:kz4ap_fake_sdrplay>")
  add_dependencies(kz4ap_sdrplay_tests kz4ap_fake_sdrplay)
  gtest_discover_tests(kz4ap_sdrplay_tests)
endif()

# The bank decoder's tests. nlohmann/json is a test-only dependency (golden values); the engine
# library does not link it.
add_executable(kz4ap_bank_tests
  tests/bank/config_test.cpp
  tests/bank/filters_test.cpp
  tests/bank/noise_test.cpp
  tests/bank/keying_test.cpp
  tests/bank/fit_test.cpp
  tests/bank/periodicity_test.cpp
  tests/bank/selection_test.cpp
  tests/bank/channel_test.cpp
  tests/bank_decoder_test.cpp
)
target_link_libraries(kz4ap_bank_tests PRIVATE kz4ap::engine nlohmann_json::nlohmann_json GTest::gtest_main)
# fit_test.cpp compares the fit's exp and log implementations (src/bank/vecmath.hpp).
target_include_directories(kz4ap_bank_tests PRIVATE src)
target_compile_definitions(kz4ap_bank_tests PRIVATE
  KZ4AP_BANK_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bank")
gtest_discover_tests(kz4ap_bank_tests)
# Plan B task B2(a): the fit's frozen-copy sweeps at their full sizes (10^6 observations per configuration at
# every grid point, 2000 random fits per configuration and number of refinement steps), about 6 min on the
# Linux machine and 41 min on the Windows PC (since B2(b)). Labeled full-sweep: the default test presets exclude it,
# the presets windows-full-sweep and linux-full-sweep run only the tests so labeled (this one and the new decoder's
# below; ctest's -R picks one).
add_test(NAME BankFitB2a.FullSweep COMMAND kz4ap_bank_tests --gtest_filter=BankFitB2a.*)
set_tests_properties(BankFitB2a.FullSweep PROPERTIES ENVIRONMENT KZ4AP_FIT_FULL_SWEEP=1 LABELS full-sweep)

# The new decoder's tests (first prototype); later tasks add to this list.
add_executable(kz4ap_viterbi_tests
  tests/viterbi/morse_tree_test.cpp
  tests/viterbi/symbol_prior_test.cpp
  tests/viterbi/fist_test.cpp
  tests/viterbi/observation_test.cpp
  tests/viterbi/search_test.cpp
  tests/viterbi/hiss_test.cpp
  tests/viterbi/receiver_profile_test.cpp
  tests/viterbi/front_filter_test.cpp
  tests/viterbi/mark_template_test.cpp
  tests/viterbi/systematic_test.cpp
  tests/viterbi/amplitude_test.cpp
  tests/viterbi/long_run_test.cpp
  tests/viterbi/newborn_test.cpp
  tests/viterbi_decoder_test.cpp
  tests/segmental/segmental_test.cpp
  tests/segmental/error_sign_test.cpp
  tests/segmental/word_space_test.cpp
)
target_link_libraries(kz4ap_viterbi_tests PRIVATE kz4ap::engine GTest::gtest_main)
gtest_discover_tests(kz4ap_viterbi_tests)
# The search's full-size test: the speed step and the constant-speed stations at every level from +10 to +28 dB S500
# on three seeds; about 9.5 min on the Windows PC. Labeled full-sweep: the default test presets exclude it
# (without KZ4AP_SEARCH_FULL_SWEEP the test skips), the presets windows-full-sweep and linux-full-sweep run it.
add_test(NAME Search.FullSweep COMMAND kz4ap_viterbi_tests --gtest_filter=Search.FollowsASpeedStepAtEverySnr)
set_tests_properties(Search.FullSweep PROPERTIES ENVIRONMENT KZ4AP_SEARCH_FULL_SWEEP=1 LABELS full-sweep)
# The decoder's ten minutes of noise at the ceiling, with its CPU per channel-second; about 3 min on the Windows PC.
# Labeled full-sweep as above (without KZ4AP_VITERBI_FULL_SWEEP the test runs on one minute of noise).
add_test(NAME ViterbiDecoder.FullSweep COMMAND kz4ap_viterbi_tests --gtest_filter=ViterbiDecoder.TenMinutesOfNoise)
set_tests_properties(ViterbiDecoder.FullSweep PROPERTIES ENVIRONMENT KZ4AP_VITERBI_FULL_SWEEP=1 LABELS full-sweep)
# The strong stations, +30 to +60 dB S500 at 16 positions of the keying edge within a sample (the systematic term);
# about 2.5 min on the Windows PC. Labeled full-sweep as above (without KZ4AP_VITERBI_FULL_SWEEP the test skips).
add_test(NAME ViterbiDecoder.StrongFullSweep COMMAND kz4ap_viterbi_tests
         --gtest_filter=ViterbiDecoder.StrongStationsAtEveryEdgePosition)
set_tests_properties(ViterbiDecoder.StrongFullSweep PROPERTIES ENVIRONMENT KZ4AP_VITERBI_FULL_SWEEP=1
                     LABELS full-sweep)
# The front filter's output noise measured through the channelizer: 600 s of white noise at 48 and 192 kHz (Part 15,
# item 1 of the design notes' amendment of 2026-10-25). Labeled full-sweep as above (without
# KZ4AP_FRONT_FILTER_FULL_SWEEP the test skips).
add_test(NAME OutputNoise.FullSweep COMMAND kz4ap_viterbi_tests
         --gtest_filter=OutputNoise.MeasuredThroughTheChannelizer)
set_tests_properties(OutputNoise.FullSweep PROPERTIES ENVIRONMENT KZ4AP_FRONT_FILTER_FULL_SWEEP=1
                     LABELS full-sweep)
# make_template_tables' build time at 192 kHz, under 1 s on the desktop (heuristic bound; plan 1b, Task 4). Labeled
# measurement: the default test presets exclude it (without KZ4AP_MEASUREMENT the test skips).
add_test(NAME MarkTemplate.Measurement COMMAND kz4ap_viterbi_tests --gtest_filter=MarkTemplate.BuildsQuickly)
set_tests_properties(MarkTemplate.Measurement PROPERTIES ENVIRONMENT KZ4AP_MEASUREMENT=1 LABELS measurement)
# The noise-in-Omega_bar variant's table against its direct integral (plan 1b, Task 8). The table is generated into
# build/viterbi-tables/ by kz4ap-viterbi-tables omega-bar-variant and never committed (Ruling 65); labeled needs-table,
# and reported as skipped while the file is absent (without KZ4AP_OMEGA_BAR_VARIANT_TABLE the test skips).
add_test(NAME OmegaBarVariant.NeedsTable COMMAND kz4ap_viterbi_tests
         --gtest_filter=OmegaBarVariant.TableMatchesTheDirectIntegral)
set(KZ4AP_OMEGA_BAR_VARIANT_TABLE ${PROJECT_SOURCE_DIR}/build/viterbi-tables/omega-bar-variant-v1.bin)
set_tests_properties(OmegaBarVariant.NeedsTable PROPERTIES
                     ENVIRONMENT KZ4AP_OMEGA_BAR_VARIANT_TABLE=${KZ4AP_OMEGA_BAR_VARIANT_TABLE}
                     LABELS needs-table SKIP_REGULAR_EXPRESSION "\\[  SKIPPED \\]")
# The newborn integral's approximations (plan 1b, Task 9; design notes part 15, item 2, run in Task 16): the grid against
# a dense integral from noise to +85 dB S500 and the amplitude held constant under fading, written to
# build/measurements/newborn/. Labeled measurement (without KZ4AP_MEASUREMENT the test skips).
add_test(NAME Newborn.Measurement COMMAND kz4ap_viterbi_tests --gtest_filter=Newborn.ApproximationsMeasured)
set_tests_properties(Newborn.Measurement PROPERTIES
                     ENVIRONMENT "KZ4AP_MEASUREMENT=1;KZ4AP_MEASUREMENT_DIR=${PROJECT_SOURCE_DIR}/build/measurements"
                     LABELS measurement)
# The newborn integral's CPU per newborn-sample, 500 newborns on noise and on a mix of levels (plan 1b, Task 9, step 4).
# Labeled measurement as above.
add_test(NAME Newborn.CpuMeasurement COMMAND kz4ap_viterbi_tests --gtest_filter=Newborn.CpuPerNewbornSample)
set_tests_properties(Newborn.CpuMeasurement PROPERTIES ENVIRONMENT KZ4AP_MEASUREMENT=1 LABELS measurement)
