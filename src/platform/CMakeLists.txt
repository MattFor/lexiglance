add_library(lexiglance_platform STATIC Platform.cpp Capture.cpp
                                       ocr/OcrCapture.cpp ocr/Tesseract.cpp)
add_library(lexiglance::platform ALIAS lexiglance_platform)

target_include_directories(lexiglance_platform
                           PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(
    lexiglance_platform
    PUBLIC lexiglance::render
    PRIVATE lexiglance::ocr lexiglance::options ${CMAKE_DL_LIBS})

set(LEXIGLANCE_HAVE_ATSPI
    OFF
    CACHE INTERNAL "")

if(LEXIGLANCE_PLATFORM STREQUAL "x11")
    pkg_check_modules(
        X11DEPS
        REQUIRED
        IMPORTED_TARGET
        x11
        xi
        xfixes
        xext
        xrandr
        cairo-xlib)

    target_sources(
        lexiglance_platform PRIVATE linux/Session.cpp linux/X11Backend.cpp
                                    linux/X11Screen.cpp)
    target_link_libraries(lexiglance_platform PRIVATE PkgConfig::X11DEPS)
    target_compile_definitions(lexiglance_platform
                               PRIVATE LEXIGLANCE_PLATFORM_X11=1)

    if(LEXIGLANCE_WITH_ATSPI)
        pkg_check_modules(ATSPI IMPORTED_TARGET atspi-2 gio-2.0)
        if(ATSPI_FOUND)
            target_sources(lexiglance_platform PRIVATE linux/AtspiCapture.cpp)
            target_link_libraries(lexiglance_platform PRIVATE PkgConfig::ATSPI)
            target_compile_definitions(lexiglance_platform
                                       PRIVATE LEXIGLANCE_HAVE_ATSPI=1)
            set(LEXIGLANCE_HAVE_ATSPI
                ON
                CACHE INTERNAL "")
        else()
            message(
                WARNING
                    "AT-SPI not found: text under the cursor cannot be read, only selections"
            )
        endif()
    endif()

    # GNOME on Wayland: the trigger and the screen through the desktop portal.
    # libpipewire is loaded at run time, never linked: its headers only.
    pkg_check_modules(PORTAL IMPORTED_TARGET gio-unix-2.0)
    if(PORTAL_FOUND)
        target_sources(lexiglance_platform PRIVATE linux/portal/Portal.cpp)
        target_link_libraries(lexiglance_platform PRIVATE PkgConfig::PORTAL
                                                          ${CMAKE_DL_LIBS})
        target_compile_definitions(lexiglance_platform
                                   PRIVATE LEXIGLANCE_HAVE_PORTAL=1)
        pkg_check_modules(PIPEWIRE libpipewire-0.3)
        if(PIPEWIRE_FOUND)
            target_sources(lexiglance_platform
                           PRIVATE linux/portal/PipeWireStream.cpp)
            target_include_directories(lexiglance_platform SYSTEM
                                       PRIVATE ${PIPEWIRE_INCLUDE_DIRS})
            target_compile_definitions(lexiglance_platform
                                       PRIVATE LEXIGLANCE_HAVE_PIPEWIRE=1)
        else()
            message(
                STATUS
                    "libpipewire-0.3 headers not found: no screen cast on GNOME Wayland"
            )
        endif()
    else()
        message(
            STATUS
                "gio-unix-2.0 not found: no desktop portal, GNOME Wayland sees X11 windows only"
        )
    endif()

    # The native Wayland backend (Hyprland). Without it Wayland desktops get the
    # X11 backend through XWayland, as before.
    if(LEXIGLANCE_WITH_WAYLAND)
        pkg_check_modules(WAYLAND IMPORTED_TARGET wayland-client)
        find_program(WAYLAND_SCANNER wayland-scanner)
        if(WAYLAND_FOUND AND WAYLAND_SCANNER)
            enable_language(C)
            # Generated at configure time, so that clang-tidy finds the headers
            # without a build.
            set(protocol_dir ${PROJECT_BINARY_DIR}/wayland-protocols)
            set(protocol_sources)
            file(MAKE_DIRECTORY ${protocol_dir}/new)
            foreach(
                protocol
                hyprland-global-shortcuts-v1
                wlr-layer-shell-unstable-v1
                xdg-shell
                viewporter
                wlr-screencopy-unstable-v1
                wlr-data-control-unstable-v1)
                set(xml
                    ${PROJECT_SOURCE_DIR}/third_party/wayland-protocols/${protocol}.xml
                )
                set_property(
                    DIRECTORY
                    APPEND
                    PROPERTY CMAKE_CONFIGURE_DEPENDS ${xml})
                execute_process(
                    COMMAND ${WAYLAND_SCANNER} client-header ${xml}
                            ${protocol_dir}/new/${protocol}-client-protocol.h
                            COMMAND_ERROR_IS_FATAL ANY)
                execute_process(
                    COMMAND ${WAYLAND_SCANNER} private-code ${xml}
                            ${protocol_dir}/new/${protocol}-protocol.c
                            COMMAND_ERROR_IS_FATAL ANY)
                # C++ cannot take an argument named "namespace" (layer shell).
                file(READ ${protocol_dir}/new/${protocol}-client-protocol.h
                     header)
                string(REPLACE "namespace" "name_space" header "${header}")
                file(WRITE ${protocol_dir}/new/${protocol}-client-protocol.h
                     "${header}")
                foreach(generated ${protocol}-client-protocol.h
                                  ${protocol}-protocol.c)
                    file(COPY_FILE ${protocol_dir}/new/${generated}
                         ${protocol_dir}/${generated} ONLY_IF_DIFFERENT)
                endforeach()
                list(APPEND protocol_sources
                     ${protocol_dir}/${protocol}-protocol.c)
            endforeach()
            add_library(lexiglance_wayland_protocols STATIC ${protocol_sources})
            target_include_directories(lexiglance_wayland_protocols SYSTEM
                                       PUBLIC ${protocol_dir})
            # Plain C: the C compiler's LTO objects do not link with another version's g++ (-DCMAKE_CXX_COMPILER=g++-14).
            set_target_properties(
                lexiglance_wayland_protocols
                PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF
                           INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
                           INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF)
            target_link_libraries(lexiglance_wayland_protocols
                                  PUBLIC PkgConfig::WAYLAND)

            target_sources(
                lexiglance_platform
                PRIVATE linux/wayland/HyprlandIpc.cpp
                        linux/wayland/WaylandBackend.cpp
                        linux/wayland/WlrScreen.cpp)
            target_link_libraries(lexiglance_platform
                                  PRIVATE lexiglance_wayland_protocols)
            target_compile_definitions(lexiglance_platform
                                       PRIVATE LEXIGLANCE_HAVE_WAYLAND=1)
        else()
            message(
                STATUS
                    "wayland-client or wayland-scanner not found: Wayland desktops use X11 through XWayland"
            )
        endif()
    endif()
elseif(LEXIGLANCE_PLATFORM STREQUAL "windows")
    # Raw Input, layered windows, UI Automation and GDI screen reads; all part
    # of Windows itself.
    target_sources(
        lexiglance_platform
        PRIVATE windows/WindowsBackend.cpp windows/UiaCapture.cpp
                windows/GdiScreen.cpp)
    target_link_libraries(
        lexiglance_platform
        PRIVATE user32
                gdi32
                ole32
                oleaut32
                uuid
                dwmapi
                shcore)
    target_compile_definitions(lexiglance_platform
                               PRIVATE LEXIGLANCE_PLATFORM_WINDOWS=1)
elseif(LEXIGLANCE_PLATFORM STREQUAL "macos")
    # A listen-only event tap, AppKit panels, the accessibility API and
    # CoreGraphics screen reads; all part of macOS itself.
    enable_language(OBJCXX)
    target_sources(lexiglance_platform PRIVATE macos/MacBackend.mm
                                               macos/AxCapture.mm macos/CgScreen.mm)
    # C++26 rejects the enum arithmetic of QuickDraw's deprecated ColorSync
    # header, which AppKit pulls in and nothing uses: its guard skips it.
    set_source_files_properties(
        macos/MacBackend.mm macos/AxCapture.mm macos/CgScreen.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc" COMPILE_DEFINITIONS
                                                "__COLORSYNCDEPRECATED__")
    target_link_libraries(
        lexiglance_platform
        PRIVATE "-framework AppKit"
                "-framework ApplicationServices"
                "-framework CoreGraphics"
                "-framework CoreFoundation"
                "-framework IOKit"
                "-framework QuartzCore")
    target_compile_definitions(lexiglance_platform
                               PRIVATE LEXIGLANCE_PLATFORM_MACOS=1)
endif()
