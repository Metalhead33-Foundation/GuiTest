add_library(Sepha SHARED
    SphInputScript.cpp
    SphWindowFactory.cpp
    Platform/SphNullWindow.cpp
    Platform/SphPlatformServices.cpp
    Platform/SphPlatformServicesFactory.cpp
    Platform/SphAndroidPlatformServices.cpp
    Access/SphAtSpi.cpp
    Access/SphAtSpiDbus.cpp
    Platform/SphClipboard.cpp
    Platform/SphGamepad.cpp
    Platform/SphPlatformAdapters.cpp
)
add_library(MhLib::Sepha ALIAS Sepha)
mh_configure_shared_lib(Sepha MH_SEPHA_EXPORT)

target_link_libraries(Sepha
    PUBLIC MhLib::Kaldi MhLib::Euphemy MhLib::Elvavena
)

set(_sepha_has_x11 OFF)
set(_sepha_has_xcb OFF)

if(UNIX AND NOT APPLE AND NOT ANDROID AND PkgConfig_FOUND)
    pkg_check_modules(SEPHA_XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
    if(SEPHA_XKBCOMMON_FOUND)
        target_link_libraries(Sepha PRIVATE PkgConfig::SEPHA_XKBCOMMON)
        target_compile_definitions(Sepha PRIVATE MH_SEPHA_HAS_XKBCOMMON)
    endif()

    pkg_check_modules(SEPHA_XCB QUIET IMPORTED_TARGET xcb xcb-keysyms)
    if(SEPHA_XCB_FOUND)
        set(_sepha_has_xcb ON)
        target_link_libraries(Sepha PRIVATE PkgConfig::SEPHA_XCB)
        target_compile_definitions(Sepha PRIVATE MH_SEPHA_HAS_XCB)
        target_sources(Sepha PRIVATE
            Platform/SphXcbWindow.cpp
            Platform/SphXcbClipboard.cpp
            Platform/SphXcbXim.cpp
        )
    endif()

    foreach(_pair
        "xcb-randr:MH_SEPHA_HAS_XCB_RANDR"
        "xcb-xinput:MH_SEPHA_HAS_XCB_XINPUT"
        "xi:MH_SEPHA_HAS_XI2"
        "xcursor:MH_SEPHA_HAS_XCURSOR"
        "xcb-cursor:MH_SEPHA_HAS_XCB_CURSOR"
        "xcb-render:MH_SEPHA_HAS_XCB_RENDER"
        "xcb-xkb:MH_SEPHA_HAS_XCB_XKB"
        "xscrnsaver:MH_SEPHA_HAS_XSS"
        "xrandr:MH_SEPHA_HAS_XRANDR"
        "xcb-imdkit:MH_SEPHA_HAS_IMDKIT"
        "dbus-1:MH_SEPHA_HAS_DBUS"
    )
        string(REPLACE ":" ";" _parts "${_pair}")
        list(GET _parts 0 _pkg)
        list(GET _parts 1 _def)
        string(MAKE_C_IDENTIFIER "SEPHA_OPT_${_pkg}" _prefix)
        pkg_check_modules(${_prefix} QUIET IMPORTED_TARGET ${_pkg})
        if(${_prefix}_FOUND)
            target_link_libraries(Sepha PRIVATE PkgConfig::${_prefix})
            target_compile_definitions(Sepha PRIVATE ${_def})
        endif()
    endforeach()

    pkg_check_modules(SEPHA_X11 QUIET IMPORTED_TARGET x11)
    if(SEPHA_X11_FOUND)
        set(_sepha_has_x11 ON)
        target_link_libraries(Sepha PRIVATE PkgConfig::SEPHA_X11)
        target_compile_definitions(Sepha PRIVATE MH_SEPHA_HAS_X11)
        target_sources(Sepha PRIVATE
            Platform/SphX11Window.cpp
            Platform/SphX11Clipboard.cpp
        )
    endif()

    target_sources(Sepha PRIVATE Platform/SphLinuxPlatformServices.cpp)

    pkg_check_modules(SEPHA_WAYLAND QUIET IMPORTED_TARGET wayland-client wayland-egl xkbcommon wayland-protocols)
    if(SEPHA_WAYLAND_FOUND AND MHLIB_WAYLAND_SCANNER)
        pkg_get_variable(_wl_protocols_dir wayland-protocols pkgdatadir)
        target_link_libraries(Sepha PRIVATE PkgConfig::SEPHA_WAYLAND)
        target_compile_definitions(Sepha PRIVATE MH_SEPHA_HAS_WAYLAND)
        target_sources(Sepha PRIVATE Platform/SphWaylandWindow.cpp)
        target_include_directories(Sepha PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

        function(_sepha_add_wl_protocol xml_path define_name)
            if(NOT EXISTS "${xml_path}")
                return()
            endif()
            get_filename_component(_base "${xml_path}" NAME_WE)
            set(_hdr "${CMAKE_CURRENT_BINARY_DIR}/${_base}-client-protocol.h")
            set(_src "${CMAKE_CURRENT_BINARY_DIR}/${_base}-protocol.c")
            add_custom_command(
                OUTPUT "${_hdr}"
                COMMAND "${MHLIB_WAYLAND_SCANNER}" client-header "${xml_path}" "${_hdr}"
                DEPENDS "${xml_path}"
                VERBATIM
            )
            add_custom_command(
                OUTPUT "${_src}"
                COMMAND "${MHLIB_WAYLAND_SCANNER}" private-code "${xml_path}" "${_src}"
                DEPENDS "${xml_path}"
                VERBATIM
            )
            target_sources(Sepha PRIVATE "${_src}" "${_hdr}")
            if(define_name)
                target_compile_definitions(Sepha PRIVATE ${define_name})
            endif()
        endfunction()

        _sepha_add_wl_protocol("${_wl_protocols_dir}/stable/xdg-shell/xdg-shell.xml" "")
        _sepha_add_wl_protocol("${_wl_protocols_dir}/staging/fractional-scale/fractional-scale-v1.xml" "MH_SEPHA_HAS_FRACTIONAL_SCALE")
        _sepha_add_wl_protocol("${_wl_protocols_dir}/unstable/text-input/text-input-unstable-v3.xml" "MH_SEPHA_HAS_TEXT_INPUT")
    endif()
elseif(WIN32)
    target_compile_definitions(Sepha PRIVATE MH_SEPHA_HAS_WIN32)
    target_sources(Sepha PRIVATE
        Platform/SphWin32Window.cpp
        Platform/SphWin32Clipboard.cpp
        Platform/SphWin32Drag.cpp
        Platform/SphWin32PlatformServices.cpp
    )
    target_link_libraries(Sepha PRIVATE imm32 shell32 ole32 uuid comdlg32)
elseif(APPLE)
    enable_language(OBJCXX)
    target_compile_definitions(Sepha PRIVATE MH_SEPHA_HAS_COCOA)
    target_sources(Sepha PRIVATE
        Platform/SphCocoaWindow.mm
        Platform/SphCocoaClipboard.mm
        Platform/SphCocoaPlatformServices.mm
    )
    target_link_libraries(Sepha PRIVATE "-framework Cocoa")
elseif(ANDROID)
    target_compile_definitions(Sepha PRIVATE MH_SEPHA_HAS_ANDROID)
    target_sources(Sepha PRIVATE
        Platform/SphAndroidWindow.cpp
        Platform/SphAndroidClipboard.cpp
    )
    target_link_libraries(Sepha PRIVATE android)
endif()

set(MHLIB_SEPHA_HAS_X11 ${_sepha_has_x11} CACHE INTERNAL "Whether Sepha built X11 backend")
set(MHLIB_SEPHA_HAS_XCB ${_sepha_has_xcb} CACHE INTERNAL "Whether Sepha built XCB backend")

mh_install_library(Sepha)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Sepha)
