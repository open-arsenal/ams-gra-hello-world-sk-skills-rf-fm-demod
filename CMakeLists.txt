cmake_minimum_required(VERSION 3.25)

if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

project(rf_fm_demod VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Boost REQUIRED COMPONENTS system uuid)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

add_subdirectory(vendor/ams-interfaces/mel)
add_subdirectory(vendor/ams-interfaces/rfmel)

add_library(rf_fm_demod_warnings INTERFACE)
target_compile_options(rf_fm_demod_warnings INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Werror>
)

add_library(rf_fm_demod_logging STATIC
    src/logging.cpp
)

target_include_directories(rf_fm_demod_logging
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(rf_fm_demod_logging
    PUBLIC
        spdlog::spdlog
    PRIVATE
        rf_fm_demod_warnings
)

target_compile_features(rf_fm_demod_logging PUBLIC cxx_std_20)

add_library(rf_fm_demod_dsp STATIC
    src/dsp.cpp
)

target_include_directories(rf_fm_demod_dsp
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(rf_fm_demod_dsp PUBLIC cxx_std_20)
target_link_libraries(rf_fm_demod_dsp PRIVATE rf_fm_demod_warnings)

add_library(rf_fm_demod_c2 STATIC
    src/c2.cpp
)

target_include_directories(rf_fm_demod_c2
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(rf_fm_demod_c2
    PUBLIC
        nlohmann_json::nlohmann_json
    PRIVATE
        Boost::headers
        Boost::system
        Boost::uuid
        rf_fm_demod_warnings
)

target_compile_features(rf_fm_demod_c2 PUBLIC cxx_std_20)

add_library(rf_fm_demod_runtime STATIC
    src/runtime.cpp
)

target_include_directories(rf_fm_demod_runtime
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(rf_fm_demod_runtime
    PUBLIC
        rf_fm_demod_c2
        rf_fm_demod_dsp
        nlohmann_json::nlohmann_json
        mel
        rfmel
    PRIVATE
        ${CMAKE_DL_LIBS}
        Boost::headers
        Boost::system
        Boost::uuid
        rf_fm_demod_logging
        rf_fm_demod_warnings
)

target_compile_features(rf_fm_demod_runtime PUBLIC cxx_std_20)

add_executable(rf-fm-demod
    src/main.cpp
)

target_link_libraries(rf-fm-demod
    PRIVATE
        rf_fm_demod_runtime
        rf_fm_demod_logging
        rf_fm_demod_warnings
)

target_compile_features(rf-fm-demod PRIVATE cxx_std_20)

add_executable(rf-fm-demod-owp-fixture
    scripts/owp_fixture.cpp
)

target_link_libraries(rf-fm-demod-owp-fixture
    PRIVATE
        Boost::headers
        Boost::system
        nlohmann_json::nlohmann_json
        rf_fm_demod_logging
        rf_fm_demod_warnings
)

target_compile_features(rf-fm-demod-owp-fixture PRIVATE cxx_std_20)

install(TARGETS rf-fm-demod RUNTIME DESTINATION bin)

enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(GTest CONFIG REQUIRED)

add_test(NAME owp_fixture_info_frame
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_owp_fixture_info.py
        --fixture $<TARGET_FILE:rf-fm-demod-owp-fixture>
)

add_test(NAME owp_fixture_protocol_validation
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_owp_fixture_protocol.py
        --fixture $<TARGET_FILE:rf-fm-demod-owp-fixture>
)

add_executable(rf_mel_loader_smoke
    tests/rf_mel_loader_smoke.cpp
)

target_link_libraries(rf_mel_loader_smoke
    PRIVATE
        rf_fm_demod_runtime
        rf_fm_demod_logging
        rf_fm_demod_warnings
)

target_compile_features(rf_mel_loader_smoke PRIVATE cxx_std_20)

file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/rf_mel_missing_library_registry.json
    "{\n"
    "  \"1\": {\n"
    "    \"config\": \"config.json\",\n"
    "    \"library\": \"/tmp/rf-fm-demod-missing-loader-smoke.so\"\n"
    "  }\n"
    "}\n"
)
add_test(NAME rf_mel_loader_smoke_missing_library
    COMMAND rf_mel_loader_smoke ${CMAKE_CURRENT_BINARY_DIR}/rf_mel_missing_library_registry.json 1
)
set_tests_properties(rf_mel_loader_smoke_missing_library PROPERTIES WILL_FAIL TRUE)

add_library(rf_mel_missing_symbol_fixture SHARED
    tests/rf_mel_missing_symbol_fixture.cpp
)

target_link_libraries(rf_mel_missing_symbol_fixture
    PRIVATE
        rf_fm_demod_warnings
)

target_compile_features(rf_mel_missing_symbol_fixture PRIVATE cxx_std_20)

add_library(rf_mel_null_factory_fixture SHARED
    tests/rf_mel_null_factory_fixture.cpp
)

target_link_libraries(rf_mel_null_factory_fixture
    PRIVATE
        rfmel
        mel
        rf_fm_demod_warnings
)

target_compile_features(rf_mel_null_factory_fixture PRIVATE cxx_std_20)

add_library(rf_mel_success_factory_fixture SHARED
    tests/rf_mel_success_factory_fixture.cpp
)

target_link_libraries(rf_mel_success_factory_fixture
    PRIVATE
        rfmel
        mel
        rf_fm_demod_warnings
)

target_compile_features(rf_mel_success_factory_fixture PRIVATE cxx_std_20)

add_library(rf_mel_artifact_valid_fixture SHARED
    tests/rf_mel_artifact_valid_fixture.cpp
)

target_link_libraries(rf_mel_artifact_valid_fixture
    PRIVATE
        rf_fm_demod_warnings
)

target_compile_features(rf_mel_artifact_valid_fixture PRIVATE cxx_std_20)

add_library(rf_mel_artifact_missing_exports_fixture SHARED
    tests/rf_mel_artifact_missing_exports_fixture.cpp
)

target_link_libraries(rf_mel_artifact_missing_exports_fixture
    PRIVATE
        rf_fm_demod_warnings
)

target_compile_features(rf_mel_artifact_missing_exports_fixture PRIVATE cxx_std_20)

add_test(NAME rf_mel_artifact_validator
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rf_mel_artifact_validator.py
        --validator ${CMAKE_CURRENT_SOURCE_DIR}/scripts/validate_rf_mel.py
        --valid-library $<TARGET_FILE:rf_mel_artifact_valid_fixture>
        --missing-exports-library $<TARGET_FILE:rf_mel_artifact_missing_exports_fixture>
        --work-dir ${CMAKE_CURRENT_BINARY_DIR}/rf_mel_artifact_validator
)

add_executable(fm_demod_test
    tests/test_c2.cpp
    tests/test_dsp.cpp
    tests/test_logging.cpp
    tests/test_owp_fixture.cpp
    tests/test_runtime.cpp
)

target_link_libraries(fm_demod_test
    PRIVATE
        rf_fm_demod_c2
        rf_fm_demod_dsp
        rf_fm_demod_runtime
        rf_fm_demod_logging
        Boost::headers
        Boost::system
        Boost::uuid
        GTest::gtest_main
        rf_fm_demod_warnings
)

target_compile_features(fm_demod_test PRIVATE cxx_std_20)

add_dependencies(fm_demod_test
    rf_mel_missing_symbol_fixture
    rf_mel_null_factory_fixture
    rf_mel_success_factory_fixture
)

target_compile_definitions(fm_demod_test
    PRIVATE
        RF_FM_DEMOD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        RF_MEL_MISSING_SYMBOL_LIBRARY="$<TARGET_FILE:rf_mel_missing_symbol_fixture>"
        RF_MEL_NULL_FACTORY_LIBRARY="$<TARGET_FILE:rf_mel_null_factory_fixture>"
        RF_MEL_SUCCESS_FACTORY_LIBRARY="$<TARGET_FILE:rf_mel_success_factory_fixture>"
)

include(GoogleTest)
gtest_discover_tests(fm_demod_test PROPERTIES TIMEOUT 5)

# --- Doxygen Documentation ---
find_package(Doxygen OPTIONAL_COMPONENTS dot)
if(DOXYGEN_FOUND)
    set(DOXYGEN_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/docs/api)
    doxygen_add_docs(docs
        ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}/src
        ${PROJECT_SOURCE_DIR}/README.md
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        COMMENT "Generating API documentation with Doxygen"
    )
endif()
target_sources(fm_demod_test PRIVATE tests/test_tcp_audio_sink.cpp)
