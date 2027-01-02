cmake_minimum_required(VERSION 3.24)
project(Yeet VERSION 1.1.0 LANGUAGES CXX)
enable_language(RC)
option(YEET_PACKAGE_RUNTIMES "Include local bin runtime folders in the installed package" OFF)
set(YEET_SETUP_PAYLOAD "" CACHE FILEPATH "ZIP package embedded in the Yeet setup executable")

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Yeet requires MSVC targeting x64 Windows.")
endif()

add_executable(yeet WIN32
    resources/yeet.rc
    src/main.cpp
    src/cli/Cli.cpp
    src/core/Process.cpp
    src/core/Log.cpp
    src/core/PortChecker.cpp
    src/core/FileWatcher.cpp
    src/core/ConfigManager.cpp
    src/core/Config.cpp
    src/core/ServiceRegistry.cpp
    src/core/DatabaseService.cpp
    src/core/NginxService.cpp
    src/core/ServiceManager.cpp
    src/core/ServiceRuntime.cpp
    src/core/PhpService.cpp
    src/ui/Tray.cpp
    src/ui/Dashboard.cpp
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
target_compile_options(yeet PRIVATE /W4 /permissive- /utf-8 /EHsc
    $<$<CONFIG:Release>:/O2;/GL>)
target_link_options(yeet PRIVATE $<$<CONFIG:Release>:/LTCG>)
target_link_libraries(yeet PRIVATE user32 shell32 advapi32 iphlpapi ws2_32 d2d1 dwrite dwmapi)
add_executable(yeet_hosts_helper WIN32 src/hosts_helper.cpp)
set_target_properties(yeet_hosts_helper PROPERTIES
    OUTPUT_NAME "yeet-hosts-helper"
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
target_compile_features(yeet_hosts_helper PRIVATE cxx_std_20)
target_compile_definitions(yeet_hosts_helper PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(yeet_hosts_helper PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_options(yeet_hosts_helper PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
target_link_libraries(yeet_hosts_helper PRIVATE user32 shell32)
add_executable(yeet_setup WIN32
    resources/yeet.rc
    resources/setup.rc
    src/installer/Setup.cpp
    src/core/Config.cpp
    src/core/ConfigManager.cpp
    src/core/ServiceRegistry.cpp
)
set_target_properties(yeet_setup PROPERTIES
    OUTPUT_NAME "yeet-setup"
    CXX_EXTENSIONS OFF
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
target_compile_features(yeet_setup PRIVATE cxx_std_20)
target_compile_definitions(yeet_setup PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00 YEET_VERSION=L"${PROJECT_VERSION}")
target_compile_options(yeet_setup PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(yeet_setup PRIVATE user32 shell32 advapi32 comctl32 ole32 d2d1 dwrite)
if(YEET_SETUP_PAYLOAD)
    if(NOT EXISTS "${YEET_SETUP_PAYLOAD}")
        message(FATAL_ERROR "YEET_SETUP_PAYLOAD does not exist: ${YEET_SETUP_PAYLOAD}")
    endif()
    file(TO_CMAKE_PATH "${YEET_SETUP_PAYLOAD}" YEET_SETUP_PAYLOAD_RC_PATH)
    configure_file(resources/setup_payload.rc.in "${CMAKE_CURRENT_BINARY_DIR}/setup_payload.rc" @ONLY)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/setup_payload.rc" PROPERTIES
        OBJECT_DEPENDS "${YEET_SETUP_PAYLOAD}")
    target_sources(yeet_setup PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/setup_payload.rc")
    target_compile_definitions(yeet_setup PRIVATE YEET_EMBEDDED_PAYLOAD=1)
    target_link_libraries(yeet_setup PRIVATE crypt32)
endif()
add_executable(yeet_uninstall WIN32
    resources/yeet.rc
    resources/setup.rc
    src/installer/Setup.cpp
    src/core/Config.cpp
    src/core/ConfigManager.cpp
    src/core/ServiceRegistry.cpp
)
set_target_properties(yeet_uninstall PROPERTIES
    OUTPUT_NAME "yeet-uninstall"
    CXX_EXTENSIONS OFF
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
target_compile_features(yeet_uninstall PRIVATE cxx_std_20)
target_compile_definitions(yeet_uninstall PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00 YEET_VERSION=L"${PROJECT_VERSION}" YEET_UNINSTALLER)
target_compile_options(yeet_uninstall PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(yeet_uninstall PRIVATE user32 shell32 advapi32 comctl32 ole32 d2d1 dwrite)
set(PHPMYADMIN_ARCHIVE "${CMAKE_CURRENT_SOURCE_DIR}/resources/packages/phpMyAdmin-5.2.3-all-languages.zip")
set(PHPMYADMIN_STAGE "${CMAKE_CURRENT_BINARY_DIR}/optional/phpmyadmin/5.2.3")
set(PHPMYADMIN_SOURCE "${PHPMYADMIN_STAGE}/phpMyAdmin-5.2.3-all-languages")
add_custom_command(OUTPUT "${PHPMYADMIN_SOURCE}/index.php"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${PHPMYADMIN_STAGE}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PHPMYADMIN_STAGE}"
    COMMAND "${CMAKE_COMMAND}" -E tar xf "${PHPMYADMIN_ARCHIVE}"
    WORKING_DIRECTORY "${PHPMYADMIN_STAGE}"
    DEPENDS "${PHPMYADMIN_ARCHIVE}"
    VERBATIM
)
add_custom_target(yeet_phpmyadmin_payload DEPENDS "${PHPMYADMIN_SOURCE}/index.php")
add_dependencies(yeet_setup yeet yeet_hosts_helper yeet_uninstall yeet_phpmyadmin_payload)
add_custom_command(TARGET yeet_setup POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:yeet_setup>/bin/phpmyadmin/5.2.3"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${PHPMYADMIN_SOURCE}" "$<TARGET_FILE_DIR:yeet_setup>/bin/phpmyadmin/5.2.3"
    VERBATIM
)
add_custom_command(TARGET yeet POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:yeet>/config/templates"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:yeet>/resources"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/yeet.ini" "$<TARGET_FILE_DIR:yeet>/yeet.ini"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/config/templates/site.conf.tpl"
        "$<TARGET_FILE_DIR:yeet>/config/templates/site.conf.tpl"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/nginx.conf.example"
        "$<TARGET_FILE_DIR:yeet>/resources/nginx.conf.example"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/php.ini.example"
        "$<TARGET_FILE_DIR:yeet>/resources/php.ini.example"
    VERBATIM
)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/bin")
    add_custom_command(TARGET yeet POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/bin" "$<TARGET_FILE_DIR:yeet>/bin"
        VERBATIM
    )
endif()

install(TARGETS yeet yeet_hosts_helper yeet_uninstall RUNTIME DESTINATION .)
install(FILES yeet.ini DESTINATION .)
install(FILES www/index.php DESTINATION www)
install(FILES
    resources/nginx.conf.example
    resources/php.ini.example
    DESTINATION resources
)
install(FILES config/templates/site.conf.tpl DESTINATION config/templates)
if(YEET_PACKAGE_RUNTIMES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/bin")
    install(DIRECTORY bin/ DESTINATION bin
        PATTERN "*.pdb" EXCLUDE
        PATTERN "*.lib" EXCLUDE
        PATTERN "*.exp" EXCLUDE
        PATTERN "*.ilk" EXCLUDE
    )
    install(DIRECTORY "${PHPMYADMIN_SOURCE}/" DESTINATION bin/phpmyadmin/5.2.3)
endif()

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
    add_test(NAME mysql_runtime COMMAND "${POWERSHELL_EXECUTABLE}"
        -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/MySqlRuntime.ps1"
        -Exe "$<TARGET_FILE:yeet>" -MysqlDirectory "${CMAKE_CURRENT_SOURCE_DIR}/bin/mysql")
    set_tests_properties(mysql_runtime PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    set_tests_properties(cli_smoke nginx_runtime mysql_runtime php_nginx_stack PROPERTIES RUN_SERIAL TRUE)
endif()
