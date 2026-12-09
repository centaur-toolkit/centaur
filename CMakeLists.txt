cmake_minimum_required(VERSION 3.16)

project(centaur VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CENTAUR_WARNINGS_AS_ERRORS "Build with -Wall -Wextra -Wpedantic -Werror" OFF)
set(CENTAUR_SANITIZERS "" CACHE STRING
    "Comma-separated sanitizers to enable, e.g. address,undefined")

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    if(CENTAUR_WARNINGS_AS_ERRORS)
        add_compile_options(-Wall -Wextra -Wpedantic -Werror)
    endif()
    if(CENTAUR_SANITIZERS)
        add_compile_options(-fsanitize=${CENTAUR_SANITIZERS} -fno-omit-frame-pointer
                            -fno-sanitize-recover=all)
        add_link_options(-fsanitize=${CENTAUR_SANITIZERS})
    endif()
endif()

add_library(centaur_core
    src/analog_rules.cpp
    src/canonical.cpp
    src/constraint.cpp
    src/dimension.cpp
    src/egraph.cpp
    src/expr.cpp
    src/format.cpp
    src/mna.cpp
    src/netlist.cpp
    src/parser.cpp
    src/polynomial.cpp
    src/rational.cpp
    src/rewrite.cpp
    src/solve.cpp
    src/topology.cpp
)

target_include_directories(centaur_core PUBLIC include)

add_executable(centaur src/main.cpp)
target_link_libraries(centaur PRIVATE centaur_core)

enable_testing()

# Unit tests: one executable per source, each a single CTest test.
function(centaur_unit_test name source)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE centaur_core)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

centaur_unit_test(centaur_tests tests/test_optimizer.cpp)
centaur_unit_test(centaur_rational_tests tests/test_rational.cpp)
centaur_unit_test(centaur_polynomial_tests tests/test_polynomial.cpp)
centaur_unit_test(centaur_canonical_tests tests/test_canonical.cpp)
centaur_unit_test(centaur_format_tests tests/test_format.cpp)
centaur_unit_test(centaur_dimension_tests tests/test_dimension.cpp)

# The remaining tests are named cases kept in a file. Their names are read out
# of that file at configure time, so that every case is a CTest test of its own
# (ctest -R <name>), and the file is watched so that adding a case reconfigures.
#
# Sets <names_var> to the first capture group of <pattern> for each line of
# <file> that matches it.
function(centaur_case_names names_var file pattern)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${file})
    file(STRINGS ${file} lines REGEX "${pattern}")
    if(NOT lines)
        message(FATAL_ERROR "No test cases found in ${file}")
    endif()
    set(names "")
    foreach(line IN LISTS lines)
        string(REGEX REPLACE "${pattern}.*" "\\1" name "${line}")
        list(APPEND names ${name})
    endforeach()
    set(${names_var} ${names} PARENT_SCOPE)
endfunction()

# Chapter 4 exercises: functions of one executable, selected by name.
add_executable(centaur_chapter4_tests tests/test_chapter4.cpp)
target_link_libraries(centaur_chapter4_tests PRIVATE centaur_core)
centaur_case_names(chapter4_cases
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_chapter4.cpp
    "^[ \t]*\\{\"(exercise_4_[^\"]+)\"")
foreach(case IN LISTS chapter4_cases)
    add_test(NAME ${case} COMMAND centaur_chapter4_tests ${case})
endforeach()

# Command-line cases: tests/cli_cases.txt describes each command and the
# output it must produce; centaur_cli_tests runs them against the centaur
# executable from the repository root, where the example paths resolve.
add_executable(centaur_cli_tests tests/cli_runner.cpp)
set(CENTAUR_CLI_CASES ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_cases.txt)
centaur_case_names(cli_cases ${CENTAUR_CLI_CASES} "^test ([A-Za-z0-9_]+)")
foreach(case IN LISTS cli_cases)
    add_test(
        NAME ${case}
        COMMAND centaur_cli_tests ${CENTAUR_CLI_CASES} $<TARGET_FILE:centaur> ${case}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )
endforeach()
