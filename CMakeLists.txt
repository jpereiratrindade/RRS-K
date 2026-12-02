cmake_minimum_required(VERSION 3.28)
project(rrsk VERSION 0.2.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(rrsk_warnings INTERFACE)
target_compile_options(rrsk_warnings INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
)

add_library(rrsk_core STATIC
    src/sha256.cpp
    src/json.cpp
    src/state.cpp
    src/invariants.cpp
    src/kernel.cpp
    src/persistence.cpp
    src/contract.cpp
    src/bundle.cpp
    src/migration.cpp
    src/mcp.cpp
    src/rest.cpp
)
target_include_directories(rrsk_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(rrsk_core PUBLIC rrsk_warnings)

add_executable(rrsk
    src/cli/main.cpp
)
target_link_libraries(rrsk PRIVATE rrsk_core)

add_executable(rrsk_dual_domain_experiment
    experiments/dual_domain_experiment.cpp
)
target_link_libraries(rrsk_dual_domain_experiment PRIVATE rrsk_core)

add_executable(rrsk_autonomy_portability_experiment
    experiments/autonomy_and_portability_experiment.cpp
)
target_link_libraries(rrsk_autonomy_portability_experiment PRIVATE rrsk_core)

add_executable(rrsk_continuity_migration_experiment
    experiments/continuity_migration_experiment.cpp
)
target_link_libraries(rrsk_continuity_migration_experiment PRIVATE rrsk_core)
target_compile_definitions(rrsk_continuity_migration_experiment PRIVATE
    RRSK_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
)

add_executable(rrsk_tests
    tests/kernel_tests.cpp
)
target_link_libraries(rrsk_tests PRIVATE rrsk_core)
target_compile_definitions(rrsk_tests PRIVATE
    RRSK_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
)

enable_testing()
add_test(NAME rrsk_unit_and_invariant_tests COMMAND rrsk_tests)
add_test(NAME rrsk_dual_domain_experiment COMMAND rrsk_dual_domain_experiment)
add_test(NAME rrsk_autonomy_portability_experiment COMMAND rrsk_autonomy_portability_experiment)
add_test(NAME rrsk_continuity_migration_experiment COMMAND rrsk_continuity_migration_experiment)

