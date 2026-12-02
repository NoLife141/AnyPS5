cmake_minimum_required(VERSION 3.28)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" launcher_version)
string(STRIP "${launcher_version}" launcher_version)
if(NOT launcher_version MATCHES "^[0-9]+[.][0-9]+[.][0-9]+$")
    message(FATAL_ERROR "VERSION must contain exactly three numeric components, for example 0.1.0.")
endif()
project(AnyKytyLauncher VERSION "${launcher_version}" LANGUAGES C CXX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

set(ANYKYTY_UPDATE_VERSION_URL "https://raw.githubusercontent.com/simnJS/AnyPS5/launcher/VERSION"
    CACHE STRING "HTTPS URL of the launcher VERSION file")
if(NOT ANYKYTY_UPDATE_VERSION_URL STREQUAL "" AND
   NOT ANYKYTY_UPDATE_VERSION_URL MATCHES "^https://[A-Za-z0-9][A-Za-z0-9.-]*(:[0-9]+)?(/[A-Za-z0-9._~%/+@-]*)?$")
    message(FATAL_ERROR "ANYKYTY_UPDATE_VERSION_URL must be empty or a literal HTTPS URL without credentials, a query or a fragment.")
endif()
configure_file(cmake/launcher_version.hpp.in generated/launcher_version.hpp @ONLY)

include(GNUInstallDirs)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Match the Windows Qt kit's static C and C++ runtime.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network OPTIONAL_COMPONENTS Svg)
if(WIN32)
    get_target_property(qt_core_type Qt6::Core TYPE)
    if(NOT qt_core_type STREQUAL "STATIC_LIBRARY")
        message(FATAL_ERROR "Use a static Qt 6 Windows kit built with -static -static-runtime.")
    endif()
endif()

add_executable(anykyty-launcher WIN32
    native/main.cpp
    native/window.cpp
    native/window_chrome.cpp
    native/jobs.cpp
    native/precook.cpp
    native/runstate.cpp
    native/follow.cpp
    native/steps_view.cpp
    native/shader_summary.cpp
    native/version_check.cpp
    native/dialogs.cpp
    native/core.cpp
    native/ipc.cpp
    native/resources.qrc
)
target_include_directories(anykyty-launcher PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(anykyty-launcher PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network)

add_executable(anykyty-agent native/agent.cpp native/ipc.cpp native/precook.cpp native/runstate.cpp native/core.cpp)
target_include_directories(anykyty-agent PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(anykyty-agent PRIVATE Qt6::Core Qt6::Network)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(precook_test tests/precook_test.cpp native/precook.cpp native/shader_summary.cpp native/runstate.cpp native/follow.cpp native/core.cpp)
    add_dependencies(precook_test anykyty-agent)
    target_include_directories(precook_test PRIVATE native "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(precook_test PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME precook_test COMMAND precook_test)
    add_executable(summary_test tests/summary_test.cpp native/shader_summary.cpp native/runstate.cpp)
    target_include_directories(summary_test PRIVATE native)
    target_link_libraries(summary_test PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME summary_test COMMAND summary_test)
    add_executable(steps_view_test tests/steps_view_test.cpp native/steps_view.cpp native/shader_summary.cpp native/runstate.cpp native/precook.cpp native/core.cpp native/resources.qrc)
    target_include_directories(steps_view_test PRIVATE native "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(steps_view_test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
    add_test(NAME steps_view_test COMMAND steps_view_test)
    set_tests_properties(steps_view_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(window_chrome_test tests/window_chrome_test.cpp native/window_chrome.cpp)
    target_include_directories(window_chrome_test PRIVATE native)
    target_link_libraries(window_chrome_test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
    add_test(NAME window_chrome_test COMMAND window_chrome_test)
    set_tests_properties(window_chrome_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(live_profiler_test tests/live_profiler_test.cpp native/core.cpp native/precook.cpp native/shader_summary.cpp native/runstate.cpp)
    target_include_directories(live_profiler_test PRIVATE native "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(live_profiler_test PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME live_profiler_test COMMAND live_profiler_test)
    set_tests_properties(precook_test PROPERTIES
        ENVIRONMENT "PRECOOK_FAKE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_tool.py;PRECOOK_AGENT=$<TARGET_FILE:anykyty-agent>"
        TIMEOUT 300)
endif()

if(MSVC)
    target_compile_options(anykyty-launcher PRIVATE /utf-8)
    target_compile_options(anykyty-agent PRIVATE /utf-8)
endif()

if(WIN32)
    set(launcher_plugins Qt6::QWindowsIntegrationPlugin Qt6::QICOPlugin Qt6::QJpegPlugin)
    foreach(plugin QGifPlugin QSvgPlugin QSvgIconPlugin QSchannelBackendPlugin)
        if(TARGET Qt6::${plugin})
            list(APPEND launcher_plugins Qt6::${plugin})
        endif()
    endforeach()
    qt_import_plugins(anykyty-launcher NO_DEFAULT INCLUDE ${launcher_plugins})
    enable_language(RC)
    configure_file(cmake/anykyty-icon.rc.in anykyty-icon.rc @ONLY)
    target_sources(anykyty-launcher PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/anykyty-icon.rc")
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/anykyty-icon.rc" PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/native/assets/anyps5-mark.ico"
    )
    include(cmake/WindowsArchive.cmake)
    set(app_bin ".")
    set(app_data ".")
    set(qt_linkage_notice "Qt and its plugins are linked statically on Windows.")
else()
    set(app_bin "${CMAKE_INSTALL_BINDIR}")
    set(app_data "${CMAKE_INSTALL_DATADIR}/anykyty-launcher")
    set(qt_linkage_notice "Qt and its plugins are supplied by the system packages on Linux.")
endif()

install(TARGETS anykyty-launcher anykyty-agent RUNTIME DESTINATION "${app_bin}")
install(FILES native/assets/OFL-IBM-Plex-Sans.txt native/assets/OFL-IBM-Plex-Mono.txt
    DESTINATION "${app_data}/licenses"
)
configure_file(cmake/ThirdPartyNotices.txt.in ThirdPartyNotices.txt @ONLY)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/ThirdPartyNotices.txt"
    cmake/licenses/Qt-LGPL-3.0-only.txt
    cmake/licenses/Qt-GPL-3.0-only.txt
    native/assets/GPL-2.0-AnyPS5.txt
    DESTINATION "${app_data}/licenses"
)

if(WIN32)
    install(FILES "${zstd_SOURCE_DIR}/LICENSE" DESTINATION "${app_data}/licenses" RENAME Zstandard-LICENSE)
    set(CPACK_GENERATOR ZIP)
else()
    install(FILES cmake/anykyty-launcher.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    install(FILES native/assets/anyps5-mark-48.png
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/48x48/apps"
        RENAME anykyty-launcher.png
    )
    install(FILES native/assets/anyps5-mark-256.png
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps"
        RENAME anykyty-launcher.png
    )
    set(CPACK_GENERATOR TGZ)
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "AnyKyty Launcher contributors")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "qt6-qpa-plugins, git")
endif()
set(CPACK_PACKAGE_NAME "anykyty-launcher")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native AnyKyty launcher and shader preparation dashboard")
include(CPack)
