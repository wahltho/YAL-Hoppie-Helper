cmake_minimum_required(VERSION 3.15)
project(YAL_hoppiehelper)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(XPLANE_SDK_PATH "" CACHE PATH "Path to X-Plane SDK root")
option(YAL_BUILD_PLUGIN "Build the X-Plane plugin" ON)
option(YAL_BUILD_TESTS "Build offline tests" OFF)
option(YAL_TEST_RUNTIME_WITH_SDK "Test the actual plugin through SDK mocks" OFF)
option(YAL_TEST_STOCK_CONSUMER "Qualify the pinned external upstream Lua consumer" OFF)
set(YAL_STOCK_LUA_PATH "" CACHE FILEPATH "Authorized original .35 B738.a_fms.lua fixture")
if ((YAL_BUILD_PLUGIN OR YAL_TEST_RUNTIME_WITH_SDK) AND
    (NOT XPLANE_SDK_PATH OR NOT EXISTS "${XPLANE_SDK_PATH}/CHeaders/XPLM/XPLMPlugin.h"))
    message(FATAL_ERROR "Set XPLANE_SDK_PATH to the X-Plane SDK root (contains CHeaders).")
endif()

set(IS_WINDOWS_BUILD OFF)
if (WIN32 OR MINGW OR (CMAKE_SYSTEM_NAME STREQUAL "Windows") OR (CMAKE_C_COMPILER MATCHES "mingw"))
    set(IS_WINDOWS_BUILD ON)
endif()

option(YAL_USE_CURL "Use libcurl for HTTP (non-Windows)" ON)
if (IS_WINDOWS_BUILD)
    set(YAL_USE_CURL OFF)
endif()

if (YAL_USE_CURL)
    find_package(CURL REQUIRED)
endif()
find_package(Threads REQUIRED)

if (YAL_BUILD_PLUGIN)
add_library(HoppieHelper MODULE src/YAL_hoppiehelper.cpp src/HoppieConfig.cpp
    src/HoppieHttp.cpp src/SiWeather.cpp)
target_link_libraries(HoppieHelper PRIVATE Threads::Threads)

target_include_directories(HoppieHelper PRIVATE
    "${XPLANE_SDK_PATH}/CHeaders"
    "${XPLANE_SDK_PATH}/CHeaders/XPLM"
    "${XPLANE_SDK_PATH}/CHeaders/Widgets"
)

if(APPLE)
    target_compile_definitions(HoppieHelper PRIVATE APL=1 IBM=0 LIN=0)
    target_link_options(HoppieHelper PRIVATE "-F${XPLANE_SDK_PATH}/Libraries/Mac")
    target_link_libraries(HoppieHelper PRIVATE "-framework XPLM" "-framework XPWidgets")
elseif(IS_WINDOWS_BUILD)
    target_compile_definitions(HoppieHelper PRIVATE APL=0 IBM=1 LIN=0)
    target_link_libraries(HoppieHelper PRIVATE
        "${XPLANE_SDK_PATH}/Libraries/Win/XPLM_64.lib"
        "${XPLANE_SDK_PATH}/Libraries/Win/XPWidgets_64.lib"
        ws2_32
        winhttp
        advapi32
    )
    if(MINGW OR (CMAKE_C_COMPILER MATCHES "mingw"))
        target_compile_options(HoppieHelper PRIVATE "-mthreads")
        target_link_libraries(HoppieHelper PRIVATE winpthread)
        target_link_options(HoppieHelper PRIVATE "-mthreads" "-static" "-static-libgcc" "-static-libstdc++")
    endif()
else()
    target_compile_definitions(HoppieHelper PRIVATE APL=0 IBM=0 LIN=1)
    # X-Plane resolves SDK symbols at runtime; Linux has no SDK link libraries.
endif()
endif()

