cmake_minimum_required(VERSION 3.20)
project(OpenRemote LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 23)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(MSVC)
    add_compile_options(/utf-8)
endif()

set(OPENREMOTE_BUILD_NUMBER "0" CACHE STRING "Monotonic build number for in-app update checks")
set(OPENREMOTE_GIT_COMMIT "local" CACHE STRING "Short git commit hash")

if(OPENREMOTE_BUILD_NUMBER STREQUAL "0" OR OPENREMOTE_BUILD_NUMBER STREQUAL "")
    execute_process(
        COMMAND git rev-list --count HEAD
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        OUTPUT_VARIABLE _GIT_BUILD_NUM
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(_GIT_BUILD_NUM MATCHES "^[0-9]+$")
        set(OPENREMOTE_BUILD_NUMBER "${_GIT_BUILD_NUM}")
    endif()
endif()

if(OPENREMOTE_GIT_COMMIT STREQUAL "local" OR OPENREMOTE_GIT_COMMIT STREQUAL "")
    execute_process(
        COMMAND git rev-parse --short=7 HEAD
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        OUTPUT_VARIABLE _GIT_SHORT_SHA
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(_GIT_SHORT_SHA)
        set(OPENREMOTE_GIT_COMMIT "${_GIT_SHORT_SHA}")
    endif()
endif()

add_compile_definitions(
    OPENREMOTE_BUILD_NUMBER=${OPENREMOTE_BUILD_NUMBER}
    OPENREMOTE_GIT_COMMIT="${OPENREMOTE_GIT_COMMIT}"
)

# Auto-detect the Qt in third_party on Windows
if(WIN32 AND NOT CMAKE_PREFIX_PATH AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/Qt/6.8.3/msvc2022_64")
    list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/Qt/6.8.3/msvc2022_64")
endif()

# ---------------- 1. Cross-platform Signaling + STUN + Relay Server ----------------
add_executable(openremote_server
    server/src/main.cpp
)
target_include_directories(openremote_server PRIVATE common)
if(WIN32)
    target_link_libraries(openremote_server PRIVATE ws2_32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(openremote_server PRIVATE Threads::Threads)
endif()

# ---------------- 2. Desktop Qt 6 Remote Client (Windows & macOS) ----------------
if(WIN32 OR APPLE)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)

    # macOS 26+ SDK removed the legacy AGL.framework; strip all AGL items (single or split tokens) from Qt6 targets.
    if(APPLE)
        foreach(_qt_tgt IN ITEMS WrapOpenGL::WrapOpenGL Qt6::Gui Qt6::GuiPrivate Qt6::OpenGL Qt6::Widgets)
            if(TARGET ${_qt_tgt})
                get_target_property(_tgt_libs ${_qt_tgt} INTERFACE_LINK_LIBRARIES)
                if(_tgt_libs)
                    set(_clean_libs "")
                    set(_prev_was_fw FALSE)
                    foreach(_item IN LISTS _tgt_libs)
                        if(_prev_was_fw)
                            set(_prev_was_fw FALSE)
                            if(_item MATCHES "AGL")
                                continue()
                            else()
                                list(APPEND _clean_libs "-framework" "${_item}")
                            endif()
                        elseif(_item STREQUAL "-framework")
                            set(_prev_was_fw TRUE)
                        elseif(_item MATCHES "AGL")
                            continue()
                        else()
                            list(APPEND _clean_libs "${_item}")
                        endif()
                    endforeach()
                    if(_prev_was_fw)
                        list(APPEND _clean_libs "-framework")
                    endif()
                    set_target_properties(${_qt_tgt} PROPERTIES INTERFACE_LINK_LIBRARIES "${_clean_libs}")
                endif()
            endif()
        endforeach()
    endif()

    # Remote sound: Opus codec + WASAPI / ScreenCaptureKit + CoreAudio
    add_subdirectory(vendor/opus EXCLUDE_FROM_ALL)
    if(WIN32)
        set(AUDIO_PLATFORM_SRC engine/audio_win.cpp)
    else()
        set(AUDIO_PLATFORM_SRC engine/audio_mac.mm)
        set_source_files_properties(engine/audio_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    endif()
    add_library(openremote_audio STATIC engine/audio_stream.cpp common/logger.cpp ${AUDIO_PLATFORM_SRC})
    target_include_directories(openremote_audio PUBLIC common engine)
    target_link_libraries(openremote_audio PUBLIC opus)
    if(WIN32)
        target_compile_definitions(openremote_audio PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(openremote_audio PUBLIC ole32 shell32)
    else()
        target_link_libraries(openremote_audio PUBLIC "-framework AudioToolbox" "-framework CoreAudio"
            "-framework CoreMedia" "-framework Foundation" "-framework ScreenCaptureKit")
    endif()
    add_executable(audio_test tests/audio_test.cpp)
    target_link_libraries(audio_test PRIVATE openremote_audio)

    set(CLIENT_COMMON_SRCS
        common/logger.cpp
        common/udp_transport.cpp
        engine/host_services.cpp
        engine/remote_host.cpp
        engine/remote_viewer.cpp
        client/signal_client.cpp
        client/update_reconnect.h
        client/remote_tools.cpp
        client/video_window.cpp
        common/self_heal.cpp
        client/settings_widgets.h
        client/vector_icon.h
        client/picture_filter.h
        client/update_script.h
        client/settings_page.cpp
        client/main_window.cpp
        client/main.cpp
    )

    if(WIN32)
        add_executable(OpenRemote WIN32
            ${CLIENT_COMMON_SRCS}
            engine/dxgi_capturer.cpp engine/secure_desktop.cpp
            engine/mf_h264_codec.cpp engine/nv12_scaler.cpp
            engine/input_injector.cpp
            engine/power_manager_win.cpp
            engine/privacy_screen_win.cpp
            windows/app.rc
        )
        target_compile_definitions(OpenRemote PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(OpenRemote PRIVATE
            Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network
            ws2_32 iphlpapi powrprof dwmapi d3d11 dxgi gdi32 user32 mfplat mfuuid wmcodecdspuuid ole32
        )

        # Optional system service for the lock screen and UAC prompts. A single file that is copied to Program Files.
        add_executable(openremote_service WIN32 service/main.cpp service/agent.cpp service/setup.cpp common/logger.cpp
            engine/dxgi_capturer.cpp engine/secure_desktop.cpp engine/input_injector.cpp windows/app.rc)
        add_executable(secure_desktop_test tests/secure_desktop_test.cpp service/agent.cpp common/logger.cpp
            engine/dxgi_capturer.cpp engine/secure_desktop.cpp engine/input_injector.cpp)
        target_compile_definitions(secure_desktop_test PRIVATE OPENREMOTE_SECURE_TEST)
        foreach(tgt openremote_service secure_desktop_test)
            target_include_directories(${tgt} PRIVATE common engine)
            target_compile_definitions(${tgt} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
            target_link_libraries(${tgt} PRIVATE dwmapi d3d11 dxgi gdi32 user32 advapi32 shell32 ole32)
            set_property(TARGET ${tgt} PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
        endforeach()
        add_dependencies(OpenRemote openremote_service)

        # Automated end-to-end selftest (Windows)
        add_executable(openremote_selftest
            tests/selftest.cpp
            common/logger.cpp
            common/udp_transport.cpp
            engine/dxgi_capturer.cpp engine/secure_desktop.cpp
            engine/host_services.cpp
            engine/mf_h264_codec.cpp engine/nv12_scaler.cpp
            engine/input_injector.cpp
            engine/privacy_screen_win.cpp
            engine/remote_host.cpp
            engine/remote_viewer.cpp
        )
        target_include_directories(openremote_selftest PRIVATE common engine)
        target_compile_definitions(openremote_selftest PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(openremote_selftest PRIVATE
            ws2_32 iphlpapi shell32 dwmapi d3d11 dxgi gdi32 user32 mfplat mfuuid wmcodecdspuuid ole32
        )
    elseif(APPLE)
        add_executable(OpenRemote MACOSX_BUNDLE
            ${CLIENT_COMMON_SRCS}
            engine/mac_capturer.mm
            engine/mac_cursor.mm
            engine/mac_h264_codec.mm
            engine/mac_input_injector.mm
            engine/mac_permissions.mm
            engine/mac_virtual_display.mm
            engine/mac_wallpaper.mm
            engine/power_manager_mac.mm
            engine/privacy_screen_mac.mm
        )
        set_source_files_properties(
            engine/mac_capturer.mm
            engine/mac_cursor.mm
            engine/mac_permissions.mm
            engine/mac_virtual_display.mm
            engine/mac_wallpaper.mm
            engine/power_manager_mac.mm
            engine/privacy_screen_mac.mm
            PROPERTIES COMPILE_FLAGS "-fobjc-arc")
        set_target_properties(OpenRemote PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/macos/Info.plist.in"
            MACOSX_BUNDLE_BUNDLE_NAME "OpenRemote"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.openremote.client"
            MACOSX_BUNDLE_BUNDLE_VERSION "1.0.0"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.0"
        )
        target_link_libraries(OpenRemote PRIVATE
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
            "-framework IOKit"
        )
    endif()

    target_include_directories(OpenRemote PRIVATE common engine client)

    target_link_libraries(OpenRemote PRIVATE openremote_audio)
    if(WIN32)
        target_link_libraries(openremote_selftest PRIVATE openremote_audio)
    endif()

    add_executable(self_heal_test tests/self_heal_test.cpp common/self_heal.cpp common/logger.cpp)
    target_include_directories(self_heal_test PRIVATE common)

    # Remote terminal / port mapping shutdown regression test (no server or screen needed)
    add_executable(host_services_test
        tests/host_services_test.cpp common/logger.cpp common/udp_transport.cpp engine/host_services.cpp)
    target_include_directories(host_services_test PRIVATE common engine)
    if(WIN32)
        target_compile_definitions(host_services_test PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(host_services_test PRIVATE ws2_32 iphlpapi shell32 advapi32)
    endif()

    add_executable(udp_transport_test tests/udp_transport_test.cpp common/logger.cpp common/udp_transport.cpp)
    target_include_directories(udp_transport_test PRIVATE common)
    if(WIN32)
        target_compile_definitions(udp_transport_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(udp_transport_test PRIVATE ws2_32 iphlpapi)
    endif()

    # Reconnecting to a host that restarts for an update
    add_executable(update_reconnect_test tests/update_reconnect_test.cpp)
    target_include_directories(update_reconnect_test PRIVATE client)
    target_link_libraries(update_reconnect_test PRIVATE Qt6::Core)

    # The desktop picture on the page of a device
    add_executable(picture_filter_test tests/picture_filter_test.cpp)
    target_include_directories(picture_filter_test PRIVATE client)
    target_link_libraries(picture_filter_test PRIVATE Qt6::Gui)

    # Adaptive bitrate against simulated links
    add_executable(rate_controller_test tests/rate_controller_test.cpp)
    target_include_directories(rate_controller_test PRIVATE engine)
    if(WIN32)
        target_compile_definitions(rate_controller_test PRIVATE NOMINMAX)

        add_executable(update_script_test tests/update_script_test.cpp)
        target_include_directories(update_script_test PRIVATE client)
        target_link_libraries(update_script_test PRIVATE Qt6::Core)

        # Needs a real screen and GPU, so it is not run on CI
        add_executable(picture_fit_test tests/picture_fit_test.cpp common/logger.cpp engine/mf_h264_codec.cpp engine/nv12_scaler.cpp)
        target_include_directories(picture_fit_test PRIVATE common engine)
        target_compile_definitions(picture_fit_test PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(picture_fit_test PRIVATE d3d11 dxgi user32 mfplat mfuuid wmcodecdspuuid ole32)
        add_executable(motion_session_test tests/motion_session_test.cpp common/logger.cpp common/udp_transport.cpp
            engine/dxgi_capturer.cpp engine/secure_desktop.cpp engine/host_services.cpp engine/mf_h264_codec.cpp engine/nv12_scaler.cpp engine/input_injector.cpp
            engine/privacy_screen_win.cpp engine/remote_host.cpp engine/remote_viewer.cpp)
        target_include_directories(motion_session_test PRIVATE common engine)
        target_compile_definitions(motion_session_test PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(motion_session_test PRIVATE
            openremote_audio
            ws2_32 iphlpapi shell32 dwmapi d3d11 dxgi gdi32 user32 mfplat mfuuid wmcodecdspuuid ole32)
    endif()

    if(APPLE)
        # Real hardware encoder: small frames while moving, sharp once still
        add_executable(mac_encoder_test tests/mac_encoder_test.mm engine/mac_h264_codec.mm)
        target_include_directories(mac_encoder_test PRIVATE common engine)
        target_link_libraries(mac_encoder_test PRIVATE "-framework Foundation" "-framework CoreFoundation"
            "-framework CoreMedia" "-framework CoreVideo" "-framework VideoToolbox")
        add_executable(mac_wallpaper_test tests/mac_wallpaper_test.mm engine/mac_wallpaper.mm common/logger.cpp)
        target_include_directories(mac_wallpaper_test PRIVATE common engine)
        target_link_libraries(mac_wallpaper_test PRIVATE "-framework Foundation" "-framework AppKit")
    endif()
endif()
