cmake_minimum_required(VERSION 3.24)
project(Yeet VERSION 0.1.0 LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Yeet requires MSVC targeting x64 Windows.")
endif()

add_executable(yeet WIN32
    src/main.cpp
    src/cli/Cli.cpp
    src/core/ServiceManager.cpp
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
target_link_libraries(yeet PRIVATE user32 shell32)

include(CTest)
if(BUILD_TESTING)
    add_test(NAME cli_help COMMAND yeet --help)
    set_tests_properties(cli_help PROPERTIES PASS_REGULAR_EXPRESSION "Usage: yeet")
    add_test(NAME cli_version COMMAND yeet --version)
    set_tests_properties(cli_version PROPERTIES PASS_REGULAR_EXPRESSION "Yeet ${PROJECT_VERSION}")
    add_test(NAME cli_status COMMAND yeet status)
    set_tests_properties(cli_status PROPERTIES PASS_REGULAR_EXPRESSION "No services are configured")
    set_tests_properties(cli_help cli_version cli_status PROPERTIES TIMEOUT 10)
endif()
