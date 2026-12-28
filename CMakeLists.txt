cmake_minimum_required(VERSION 3.20)
project(UURemote LANGUAGES CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# Auto-detect bundled Qt 6.5.3 MSVC SDK on Windows
if(WIN32 AND NOT CMAKE_PREFIX_PATH AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/Qt/6.5.3/msvc2019_64")
    list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/Qt/6.5.3/msvc2019_64")
endif()

# ---------------- 1. Cross-platform Signaling + STUN + Relay Server ----------------
add_executable(uuremote_server
    server/src/main.cpp
)
target_include_directories(uuremote_server PRIVATE common)
if(WIN32)
    target_link_libraries(uuremote_server PRIVATE ws2_32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(uuremote_server PRIVATE Threads::Threads)
endif()

# ---------------- 2. Desktop Qt 6 Remote Client (Windows & macOS) ----------------
if(WIN32 OR APPLE)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)

    # macOS 26+ SDK removed the legacy AGL.framework; strip it from Qt6's imported targets if present.
    if(APPLE)
        foreach(_qt_tgt IN ITEMS WrapOpenGL::WrapOpenGL Qt6::Gui Qt6::OpenGL)
            if(TARGET ${_qt_tgt})
                get_target_property(_tgt_libs ${_qt_tgt} INTERFACE_LINK_LIBRARIES)
                if(_tgt_libs)
                    list(REMOVE_ITEM _tgt_libs "-framework AGL" "AGL")
                    set_target_properties(${_qt_tgt} PROPERTIES INTERFACE_LINK_LIBRARIES "${_tgt_libs}")
                endif()
            endif()
        endforeach()
    endif()

    set(CLIENT_COMMON_SRCS
        common/udp_transport.cpp
        engine/remote_host.cpp
        engine/remote_viewer.cpp
        client/signal_client.cpp
        client/video_window.cpp
        client/main_window.cpp
        client/main.cpp
    )

    if(WIN32)
        add_executable(UURemote WIN32
            ${CLIENT_COMMON_SRCS}
            engine/dxgi_capturer.cpp
            engine/mf_h264_codec.cpp
            engine/input_injector.cpp
            engine/privacy_screen_win.cpp
            windows/app.rc
        )
        target_compile_definitions(UURemote PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(UURemote PRIVATE
            Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network
            ws2_32 iphlpapi d3d11 dxgi gdi32 user32 mfplat mfuuid wmcodecdspuuid ole32
        )

        # Automated end-to-end selftest (Windows)
        add_executable(uuremote_selftest
            tests/selftest.cpp
            common/udp_transport.cpp
            engine/dxgi_capturer.cpp
            engine/mf_h264_codec.cpp
            engine/input_injector.cpp
            engine/privacy_screen_win.cpp
            engine/remote_host.cpp
            engine/remote_viewer.cpp
        )
        target_include_directories(uuremote_selftest PRIVATE common engine)
        target_compile_definitions(uuremote_selftest PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(uuremote_selftest PRIVATE
            ws2_32 iphlpapi d3d11 dxgi gdi32 user32 mfplat mfuuid wmcodecdspuuid ole32
        )
    elseif(APPLE)
        add_executable(UURemote MACOSX_BUNDLE
            ${CLIENT_COMMON_SRCS}
            engine/mac_capturer.mm
            engine/mac_h264_codec.mm
            engine/mac_input_injector.mm
            engine/privacy_screen_mac.mm
        )
        set_source_files_properties(engine/mac_capturer.mm engine/privacy_screen_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
        set_target_properties(UURemote PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/macos/Info.plist.in"
            MACOSX_BUNDLE_BUNDLE_NAME "UURemote"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.uuremote.client"
            MACOSX_BUNDLE_BUNDLE_VERSION "1.0.0"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.0"
        )
        target_link_libraries(UURemote PRIVATE
            Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network
            "-framework AppKit"
            "-framework Foundation"
            "-framework ScreenCaptureKit"
            "-framework CoreFoundation"
            "-framework CoreGraphics"
            "-framework CoreMedia"
            "-framework CoreVideo"
            "-framework VideoToolbox"
            "-framework ApplicationServices"
            "-framework Carbon"
        )
    endif()

    target_include_directories(UURemote PRIVATE common engine client)
endif()
