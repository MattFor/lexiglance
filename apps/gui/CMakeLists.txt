find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network)
if(UNIX AND NOT APPLE)
    # The desktop's setting for less motion (Motion.cpp); part of Qt's base.
    find_package(Qt6 6.4 REQUIRED COMPONENTS DBus)
endif()

add_executable(
    lexiglance
    main.cpp
    AboutPage.cpp
    AnkiPage.cpp
    AppearancePage.cpp
    CardOverlay.cpp
    ChangesOverlay.cpp
    Common.cpp
    DaemonClient.cpp
    DesktopEntry.cpp
    DeveloperPage.cpp
    DictionariesPage.cpp
    Downloader.cpp
    HelpOverlay.cpp
    Icons.cpp
    InterfaceLanguage.cpp
    LanguageGroup.cpp
    LanguageOverlay.cpp
    LanguageModelGroup.cpp
    MainWindow.cpp
    Motion.cpp
    NewLanguageOverlay.cpp
    OcrGroup.cpp
    OcrInstall.cpp
    OverviewPage.cpp
    ReportOverlay.cpp
    RunAsAdministrator.cpp
    ScanningPage.cpp
    SearchPage.cpp
    Settings.cpp
    SetupWizard.cpp
    StatisticsCharts.cpp
    StatisticsPage.cpp
    Themes.cpp
    TranslationInstall.cpp
    TranslationPage.cpp
    UninstallOverlay.cpp
    UpdateGroup.cpp
    VcRedist.cpp
    resources.qrc)
set_target_properties(lexiglance PROPERTIES AUTORCC ON)

# lexiglance::ocr for the Visual C++ runtime check behind Health's Fix issues
# and the PaddleOCR download (VcRedist.cpp); lexiglance::translate for what a
# translation model consists of.
target_link_libraries(
    lexiglance PRIVATE lexiglance::core lexiglance::ocr lexiglance::translate
                       lexiglance::options Qt6::Widgets Qt6::Network)

install(TARGETS lexiglance RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(APPLE)
    # The Objective-C runtime, for the Dock icon's activation policy, and CoreGraphics' permission checks (Common.cpp).
    target_link_libraries(lexiglance PRIVATE objc "-framework CoreGraphics")
elseif(UNIX)
    target_link_libraries(lexiglance PRIVATE Qt6::DBus)
endif()

if(WIN32)
    # A windowed program: no console opens with it. Run as administrator starts
    # the daemon's program with Windows' prompt (ShellExecuteEx).
    set_target_properties(lexiglance PROPERTIES WIN32_EXECUTABLE ON)
    target_link_libraries(lexiglance PRIVATE shell32 advapi32)
    # Qt's plugins (the Windows platform, styles, image formats, TLS) next to
    # the installed program.
    qt_generate_deploy_app_script(
        TARGET
        lexiglance
        OUTPUT_SCRIPT
        LEXIGLANCE_QT_DEPLOY
        NO_TRANSLATIONS
        NO_COMPILER_RUNTIME
        NO_UNSUPPORTED_PLATFORM_ERROR)
    install(SCRIPT ${LEXIGLANCE_QT_DEPLOY})
endif()
