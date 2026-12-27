set(FIXTURE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/data/fixture)
set(FIXTURE_ZIP ${CMAKE_CURRENT_BINARY_DIR}/fixture.zip)

file(
    GLOB FIXTURE_FILES
    RELATIVE ${FIXTURE_DIR}
    ${FIXTURE_DIR}/*)
add_custom_command(
    OUTPUT ${FIXTURE_ZIP}
    COMMAND ${CMAKE_COMMAND} -E tar cf ${FIXTURE_ZIP} --format=zip --
            ${FIXTURE_FILES}
    WORKING_DIRECTORY ${FIXTURE_DIR}
    DEPENDS ${FIXTURE_DIR}/index.json ${FIXTURE_DIR}/term_bank_1.json
    COMMENT "Packing the fixture dictionary")
add_custom_target(lexiglance_fixture DEPENDS ${FIXTURE_ZIP})

add_executable(
    lexiglance_tests
    Test.cpp
    TestChat.cpp
    TestAddon.cpp
    TestClassify.cpp
    TestCore.cpp
    TestDictionary.cpp
    TestGuard.cpp
    TestHealth.cpp
    TestInterface.cpp
    TestLanguage.cpp
    TestLanguageFiles.cpp
    TestLatin.cpp
    TestOcr.cpp
    TestReport.cpp
    TestRussian.cpp
    TestScripts.cpp
    TestTranslate.cpp
    TestUninstall.cpp
    TestUpdate.cpp)
add_dependencies(lexiglance_tests lexiglance_fixture)

target_compile_definitions(
    lexiglance_tests
    PRIVATE LEXIGLANCE_TEST_DATA="${FIXTURE_DIR}"
            LEXIGLANCE_TEST_ZIP="${FIXTURE_ZIP}"
            LEXIGLANCE_INTERFACE="${PROJECT_SOURCE_DIR}/data/interface")

target_link_libraries(
    lexiglance_tests PRIVATE lexiglance::core lexiglance::ocr
                             lexiglance::translate lexiglance::options)

# Run as administrator, as far as it goes without administrator rights.
if(WIN32)
    target_sources(
        lexiglance_tests
        PRIVATE TestElevation.cpp ${PROJECT_SOURCE_DIR}/apps/daemon/Elevation.cpp)
    target_include_directories(lexiglance_tests
                               PRIVATE ${PROJECT_SOURCE_DIR}/apps/daemon)
    target_link_libraries(lexiglance_tests PRIVATE ole32 oleaut32 taskschd
                                                   advapi32)
endif()

# Popup rendering and the daemon's Anki helpers, when the daemon is built.
if(LEXIGLANCE_BUILD_DAEMON)
    target_sources(
        lexiglance_tests
        PRIVATE TestRender.cpp
                TestPlacement.cpp
                TestThemes.cpp
                TestTranslationService.cpp
                TestAnki.cpp
                TestIpc.cpp
                TestStatistics.cpp
                TestConfigWatch.cpp
                TestDeveloper.cpp
                ${PROJECT_SOURCE_DIR}/apps/daemon/Anki.cpp
                ${PROJECT_SOURCE_DIR}/apps/daemon/Audio.cpp
                ${PROJECT_SOURCE_DIR}/apps/daemon/ChatModel.cpp
                ${PROJECT_SOURCE_DIR}/apps/daemon/Developer.cpp
                ${PROJECT_SOURCE_DIR}/apps/daemon/IpcServer.cpp
                ${PROJECT_SOURCE_DIR}/apps/daemon/Stats.cpp
                ${PROJECT_SOURCE_DIR}/apps/daemon/Translation.cpp)
    target_include_directories(lexiglance_tests
                               PRIVATE ${PROJECT_SOURCE_DIR}/apps/daemon)
    target_link_libraries(lexiglance_tests PRIVATE lexiglance::render
                                                   lexiglance::net)
    if(WIN32)
        # Audio plays through MCI.
        target_link_libraries(lexiglance_tests PRIVATE winmm)
    endif()
endif()

# The portal trigger's state machine and KWin's keys for X11 programs (Linux).
if(UNIX AND NOT APPLE)
    target_sources(lexiglance_tests PRIVATE TestPortalKeys.cpp TestKwinKeys.cpp)
endif()

# Where a terminal draws its characters, and what applications answer. GLib
# comes with the renderer.
if(LEXIGLANCE_HAVE_ATSPI)
    target_sources(lexiglance_tests PRIVATE TestTerminalCells.cpp
                                            TestAtspi.cpp)
    target_link_libraries(lexiglance_tests PRIVATE lexiglance::render)
endif()

add_test(NAME lexiglance_tests COMMAND lexiglance_tests)

# Parts of the settings application, off screen. Not on Windows: nothing in them
# depends on the system, and the test forges a .tgz.
if(TARGET lexiglance AND NOT WIN32)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network)
    set(GUI_DIR ${PROJECT_SOURCE_DIR}/apps/gui)
    add_executable(
        lexiglance_gui_tests
        Test.cpp
        TestGui.cpp
        ${GUI_DIR}/AppearancePage.cpp
        ${GUI_DIR}/CardOverlay.cpp
        ${GUI_DIR}/Common.cpp
        ${GUI_DIR}/DaemonClient.cpp
        ${GUI_DIR}/DictionariesPage.cpp
        ${GUI_DIR}/Downloader.cpp
        ${GUI_DIR}/Icons.cpp
        ${GUI_DIR}/InterfaceLanguage.cpp
        ${GUI_DIR}/LanguageGroup.cpp
        ${GUI_DIR}/LanguageModelGroup.cpp
        ${GUI_DIR}/LanguageOverlay.cpp
        ${GUI_DIR}/Motion.cpp
        ${GUI_DIR}/NewLanguageOverlay.cpp
        ${GUI_DIR}/OcrGroup.cpp
        ${GUI_DIR}/OcrInstall.cpp
        ${GUI_DIR}/ScanningPage.cpp
        ${GUI_DIR}/Settings.cpp
        ${GUI_DIR}/SetupWizard.cpp
        ${GUI_DIR}/Themes.cpp
        ${GUI_DIR}/TranslationInstall.cpp
        ${GUI_DIR}/UpdateGroup.cpp
        ${GUI_DIR}/VcRedist.cpp)
    target_compile_definitions(
        lexiglance_gui_tests PRIVATE LEXIGLANCE_TEST_DATA="${FIXTURE_DIR}"
                                     LEXIGLANCE_TEST_ZIP="${FIXTURE_ZIP}")
    target_include_directories(lexiglance_gui_tests PRIVATE ${GUI_DIR})
    target_link_libraries(
        lexiglance_gui_tests
        PRIVATE lexiglance::core lexiglance::ocr lexiglance::translate
                lexiglance::options Qt6::Widgets Qt6::Network)
    if(APPLE)
        target_link_libraries(lexiglance_gui_tests
                              PRIVATE objc "-framework CoreGraphics")
    else()
        find_package(Qt6 6.4 REQUIRED COMPONENTS DBus)
        target_link_libraries(lexiglance_gui_tests PRIVATE Qt6::DBus)
    endif()
    add_test(NAME lexiglance_gui_tests COMMAND lexiglance_gui_tests)
endif()

# The settings application's menu entries (Linux): found under any name, hand edits kept.
if(TARGET lexiglance
   AND UNIX
   AND NOT APPLE)
    add_test(NAME desktop_entries
             COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/desktop-entries.sh
                     $<TARGET_FILE:lexiglance>)
endif()