if (YAL_BUILD_TESTS)
    enable_testing()
    set(YAL_TEST_SCRATCH_ROOT "${CMAKE_CURRENT_BINARY_DIR}" CACHE PATH
        "Native filesystem scratch root for preference tests")
    foreach(test_name IN ITEMS hoppie_config si_weather hoppie_http)
        add_executable(test_${test_name} tests/test_${test_name}.cpp
            src/HoppieConfig.cpp src/HoppieHttp.cpp src/SiWeather.cpp)
        target_include_directories(test_${test_name} PRIVATE src)
        target_link_libraries(test_${test_name} PRIVATE Threads::Threads)
        if (IS_WINDOWS_BUILD)
            target_link_libraries(test_${test_name} PRIVATE winhttp advapi32)
        else()
            target_link_libraries(test_${test_name} PRIVATE CURL::libcurl)
        endif()
        if (test_name STREQUAL "hoppie_config")
            add_test(NAME ${test_name} COMMAND test_${test_name} "${YAL_TEST_SCRATCH_ROOT}")
        else()
            add_test(NAME ${test_name} COMMAND test_${test_name})
        endif()
    endforeach()
    if (NOT IS_WINDOWS_BUILD)
        foreach(backend IN ITEMS CURL WINHTTP)
            string(TOLOWER "${backend}" backend_lower)
            add_executable(test_http_${backend_lower}_mock tests/test_hoppie_http.cpp)
            target_compile_definitions(test_http_${backend_lower}_mock PRIVATE YAL_HTTP_TEST_${backend}=1)
            target_include_directories(test_http_${backend_lower}_mock PRIVATE ${CURL_INCLUDE_DIRS})
            target_link_libraries(test_http_${backend_lower}_mock PRIVATE Threads::Threads)
            add_test(NAME http_${backend_lower}_mock COMMAND test_http_${backend_lower}_mock)
        endforeach()
    endif()
    if (YAL_TEST_RUNTIME_WITH_SDK)
        add_executable(test_hoppie_runtime tests/test_hoppie_runtime.cpp
            src/HoppieConfig.cpp src/HoppieHttp.cpp src/SiWeather.cpp)
        target_include_directories(test_hoppie_runtime PRIVATE src "${XPLANE_SDK_PATH}/CHeaders/XPLM")
        target_compile_definitions(test_hoppie_runtime PRIVATE
            XPLM200=1 XPLM210=1 XPLM300=1 XPLM301=1 XPLM303=1 XPLM400=1)
        if (APPLE)
            target_compile_definitions(test_hoppie_runtime PRIVATE APL=1 IBM=0 LIN=0)
        elseif(IS_WINDOWS_BUILD)
            target_compile_definitions(test_hoppie_runtime PRIVATE APL=0 IBM=1 LIN=0)
        else()
            target_compile_definitions(test_hoppie_runtime PRIVATE APL=0 IBM=0 LIN=1)
        endif()
        target_link_libraries(test_hoppie_runtime PRIVATE Threads::Threads)
        if (IS_WINDOWS_BUILD)
            target_link_libraries(test_hoppie_runtime PRIVATE winhttp advapi32)
        else()
            target_link_libraries(test_hoppie_runtime PRIVATE CURL::libcurl)
        endif()
        add_test(NAME hoppie_runtime COMMAND test_hoppie_runtime)
    endif()
    if (YAL_TEST_STOCK_CONSUMER)
        if (NOT EXISTS "${YAL_STOCK_LUA_PATH}")
            message(FATAL_ERROR "YAL_TEST_STOCK_CONSUMER requires the authorized original .35 Lua fixture")
        endif()
        file(SHA256 "${YAL_STOCK_LUA_PATH}" stock_lua_sha256)
        if (NOT stock_lua_sha256 STREQUAL "ff313b0e88c62845ad1c4a2b1f4bd599f57d8799e8d6707bfc10a3369fd63a8e")
            message(FATAL_ERROR "Original .35 Lua fixture hash mismatch")
        endif()
        find_program(YAL_LUA_EXECUTABLE NAMES lua lua5.4)
        if (NOT YAL_LUA_EXECUTABLE)
            message(FATAL_ERROR "Stock consumer tests require Lua 5.3 or newer")
        endif()
        add_executable(weather_fixture_dump tests/weather_fixture_dump.cpp src/SiWeather.cpp)
        target_include_directories(weather_fixture_dump PRIVATE src)
        add_test(NAME weather_consumer_fixtures COMMAND weather_fixture_dump "${CMAKE_CURRENT_BINARY_DIR}/weather-fixtures.txt")
        set_tests_properties(weather_consumer_fixtures PROPERTIES FIXTURES_SETUP weather_packets)
        add_test(NAME stock_lua_consumer COMMAND "${YAL_LUA_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stock_consumer.lua"
            "${YAL_STOCK_LUA_PATH}" "${CMAKE_CURRENT_BINARY_DIR}/weather-fixtures.txt")
        set_tests_properties(stock_lua_consumer PROPERTIES FIXTURES_REQUIRED weather_packets)
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME packaging COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/.github/scripts/test_package_hoppiehelper_release.py")
    set_tests_properties(packaging PROPERTIES ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    get_property(offline_tests DIRECTORY PROPERTY TESTS)
    set_tests_properties(${offline_tests} PROPERTIES TIMEOUT 30)
endif()

if (YAL_BUILD_PLUGIN)
target_compile_definitions(HoppieHelper PRIVATE XPLM200=1 XPLM210=1 XPLM300=1 XPLM301=1 XPLM303=1 XPLM400=1)

if (YAL_USE_CURL)
    target_link_libraries(HoppieHelper PRIVATE CURL::libcurl)
endif()

set_target_properties(HoppieHelper PROPERTIES
    PREFIX ""
    SUFFIX ".xpl"
)

if (IS_WINDOWS_BUILD)
    set_target_properties(HoppieHelper PROPERTIES OUTPUT_NAME "win")
elseif (APPLE)
    set_target_properties(HoppieHelper PROPERTIES OUTPUT_NAME "mac")
else()
    set_target_properties(HoppieHelper PROPERTIES OUTPUT_NAME "lin")
endif()
endif()
