# Irrigation core library.
# - Inside ESP-IDF it registers as a component (cJSON from IDF's `json` component).
# - On a PC it builds a static library and the unit tests (cJSON fetched from GitHub).

set(IRR_CORE_SRCS src/model.c src/weather.c src/engine.c src/json.c src/api.c src/flow.c src/forecast.c src/usage.c src/soil.c)

if(ESP_PLATFORM)
    idf_component_register(SRCS ${IRR_CORE_SRCS} INCLUDE_DIRS include REQUIRES json)
    # ESP32: room for zones on up to 3 zone extenders (docs/LINK.md), larger config payloads
    target_compile_definitions(${COMPONENT_LIB} PUBLIC IRR_MAX_ZONES=32 IRR_API_MAX_PAYLOAD=8192)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(irr_core C)
set(CMAKE_C_STANDARD 99)

# cJSON 1.7.18 declares cmake_minimum_required(3.0), rejected by CMake >= 4
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
include(FetchContent)
FetchContent_Declare(cjson
    GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git
    GIT_TAG v1.7.18)
set(ENABLE_CJSON_TEST OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_AND_STATIC_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ENABLE_CJSON_UNINSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(cjson)

add_library(irr_core STATIC ${IRR_CORE_SRCS})
target_include_directories(irr_core PUBLIC include ${cjson_SOURCE_DIR})
target_link_libraries(irr_core PUBLIC cjson m)
target_compile_options(irr_core PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)

enable_testing()
add_executable(test_core test/test_core.c)
target_link_libraries(test_core irr_core)
target_compile_options(test_core PRIVATE -Wall -Wextra -fsanitize=address,undefined)
target_link_options(test_core PRIVATE -fsanitize=address,undefined)
add_test(NAME core COMMAND test_core)
