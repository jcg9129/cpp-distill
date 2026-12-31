# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(distill_test_helper helper.cpp)
target_link_libraries(distill_test_helper PRIVATE distill_core)
if(WIN32)
  target_compile_definitions(distill_test_helper PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
add_executable(distill_unit_tests main.cpp timings_test.cpp prune_cache_test.cpp command_test.cpp process_test.cpp probe_test.cpp lex_test.cpp names_test.cpp inline_test.cpp profile_test.cpp judge_probe_test.cpp resolve_test.cpp validate_test.cpp preprocess_test.cpp option_model_test.cpp native_gate_test.cpp prune_test.cpp portable_traits_test.cpp render_test.cpp shorten_names_test.cpp pipeline_test.cpp)
target_link_libraries(distill_unit_tests PRIVATE distill_core distill_test_evaluate)
add_executable(distill_preprocess_bench EXCLUDE_FROM_ALL preprocess_bench.cpp)
target_include_directories(distill_preprocess_bench PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
target_link_libraries(distill_preprocess_bench PRIVATE distill_core)
# Both Linux entries in ci.yml (posix_spawn and fork) run the full equivalence
# matrices. Other platforms keep representative success, failure and fallback
# cases. The override also lets Linux developers measure that smaller selection.
set(exhaustive_equivalence_default OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(exhaustive_equivalence_default ON)
endif()
option(DISTILL_TEST_EXHAUSTIVE_EQUIVALENCE
  "Run exhaustive pipeline equivalence and option matrices"
  ${exhaustive_equivalence_default})
if(DISTILL_TEST_EXHAUSTIVE_EQUIVALENCE)
  target_compile_definitions(distill_unit_tests PRIVATE DISTILL_TEST_EXHAUSTIVE_EQUIVALENCE=1)
endif()
if(DISTILL_HAVE_ADDCHDIR_NP AND NOT DISTILL_FORCE_FORK_SPAWN)
  target_compile_definitions(distill_unit_tests PRIVATE DISTILL_TEST_HAVE_SPAWN_CHDIR=1)
endif()
target_compile_definitions(distill_unit_tests PRIVATE
  DISTILL_EXPECTED_VERSION="${DISTILL_VERSION}"
  DISTILL_EXPECTED_COMMIT="${DISTILL_COMMIT}"
  DISTILL_EXPECTED_LLVM_REVISION="${DISTILL_LLVM_REVISION}")
target_compile_definitions(distill_unit_tests PRIVATE DISTILL_PIPELINE_CASES="${PROJECT_SOURCE_DIR}/tests/cases/pipeline" DISTILL_EXTENSION_DATA="${PROJECT_SOURCE_DIR}/data/extensions" DISTILL_PROFILE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/profile" DISTILL_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/probe")
# The production CLI, with unreachable Clang entry points stubbed for these
# merge-only tests. This also compiles main.cpp in the LLVM-free configuration.
add_executable(distill_timings_test_cli
  "${PROJECT_SOURCE_DIR}/src/cli/main.cpp"
  "${PROJECT_SOURCE_DIR}/src/cli/judge.cpp" timings_cli_stubs.cpp)
target_link_libraries(distill_timings_test_cli PRIVATE distill_core)
add_dependencies(distill_unit_tests distill_test_helper distill_timings_test_cli)
# Keep separate budgets for the real compiler equivalence tests. Running the
# binary without filters runs the complete selection for the current platform.
add_test(NAME unit COMMAND distill_unit_tests
  --exclude-filter pipeline_jobs_ --exclude-filter pipeline_verify_final_)
add_test(NAME unit_jobs COMMAND distill_unit_tests --filter pipeline_jobs_ --exclude-filter pipeline_jobs_matrix_
  --exclude-filter pipeline_jobs_deadline_)
# Deadline tests mostly sleep on injected delays; a separate entry lets ctest -j
# overlap them with the CPU-bound entries.
add_test(NAME unit_jobs_deadlines COMMAND distill_unit_tests --filter pipeline_jobs_deadline_)
add_test(NAME unit_jobs_matrix_baseline COMMAND distill_unit_tests --filter pipeline_jobs_matrix_baseline_)
add_test(NAME unit_jobs_matrix_raw_flat COMMAND distill_unit_tests --filter pipeline_jobs_matrix_raw_flat_)
add_test(NAME unit_jobs_matrix_rendering COMMAND distill_unit_tests --filter pipeline_jobs_matrix_rendering_)
add_test(NAME unit_jobs_matrix_analysis COMMAND distill_unit_tests --filter pipeline_jobs_matrix_analysis_)
add_test(NAME unit_verify_final COMMAND distill_unit_tests --filter pipeline_verify_final_)
set_tests_properties(unit unit_jobs unit_verify_final PROPERTIES TIMEOUT 240)
# The deadline matrix takes 200-230 s on the macOS runner (2026-12-31).
set_tests_properties(unit_jobs_deadlines PROPERTIES TIMEOUT 300)
# The baseline/raw/flat/rendering matrix covers four job counts and both rendering
# options with all/final verification, using real compiler builds. It is split
# across entries so ctest -j can run independent fault groups concurrently.
# Early analysis has its own native/worker/retry/flat-failure fault matrix.
set_tests_properties(unit_jobs_matrix_baseline unit_jobs_matrix_raw_flat unit_jobs_matrix_rendering unit_jobs_matrix_analysis PROPERTIES TIMEOUT 300)
# Replace the baseline object in these test binaries with a synthetic baseline
# emitted by the real merger/embedder. The committed matrix data stays untouched.
set(member_fixture "${CMAKE_CURRENT_BINARY_DIR}/embedded_members.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}"
  "${PROJECT_SOURCE_DIR}/ci/library/fixtures/embedded_members.py" "${member_fixture}"
  RESULT_VARIABLE member_fixture_result)
if(NOT member_fixture_result EQUAL 0)
  message(FATAL_ERROR "Cannot generate embedded member inventory test fixture")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${PROJECT_SOURCE_DIR}/ci/library/fixtures/embedded_members.py")
add_executable(distill_embedded_members_test embedded_members_test.cpp "${member_fixture}")
target_link_libraries(distill_embedded_members_test PRIVATE distill_core)
target_compile_definitions(distill_embedded_members_test PRIVATE DISTILL_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/probe")
if(TARGET distill_clang)
  add_executable(distill_inventory_test_worker "${PROJECT_SOURCE_DIR}/src/clang/prune_worker.cpp" "${member_fixture}")
  target_link_libraries(distill_inventory_test_worker PRIVATE distill_clang)
  add_test(NAME embedded_members COMMAND distill_embedded_members_test "$<TARGET_FILE:distill_inventory_test_worker>")
else()
  add_test(NAME embedded_members COMMAND distill_embedded_members_test)
endif()
set_tests_properties(embedded_members PROPERTIES TIMEOUT 60)
set(macro_fixture "${CMAKE_CURRENT_BINARY_DIR}/embedded_standard_macros.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}"
  "${PROJECT_SOURCE_DIR}/ci/library/fixtures/embedded_standard_macros.py" "${macro_fixture}"
  RESULT_VARIABLE macro_fixture_result)
if(NOT macro_fixture_result EQUAL 0)
  message(FATAL_ERROR "Cannot generate standard library macro test fixture")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${PROJECT_SOURCE_DIR}/ci/library/fixtures/embedded_standard_macros.py")
add_executable(distill_library_macros_test library_macros_test.cpp "${macro_fixture}")
target_link_libraries(distill_library_macros_test PRIVATE distill_core distill_test_evaluate)
target_compile_definitions(distill_library_macros_test PRIVATE DISTILL_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/probe")
add_test(NAME library_macros COMMAND distill_library_macros_test)
set_tests_properties(library_macros PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
if(TARGET distill_clang)
  add_test(NAME library_macros_clang COMMAND distill_library_macros_test)
  add_test(NAME library_macros_differential COMMAND distill_library_macros_test)
  set_tests_properties(library_macros_clang PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77 ENVIRONMENT "DISTILL_TEST_EVALUATOR=clang")
  set_tests_properties(library_macros_differential PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77 ENVIRONMENT "DISTILL_TEST_EVALUATOR=differential")
  add_test(NAME resolver_clang COMMAND distill_unit_tests --filter resolve_)
  set_tests_properties(resolver_clang PROPERTIES TIMEOUT 120 ENVIRONMENT "DISTILL_TEST_EVALUATOR=clang")
  add_test(NAME resolver_differential COMMAND distill_unit_tests --filter resolve_)
  set_tests_properties(resolver_differential PROPERTIES TIMEOUT 120 ENVIRONMENT "DISTILL_TEST_EVALUATOR=differential")
endif()

if(TARGET distill)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_test(NAME judge_diagnostic_cli COMMAND "${Python3_EXECUTABLE}"
    "${PROJECT_SOURCE_DIR}/ci/profiles/test_probe_cli.py" "$<TARGET_FILE:distill>"
    "${PROJECT_SOURCE_DIR}/tests/unit/fixtures/profile")
  set_tests_properties(judge_diagnostic_cli PROPERTIES TIMEOUT 60)
endif()

add_test(NAME portable_traits_generator COMMAND "${Python3_EXECUTABLE}"
  "${PROJECT_SOURCE_DIR}/ci/names/portable_traits.py" --check)
set_tests_properties(portable_traits_generator PROPERTIES TIMEOUT 20)

# Optional in-process resolution/selection benchmark; needs an external ATL tree.
add_executable(distill_resolve_bench EXCLUDE_FROM_ALL resolve_bench.cpp)
target_link_libraries(distill_resolve_bench PRIVATE distill_core distill_test_evaluate)
