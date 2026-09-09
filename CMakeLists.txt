cmake_minimum_required(VERSION 3.24)
project(Yeet VERSION 0.6.0 LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Yeet requires MSVC targeting x64 Windows.")
endif()

add_executable(yeet WIN32
    src/main.cpp
    src/cli/Cli.cpp
    src/core/Process.cpp
    src/core/Config.cpp
    src/core/NginxService.cpp
    src/core/ServiceManager.cpp
    src/core/ServiceRuntime.cpp
    src/core/PhpService.cpp
    src/ui/Tray.cpp
)
target_compile_features(yeet PRIVATE cxx_std_20)
set_target_properties(yeet PROPERTIES
    CXX_EXTENSIONS OFF
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
target_compile_definitions(yeet PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00
    YEET_VERSION=L"${PROJECT_VERSION}"
)
target_compile_options(yeet PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(yeet PRIVATE user32 shell32 iphlpapi ws2_32)

include(CTest)
if(BUILD_TESTING)
    add_executable(process_tests
        tests/ProcessTests.cpp
        src/core/Process.cpp
    )
    target_include_directories(process_tests PRIVATE src/core)
    target_compile_features(process_tests PRIVATE cxx_std_20)
    set_target_properties(process_tests PROPERTIES
        CXX_EXTENSIONS OFF
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
    target_compile_definitions(process_tests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(process_tests PRIVATE /W4 /permissive- /utf-8 /EHsc)
    find_program(POWERSHELL_EXECUTABLE NAMES powershell pwsh REQUIRED)
    add_test(NAME cli_smoke COMMAND "${POWERSHELL_EXECUTABLE}"
        -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/Smoke.ps1"
        -Exe "$<TARGET_FILE:yeet>" -ExpectedVersion "${PROJECT_VERSION}" -CliOnly)
    set_tests_properties(cli_smoke PROPERTIES TIMEOUT 60)
    add_test(NAME process_lifecycle COMMAND process_tests)
    set_tests_properties(process_lifecycle PROPERTIES TIMEOUT 60)
    add_test(NAME nginx_runtime COMMAND "${POWERSHELL_EXECUTABLE}"
        -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/NginxRuntime.ps1"
        -Exe "$<TARGET_FILE:yeet>" -NginxDirectory "$<TARGET_FILE_DIR:yeet>/bin/nginx")
    set_tests_properties(nginx_runtime PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    add_test(NAME php_nginx_stack COMMAND "${POWERSHELL_EXECUTABLE}"
        -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/StackRuntime.ps1"
        -Exe "$<TARGET_FILE:yeet>")
    set_tests_properties(php_nginx_stack PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    set_tests_properties(cli_smoke nginx_runtime php_nginx_stack PROPERTIES RUN_SERIAL TRUE)
endif()
