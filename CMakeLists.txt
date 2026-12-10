cmake_minimum_required(VERSION 3.22)

project(MoAOrchestrator
    VERSION 1.0.0
    DESCRIPTION "Mixture-of-Agents orchestration with extractive re-ranking (input/output token arbitrage)"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(MOA_BUILD_TESTS       "Build the Qt Test suite (unit + mock-server integration)" ON)
option(MOA_DEPLOY_ON_BUILD   "Run windeployqt after every build so the .exe starts by double-click (Windows)" OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network)
qt_standard_project_setup(REQUIRES 6.5)   # AUTOMOC, policies, GNUInstallDirs

# Common warnings; /utf-8 is required on MSVC because the source code contains Cyrillic literals.
function(moa_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8 /permissive-)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Core: orchestration, network, price audit (no UI, testable)
# ---------------------------------------------------------------------------
qt_add_library(moa_core STATIC
    src/core/Prompts.h
    src/core/AppConfig.h
    src/core/AppConfig.cpp
    src/core/OrchestratorEngine.h
    src/core/OrchestratorEngine.cpp
    src/core/ModelChecker.h
    src/core/ModelChecker.cpp
)
target_include_directories(moa_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/core)
target_link_libraries(moa_core PUBLIC Qt6::Core Qt6::Network)
moa_set_warnings(moa_core)

# ---------------------------------------------------------------------------
# UI (Qt Widgets) - display only; a separate library so it can be tested
# ---------------------------------------------------------------------------
qt_add_library(moa_ui STATIC
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/ui/CollapsibleSection.h
    src/ui/CollapsibleSection.cpp
    src/ui/PortraitButton.h
    src/ui/PortraitButton.cpp
    src/ui/BackgroundWidget.h
    src/ui/BackgroundWidget.cpp
    src/ui/Avatar.h
    src/ui/Avatar.cpp
    src/ui/ChatArchive.h
    src/ui/ChatArchive.cpp
    src/ui/GripSplitter.h
    src/ui/GripSplitter.cpp
    src/ui/QueryEdit.h
    src/ui/QueryEdit.cpp
)
target_include_directories(moa_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/ui)
target_link_libraries(moa_ui PUBLIC moa_core Qt6::Gui Qt6::Widgets)
moa_set_warnings(moa_ui)
# Portraits on the "Нов разговор" (Weizenbaum), "Покажи източниците" (Marin Drinov) and "Копирай"
# (Sofroniy Vrachanski) buttons: :/icons/*.png
qt_add_resources(moa_ui "moa_ui_icons"
    PREFIX "/icons"
    BASE "src/ui/icons"
    FILES
        src/ui/icons/weizenbaum.png
        src/ui/icons/drinov.png
        src/ui/icons/sofroniy.png
)

# ---------------------------------------------------------------------------
# Desktop application
# ---------------------------------------------------------------------------
qt_add_executable(MoAOrchestrator WIN32 MACOSX_BUNDLE
    src/main.cpp
)
target_link_libraries(MoAOrchestrator PRIVATE moa_ui)
moa_set_warnings(MoAOrchestrator)

# Built-in configs: :/config/models_config.json (default, OpenRouter) and :/config/examples/*.json,
# the templates behind the "Provider" menu. Each one is copied into a writable folder the first time
# it is used (see AppConfig::configDirectory / AppConfig::providerPresets).
set(MOA_CONFIG_RESOURCES
    config/models_config.json
    config/examples/concentrate.json
    config/examples/google_ai_studio.json
)
qt_add_resources(MoAOrchestrator "moa_default_config"
    PREFIX "/config"
    BASE "config"
    FILES ${MOA_CONFIG_RESOURCES}
)

if(WIN32 AND MOA_DEPLOY_ON_BUILD)
    find_program(MOA_WINDEPLOYQT windeployqt HINTS "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}")
    if(MOA_WINDEPLOYQT)
        add_custom_command(TARGET MoAOrchestrator POST_BUILD
            COMMAND "${MOA_WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw
                    "$<TARGET_FILE:MoAOrchestrator>"
            COMMENT "windeployqt: copying Qt DLLs next to MoAOrchestrator.exe"
            VERBATIM)
    else()
        message(WARNING "windeployqt not found - MOA_DEPLOY_ON_BUILD is ignored")
    endif()
endif()

# cmake --install build --prefix dist  ->  self-contained folder with the Qt DLLs
install(TARGETS MoAOrchestrator
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
set(moa_deploy_tool_options "")
if(WIN32 AND Qt6_VERSION VERSION_GREATER_EQUAL 6.7)
    # A Widgets app does not need software OpenGL (~20 MB) or the D3D shader compiler
    set(moa_deploy_tool_options DEPLOY_TOOL_OPTIONS --no-opengl-sw --no-system-d3d-compiler)
endif()
qt_generate_deploy_app_script(
    TARGET MoAOrchestrator
    OUTPUT_SCRIPT moa_deploy_script
    ${moa_deploy_tool_options}
    NO_UNSUPPORTED_PLATFORM_ERROR)
install(SCRIPT ${moa_deploy_script})

# ---------------------------------------------------------------------------
# Tests (Qt Test + local mock OpenAI-compatible server)
# ---------------------------------------------------------------------------
if(MOA_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    enable_testing()

    # Local HTTP server that imitates /chat/completions
    qt_add_library(moa_testsupport STATIC
        tests/MockLlmServer.h
        tests/MockLlmServer.cpp
    )
    target_include_directories(moa_testsupport PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_link_libraries(moa_testsupport PUBLIC Qt6::Core Qt6::Network)
    moa_set_warnings(moa_testsupport)

    # tst_moa:     core (text, Judge, cost, config, ModelChecker, engine)
    # tst_ui:      the whole window against the mock server (headless, offscreen)
    # tst_widgets: unit tests of the UI parts one by one (Avatar, ChatArchive, BackgroundWidget,
    #              PortraitButton, CollapsibleSection, GripSplitter, QueryEdit) - no MainWindow, no network
    qt_add_executable(tst_moa tests/tst_moa.cpp)
    target_link_libraries(tst_moa PRIVATE moa_core moa_testsupport Qt6::Test)

    qt_add_executable(tst_ui tests/tst_ui.cpp)
    target_link_libraries(tst_ui PRIVATE moa_ui moa_testsupport Qt6::Test)

    qt_add_executable(tst_widgets tests/tst_widgets.cpp)
    target_link_libraries(tst_widgets PRIVATE moa_ui Qt6::Test)

    foreach(test_target IN ITEMS tst_moa tst_ui tst_widgets)
        moa_set_warnings(${test_target})
        qt_add_resources(${test_target} "${test_target}_config"
            PREFIX "/config"
            BASE "config"
            FILES ${MOA_CONFIG_RESOURCES}
        )
        add_test(NAME ${test_target} COMMAND ${test_target})
        if(WIN32)
            # Qt DLLs (and MinGW runtime) live next to Qt6Core.dll
            set_tests_properties(${test_target} PROPERTIES
                ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
        endif()
    endforeach()
    if(NOT WIN32)
        # No display on CI (Linux/macOS); on Windows the window uses WA_DontShowOnScreen
        set_tests_properties(tst_ui tst_widgets PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()
