# Core tests (doctest, C++17), one executable per module. Ported from Tests/*.
zx_fetch_doctest()

set(ZX_TEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

function(zx_add_test_suite name)
  cmake_parse_arguments(A "" "LIB" "SOURCES;ARGS" ${ARGN})
  add_executable(${name} ${A_SOURCES} ${ZX_TEST_DIR}/test_main.cpp)
  target_link_libraries(${name} PRIVATE ${A_LIB} doctest::doctest)
  target_include_directories(${name} PRIVATE ${ZX_TEST_DIR})
  target_compile_definitions(${name} PRIVATE
    ZX_SOURCE_DIR="${PROJECT_SOURCE_DIR}" _CRT_SECURE_NO_WARNINGS)
  if(MSVC)
    target_compile_options(${name} PRIVATE /W3 /utf-8 /bigobj)
  else()
    target_compile_options(${name} PRIVATE -Wall)
  endif()
  set_target_properties(${name} PROPERTIES FOLDER tests)
  add_test(NAME ${name} COMMAND ${name} ${A_ARGS} WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
  set_tests_properties(${name} PROPERTIES TIMEOUT 1800)
endfunction()

zx_add_test_suite(z80_tests LIB zx::z80
  SOURCES z80/test_machine.cpp z80/fuse_tests.cpp z80/z80_unit_tests.cpp z80/zex_tests.cpp z80/speed_tests.cpp)

zx_add_test_suite(zxmachine_tests LIB zx::zxmachine
  SOURCES machine/machine_tests.cpp machine/media_tests.cpp machine/state_tests.cpp machine/tape_record_tests.cpp)

zx_add_test_suite(zxtape_tests LIB zx::zxtape
  SOURCES tape/tap_tzx_tests.cpp tape/wav_tests.cpp tape/tape_state_tests.cpp tape/tape_writer_tests.cpp)

zx_add_test_suite(zxbeta_tests LIB zx::zxbeta
  SOURCES beta/beta_fdc_tests.cpp beta/beta_image_state_tests.cpp)

# The NES tests that need downloaded data (scripts/fetch-nes-tests.sh) get their
# own ctest entries, so that without the data they show up as "Skipped".
zx_add_test_suite(m6502_tests LIB zx::m6502
  SOURCES nes/m6502_unit_tests.cpp nes/m6502_nestest_tests.cpp nes/m6502_vector_tests.cpp
  ARGS --test-suite-exclude=nestest,vectors)
foreach(data nestest vectors)
  add_test(NAME m6502_${data}_tests COMMAND m6502_tests --test-suite=${data}
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
  set_tests_properties(m6502_${data}_tests PROPERTIES TIMEOUT 1800
    SKIP_REGULAR_EXPRESSION "\\[SKIPPED\\]")
endforeach()

zx_add_test_suite(nesmachine_tests LIB zx::nesmachine
  SOURCES nes/nesmachine_tests.cpp nes/nesmachine_mapper_tests.cpp nes/nesmachine_rom_tests.cpp nes/nes_apu_tests.cpp nes/nes_state_tests.cpp
  ARGS --test-suite-exclude=testroms)
find_package(Threads REQUIRED)
target_link_libraries(nesmachine_tests PRIVATE Threads::Threads)
# The mapper tests use the private cartridge interface.
target_include_directories(nesmachine_tests PRIVATE ${PROJECT_SOURCE_DIR}/Sources/NESMachine)
add_test(NAME nesmachine_testroms_tests COMMAND nesmachine_tests --test-suite=testroms
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
set_tests_properties(nesmachine_testroms_tests PROPERTIES TIMEOUT 1800
  SKIP_REGULAR_EXPRESSION "\\[SKIPPED\\]")
