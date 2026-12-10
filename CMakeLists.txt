cmake_minimum_required(VERSION 3.25)

# version.txt is the single source of truth for the client, the server, the
# Windows resources and the installer. Never hard-code the version elsewhere.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/version.txt" VIBEZ_VERSION LIMIT_COUNT 1)
string(STRIP "${VIBEZ_VERSION}" VIBEZ_VERSION)
if(NOT VIBEZ_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "version.txt must contain a semantic version such as 0.4.1")
endif()

project(VibeZ VERSION ${VIBEZ_VERSION} LANGUAGES C CXX)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/common/Version.hpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/VibeZVersion.hpp"
    @ONLY)
include_directories("${CMAKE_CURRENT_BINARY_DIR}/generated")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(VIBEZ_BUILD_SERVER "Build the headless VibeZ server" ON)
option(VIBEZ_BUILD_CLIENT "Build the Windows Qt client" ${WIN32})

if(VIBEZ_BUILD_CLIENT AND NOT WIN32)
    message(FATAL_ERROR "The VibeZ client targets Windows. Use -DVIBEZ_BUILD_CLIENT=OFF to build only the server.")
endif()

if(WIN32 AND VIBEZ_BUILD_CLIENT)
    set(VIBEZ_CLIENT_ICON "${CMAKE_CURRENT_SOURCE_DIR}/installer/vibez.ico")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/client/ui/VibeZ.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/generated/VibeZ.rc"
        @ONLY)
endif()
if(WIN32 AND VIBEZ_BUILD_SERVER)
    set(VIBEZ_SERVER_ICON "${CMAKE_CURRENT_SOURCE_DIR}/installer/vibez-server.ico")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/server/VibeZServer.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/generated/VibeZServer.rc"
        @ONLY)
endif()

# The web page HTML and the server messages contain accented Portuguese text.
# /utf-8 makes MSVC treat the sources as UTF-8 instead of the local code page.
if(MSVC)
    add_compile_options(/utf-8)
endif()

# Exposes getifaddrs, MSG_NOSIGNAL and IFF_* on glibc even when the compiler
# uses a strict -std=c++20 mode.
if(NOT WIN32)
    add_compile_definitions(_GNU_SOURCE)
endif()

if(VIBEZ_BUILD_CLIENT)
    set(CMAKE_AUTOMOC ON)
endif()

# The manifest install is kept inside the repository on Windows so a clean clone
# does not depend on a machine-wide vcpkg integration. Linux builds use the
# distribution package through pkg-config instead.
if(WIN32)
    list(PREPEND CMAKE_PREFIX_PATH "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/x64-windows")
    find_package(Opus CONFIG REQUIRED)
    set(VIBEZ_OPUS_TARGET Opus::opus)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)
    set(VIBEZ_OPUS_TARGET PkgConfig::OPUS)
    find_package(Threads REQUIRED)
endif()

if(VIBEZ_BUILD_CLIENT)
    find_package(Qt6 REQUIRED COMPONENTS Widgets Network)
endif()

function(vibez_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

if(WIN32)
    function(copy_opus_runtime target)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:${VIBEZ_OPUS_TARGET}>"
                "$<TARGET_FILE_DIR:${target}>"
            VERBATIM)
    endfunction()
endif()

add_library(vibez_protocol
    common/protocol/Protocol.cpp
)
target_include_directories(vibez_protocol PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(vibez_protocol PUBLIC cxx_std_20)

# ---------------------------------------------------------------------------
# Windows client (Qt GUI, console client and the WASAPI audio stack)
# ---------------------------------------------------------------------------
if(VIBEZ_BUILD_CLIENT)
    # SpeexDSP is vendored (BSD-3-Clause) so clean clones build the audio
    # processing without depending on a working vcpkg instance. Only the
    # floating-point echo canceller / preprocessor sources are compiled.
    add_library(vibez_speexdsp STATIC
        third_party/speexdsp/libspeexdsp/buffer.c
        third_party/speexdsp/libspeexdsp/fftwrap.c
        third_party/speexdsp/libspeexdsp/filterbank.c
        third_party/speexdsp/libspeexdsp/jitter.c
        third_party/speexdsp/libspeexdsp/mdf.c
        third_party/speexdsp/libspeexdsp/preprocess.c
        third_party/speexdsp/libspeexdsp/resample.c
        third_party/speexdsp/libspeexdsp/scal.c
        third_party/speexdsp/libspeexdsp/smallft.c
    )
    target_include_directories(vibez_speexdsp PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/speexdsp/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/speexdsp/libspeexdsp"
    )
    target_compile_definitions(vibez_speexdsp PRIVATE
        FLOATING_POINT USE_SMALLFT USE_SSE USE_SSE2 EXPORT=
    )
    if(MSVC)
        target_compile_options(vibez_speexdsp PRIVATE /W0)
    else()
        target_compile_options(vibez_speexdsp PRIVATE -w)
    endif()
    set_target_properties(vibez_speexdsp PROPERTIES POSITION_INDEPENDENT_CODE ON)

    add_library(vibez_audio
        client/audio/AudioFormat.cpp
        client/audio/AudioMixer.cpp
        client/audio/MicProcessor.cpp
        client/audio/MicProcessor.hpp
        client/audio/OpusCodec.cpp
        client/audio/WasapiCapture.cpp
        client/audio/WasapiDevices.cpp
        client/audio/WasapiPlayback.cpp
        client/audio/VoiceEngine.cpp
    )
    target_include_directories(vibez_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(vibez_audio PUBLIC ${VIBEZ_OPUS_TARGET} vibez_speexdsp ole32 uuid mmdevapi propsys avrt)
    target_compile_options(vibez_audio PRIVATE /W4 /permissive- /Zc:__cplusplus)

    add_library(vibez_net
        client/net/NetworkClient.cpp
    )
    target_include_directories(vibez_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(vibez_net PUBLIC vibez_protocol ws2_32)
    target_compile_options(vibez_net PRIVATE /W4 /permissive- /Zc:__cplusplus)

    add_library(vibez_client_core
        client/core/ClientSession.cpp
    )
    target_include_directories(vibez_client_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(vibez_client_core PUBLIC vibez_net vibez_audio)
    target_compile_options(vibez_client_core PRIVATE /W4 /permissive- /Zc:__cplusplus)

    # Media Foundation H.264 encoder/decoder with JPEG fallback. Kept out of the
    # Qt layer so the codec can be exercised headlessly by the tests and by the
    # console client.
    add_library(vibez_video
        client/video/VideoCodec.cpp
        client/video/VideoCodec.hpp
        client/video/VideoRecorder.cpp
        client/video/VideoRecorder.hpp
    )
    target_include_directories(vibez_video PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(vibez_video PUBLIC mfplat mfuuid mfreadwrite ole32)
    target_compile_options(vibez_video PRIVATE /W4 /permissive- /Zc:__cplusplus)

    # Update manifest parsing, version comparison, signature verification and
    # the HTTPS downloader. Kept separate from vibez_ui so the logic is testable
    # without building the whole GUI.
    add_library(vibez_update
        client/update/UpdateManifest.cpp
        client/update/UpdateManifest.hpp
        client/update/UpdateSignature.cpp
        client/update/UpdateSignature.hpp
        client/update/UpdateService.cpp
        client/update/UpdateService.hpp
        client/update/UpdateInstaller.cpp
        client/update/UpdateInstaller.hpp
        client/update/UpdatePublicKey.hpp
    )
    target_include_directories(vibez_update PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(vibez_update PUBLIC Qt6::Core Qt6::Network bcrypt)
    target_compile_options(vibez_update PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)

    # Qt adapter and main window. Only this layer depends on Qt; the core stays
    # usable by the console client and tests.
    add_library(vibez_ui
        client/capture/ScreenCapture.cpp
        client/capture/ScreenCapture.hpp
        client/capture/GpuNv12.cpp
        client/capture/GpuNv12.hpp
        client/ui/SessionController.cpp
        client/ui/SessionController.hpp
        client/ui/MainWindow.cpp
        client/ui/MainWindow.hpp
        client/ui/MemberList.cpp
        client/ui/MemberList.hpp
        client/ui/Theme.cpp
        client/ui/Theme.hpp
        client/ui/Icons.cpp
        client/ui/Icons.hpp
        client/ui/TrayController.cpp
        client/ui/TrayController.hpp
        client/ui/PresenceDiff.hpp
        client/ui/ScreenStage.cpp
        client/ui/ScreenStage.hpp
        client/ui/ScreenViewer.cpp
        client/ui/ScreenViewer.hpp
        client/ui/RegionSelector.cpp
        client/ui/RegionSelector.hpp
        client/ui/ShareDialog.cpp
        client/ui/ShareDialog.hpp
        client/ui/SettingsStore.cpp
        client/ui/SettingsStore.hpp
        client/ui/SettingsDialog.cpp
        client/ui/SettingsDialog.hpp
        client/ui/ChatHistoryStore.cpp
        client/ui/ChatHistoryStore.hpp
        client/ui/ChatRender.cpp
        client/ui/ChatRender.hpp
        client/ui/ChatInput.cpp
        client/ui/ChatInput.hpp
    )
    target_include_directories(vibez_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(vibez_ui PUBLIC vibez_client_core vibez_video vibez_update Qt6::Widgets d3d11 dwmapi windowsapp)
    target_compile_options(vibez_ui PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)

    # The console client is kept for scripting and headless tests.
    add_executable(VibeZConsole client/src/main.cpp)
    set_target_properties(VibeZConsole PROPERTIES OUTPUT_NAME "VibeZConsole")
    target_link_libraries(VibeZConsole PRIVATE vibez_client_core)

    # GUI client. VibeZ.exe is the user-facing application.
    add_executable(VibeZClient WIN32 client/ui/main.cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/VibeZ.rc")
    set_target_properties(VibeZClient PROPERTIES OUTPUT_NAME "VibeZ")
    target_link_libraries(VibeZClient PRIVATE vibez_ui)
    target_compile_options(VibeZClient PRIVATE /utf-8)

    # Tiny Win32 helper used by the in-app updater. It must stay independent of
    # Qt: it runs while the installer replaces VibeZ.exe and all Qt DLLs.
    add_executable(VibeZUpdater WIN32 client/update/UpdaterMain.cpp)
    set_target_properties(VibeZUpdater PROPERTIES OUTPUT_NAME "VibeZUpdater")
    target_compile_options(VibeZUpdater PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)

    add_custom_command(TARGET VibeZClient POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:VibeZUpdater>" "$<TARGET_FILE_DIR:VibeZClient>"
        COMMENT "Copying VibeZUpdater.exe beside VibeZ.exe"
        VERBATIM)

    # Copies the Qt plugins (platform, image formats, styles) beside the GUI
    # binary. vcpkg's windeployqt locates the release prefix even in a Debug
    # build and fails to find the debug Qt DLLs, so copy the plugin trees
    # explicitly.
    function(deploy_qt_runtime target)
        set(_debug_plugins "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/x64-windows/debug/Qt6/plugins")
        set(_release_plugins "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/x64-windows/Qt6/plugins")
        if(EXISTS "${_debug_plugins}" AND EXISTS "${_release_plugins}")
            set(_plugins "$<IF:$<CONFIG:Debug>,${_debug_plugins},${_release_plugins}>")
        elseif(EXISTS "${_debug_plugins}")
            set(_plugins "${_debug_plugins}")
        elseif(EXISTS "${_release_plugins}")
            set(_plugins "${_release_plugins}")
        else()
            message(WARNING "Qt plugins not found; add the Qt plugin directory to the vcpkg install")
            return()
        endif()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${_plugins}" "$<TARGET_FILE_DIR:${target}>"
            COMMENT "Deploying Qt plugins for ${target}"
            VERBATIM)
    endfunction()

    copy_opus_runtime(VibeZConsole)
    copy_opus_runtime(VibeZClient)

    # Qt's imported targets expose their runtime DLLs to CMake.  Copying this
    # closure complements the plugin deployment above and includes libraries
    # such as zlib, FreeType and ICU from vcpkg.  Both the release and the debug
    # bin directories are copied because debug Qt DLLs depend on the
    # "d"-suffixed third-party libraries (libpng16d, freetyped, zd, pcre2-16d,
    # ...).
    file(GLOB VIBEZ_VCPKG_RUNTIME_DLLS
        "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/x64-windows/bin/*.dll"
        "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/x64-windows/debug/bin/*.dll")
    add_custom_command(TARGET VibeZClient POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:VibeZClient>"
            $<TARGET_RUNTIME_DLLS:VibeZClient>
        COMMAND_EXPAND_LISTS
        VERBATIM)
    add_custom_command(TARGET VibeZClient POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${VIBEZ_VCPKG_RUNTIME_DLLS} "$<TARGET_FILE_DIR:VibeZClient>"
        COMMAND_EXPAND_LISTS
        VERBATIM)
    deploy_qt_runtime(VibeZClient)
endif()

# ---------------------------------------------------------------------------
# Headless server: Windows and Linux
# ---------------------------------------------------------------------------
if(VIBEZ_BUILD_SERVER)
    add_library(vibez_server_lib
        common/net/SocketCompat.cpp
        common/net/SocketCompat.hpp
        server/src/Server.cpp
        server/src/ScreenStream.cpp
        server/src/ScreenStream.hpp
        server/src/SystemAudio.cpp
        server/src/SystemAudio.hpp
        server/src/WebServer.cpp
        server/src/WebServer.hpp
        server/src/WebPage.hpp
    )
    target_include_directories(vibez_server_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    if(WIN32)
        target_link_libraries(vibez_server_lib PUBLIC vibez_protocol ws2_32 iphlpapi PRIVATE ${VIBEZ_OPUS_TARGET})
    else()
        target_link_libraries(vibez_server_lib PUBLIC vibez_protocol Threads::Threads PRIVATE ${VIBEZ_OPUS_TARGET})
    endif()
    vibez_set_warnings(vibez_server_lib)

    # Reading/writing vibez-server.ini. Kept out of the server library so the
    # tests can exercise it without opening sockets.
    add_library(vibez_server_config
        server/src/ServerConfig.cpp
        server/src/ServerConfig.hpp
    )
    target_include_directories(vibez_server_config PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    vibez_set_warnings(vibez_server_config)

    if(WIN32)
        add_executable(VibeZServer server/src/main.cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/VibeZServer.rc")
        copy_opus_runtime(VibeZServer)
    else()
        add_executable(VibeZServer server/src/main.cpp)
    endif()
    target_link_libraries(VibeZServer PRIVATE vibez_server_lib vibez_server_config)
    vibez_set_warnings(VibeZServer)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    set(VIBEZ_CORE_TESTS vibez_protocol_tests)

    add_executable(vibez_protocol_tests tests/ProtocolTests.cpp)
    target_link_libraries(vibez_protocol_tests PRIVATE vibez_protocol)
    vibez_set_warnings(vibez_protocol_tests)
    add_test(NAME vibez_protocol_tests COMMAND vibez_protocol_tests)

    # Loss/jitter/bitrate estimators and the AIMD video bitrate controller.
    add_executable(vibez_quality_stats_tests tests/QualityStatsTests.cpp common/net/QualityStats.hpp)
    target_include_directories(vibez_quality_stats_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    vibez_set_warnings(vibez_quality_stats_tests)
    add_test(NAME vibez_quality_stats_tests COMMAND vibez_quality_stats_tests)

    # Priority outbound queue shared by the server relay and the client TCP
    # tunnel: video is droppable, control/audio are not.
    add_executable(vibez_outbound_queue_tests tests/OutboundQueueTests.cpp common/net/OutboundQueue.hpp)
    target_include_directories(vibez_outbound_queue_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    vibez_set_warnings(vibez_outbound_queue_tests)
    add_test(NAME vibez_outbound_queue_tests COMMAND vibez_outbound_queue_tests)

    # Time-normalized FPS/bitrate meter used by the network diagnostics panel.
    add_executable(vibez_rate_meter_tests tests/RateMeterTests.cpp common/net/RateMeter.hpp)
    target_include_directories(vibez_rate_meter_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    vibez_set_warnings(vibez_rate_meter_tests)
    add_test(NAME vibez_rate_meter_tests COMMAND vibez_rate_meter_tests)

    # Annex B -> avcC/length-prefixed conversion used by the browser H.264
    # stream. Pure bitstream logic, so it runs on every platform.
    add_executable(vibez_h264_bitstream_tests tests/H264BitstreamTests.cpp common/net/H264Bitstream.hpp)
    target_include_directories(vibez_h264_bitstream_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    vibez_set_warnings(vibez_h264_bitstream_tests)
    add_test(NAME vibez_h264_bitstream_tests COMMAND vibez_h264_bitstream_tests)
    list(APPEND VIBEZ_CORE_TESTS vibez_h264_bitstream_tests)

    # Token bucket that paces screen video without a strict per-fragment delay.
    add_executable(vibez_token_bucket_tests tests/TokenBucketPacerTests.cpp common/net/TokenBucketPacer.hpp)
    target_include_directories(vibez_token_bucket_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    vibez_set_warnings(vibez_token_bucket_tests)
    add_test(NAME vibez_token_bucket_tests COMMAND vibez_token_bucket_tests)

    # Receiver-side frame order: drop late/duplicate frames and flag the gaps
    # that break a predictive codec's reference chain.
    add_executable(vibez_frame_sequencer_tests tests/FrameSequencerTests.cpp common/net/FrameSequencer.hpp)
    target_include_directories(vibez_frame_sequencer_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    vibez_set_warnings(vibez_frame_sequencer_tests)
    add_test(NAME vibez_frame_sequencer_tests COMMAND vibez_frame_sequencer_tests)

    # Exact frame comparison used to skip re-encoding a static screen.
    add_executable(vibez_frame_compare_tests tests/FrameCompareTests.cpp common/video/FrameCompare.hpp)
    target_include_directories(vibez_frame_compare_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    vibez_set_warnings(vibez_frame_compare_tests)
    add_test(NAME vibez_frame_compare_tests COMMAND vibez_frame_compare_tests)

    if(VIBEZ_BUILD_SERVER)
        add_executable(vibez_server_config_tests tests/ServerConfigTests.cpp)
        target_link_libraries(vibez_server_config_tests PRIVATE vibez_server_config)
        vibez_set_warnings(vibez_server_config_tests)
        add_test(NAME vibez_server_config_tests COMMAND vibez_server_config_tests)

        add_executable(vibez_server_integration_tests tests/ServerIntegrationTests.cpp)
        target_link_libraries(vibez_server_integration_tests PRIVATE vibez_server_lib)
        if(WIN32)
            copy_opus_runtime(vibez_server_integration_tests)
        endif()
        vibez_set_warnings(vibez_server_integration_tests)
        add_test(NAME vibez_server_integration_tests COMMAND vibez_server_integration_tests)

        add_executable(vibez_web_tests tests/WebTests.cpp)
        target_link_libraries(vibez_web_tests PRIVATE vibez_server_lib ${VIBEZ_OPUS_TARGET})
        if(WIN32)
            copy_opus_runtime(vibez_web_tests)
        endif()
        vibez_set_warnings(vibez_web_tests)
        add_test(NAME vibez_web_tests COMMAND vibez_web_tests)

        list(APPEND VIBEZ_CORE_TESTS
            vibez_server_config_tests
            vibez_server_integration_tests
            vibez_web_tests)
    endif()

    if(WIN32 AND VIBEZ_BUILD_CLIENT)
        # Update pipeline without the GUI: version comparison, manifest schema,
        # ECDSA signature validation and the HTTP download/verification flow.
        add_executable(vibez_update_tests tests/UpdateTests.cpp)
        target_link_libraries(vibez_update_tests PRIVATE vibez_update Qt6::Network)
        target_compile_options(vibez_update_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_update_tests COMMAND vibez_update_tests)

        add_executable(vibez_audio_tests tests/AudioTests.cpp)
        target_link_libraries(vibez_audio_tests PRIVATE vibez_audio)
        target_compile_options(vibez_audio_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
        copy_opus_runtime(vibez_audio_tests)
        add_test(NAME vibez_audio_tests COMMAND vibez_audio_tests)

        # Media Foundation H.264 round-trip. Skips (but passes) on machines
        # without an encoder MFT so the suite stays usable in CI containers.
        add_executable(vibez_video_codec_tests tests/VideoCodecTests.cpp)
        target_link_libraries(vibez_video_codec_tests PRIVATE vibez_video)
        target_compile_options(vibez_video_codec_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
        add_test(NAME vibez_video_codec_tests COMMAND vibez_video_codec_tests)
        set_tests_properties(vibez_video_codec_tests PROPERTIES TIMEOUT 120)

        # GPU BGRA->NV12 conversion through the D3D11 video processor. Skips
        # (but passes) when the driver has no usable video processor, because
        # the capture path then falls back to the CPU converter.
        add_executable(vibez_gpu_nv12_tests tests/GpuNv12Tests.cpp client/capture/GpuNv12.cpp)
        target_include_directories(vibez_gpu_nv12_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_gpu_nv12_tests PRIVATE d3d11)
        target_compile_options(vibez_gpu_nv12_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_gpu_nv12_tests COMMAND vibez_gpu_nv12_tests)
        set_tests_properties(vibez_gpu_nv12_tests PROPERTIES TIMEOUT 60)

        add_executable(vibez_audio_device_tests tests/AudioDeviceTests.cpp)
        target_link_libraries(vibez_audio_device_tests PRIVATE vibez_audio)
        target_compile_options(vibez_audio_device_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
        copy_opus_runtime(vibez_audio_device_tests)
        add_test(NAME vibez_audio_device_tests COMMAND vibez_audio_device_tests)
        set_tests_properties(vibez_audio_device_tests PROPERTIES TIMEOUT 30)

        # Backoff curve shared by the reconnect loop and the audio watchdog.
        add_executable(vibez_reconnect_policy_tests tests/ReconnectPolicyTests.cpp common/ReconnectPolicy.hpp)
        target_include_directories(vibez_reconnect_policy_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_options(vibez_reconnect_policy_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
        add_test(NAME vibez_reconnect_policy_tests COMMAND vibez_reconnect_policy_tests)

        # Local chat history (JSON Lines store) and the rendering rules:
        # escaping, mention highlighting and the five-minute grouping window.
        add_executable(vibez_chat_tests
            tests/ChatTests.cpp
            client/ui/ChatHistoryStore.cpp
            client/ui/ChatHistoryStore.hpp
            client/ui/ChatRender.cpp
            client/ui/ChatRender.hpp
            client/ui/Theme.cpp
            client/ui/Theme.hpp
            client/ui/SettingsStore.cpp
            client/ui/SettingsStore.hpp
        )
        target_include_directories(vibez_chat_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_chat_tests PRIVATE Qt6::Widgets)
        target_compile_options(vibez_chat_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_chat_tests COMMAND vibez_chat_tests)

        # The composer: Enter sends, Shift+Enter breaks the line, height caps at
        # three lines. Offscreen widget, no real keyboard.
        add_executable(vibez_chat_input_tests
            tests/ChatInputTests.cpp
            client/ui/ChatInput.cpp
            client/ui/ChatInput.hpp
        )
        target_include_directories(vibez_chat_input_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_chat_input_tests PRIVATE Qt6::Widgets)
        target_compile_options(vibez_chat_input_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_chat_input_tests COMMAND vibez_chat_input_tests)

        add_executable(vibez_settings_tests tests/SettingsTests.cpp client/ui/SettingsStore.cpp client/ui/SettingsStore.hpp)
        target_include_directories(vibez_settings_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_settings_tests PRIVATE Qt6::Core Qt6::Gui)
        target_compile_options(vibez_settings_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_settings_tests COMMAND vibez_settings_tests)

        # Builds the real dialog (offscreen) so the widget wiring, the device
        # fallbacks and accept()/reject() are exercised without a user.
        add_executable(vibez_settings_dialog_tests
            tests/SettingsDialogTests.cpp
            client/ui/SettingsDialog.cpp
            client/ui/SettingsDialog.hpp
            client/ui/SettingsStore.cpp
            client/ui/SettingsStore.hpp
        )
        target_include_directories(vibez_settings_dialog_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_settings_dialog_tests PRIVATE vibez_audio Qt6::Widgets)
        target_compile_options(vibez_settings_dialog_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_settings_dialog_tests COMMAND vibez_settings_dialog_tests)

        # The Discord-style participant list: rows, selection and level updates.
        add_executable(vibez_member_list_tests
            tests/MemberListTests.cpp
            client/ui/MemberList.cpp
            client/ui/MemberList.hpp
            client/ui/Icons.cpp
            client/ui/Icons.hpp
            client/ui/Theme.cpp
            client/ui/Theme.hpp
        )
        target_include_directories(vibez_member_list_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_member_list_tests PRIVATE Qt6::Widgets)
        target_compile_options(vibez_member_list_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_member_list_tests COMMAND vibez_member_list_tests)

        # Runtime-drawn icons: the tray badge, its muted variant and the glyph sizes.
        add_executable(vibez_icons_tests
            tests/IconsTests.cpp
            client/ui/Icons.cpp
            client/ui/Icons.hpp
            client/ui/Theme.cpp
            client/ui/Theme.hpp
        )
        target_include_directories(vibez_icons_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_icons_tests PRIVATE Qt6::Widgets)
        target_compile_options(vibez_icons_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_icons_tests COMMAND vibez_icons_tests)

        # Presence diff: the rule that turns snapshots into "joined/left/sharing"
        # notifications without repeating them on every update.
        add_executable(vibez_presence_tests
            tests/PresenceDiffTests.cpp
            client/ui/PresenceDiff.hpp
        )
        target_include_directories(vibez_presence_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_presence_tests PRIVATE Qt6::Core)
        target_compile_options(vibez_presence_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_presence_tests COMMAND vibez_presence_tests)

        # Stage presentation: frame lifecycle, paint modes, zoom clamping and the
        # full screen/PiP windows, all offscreen.
        add_executable(vibez_screen_stage_tests
            tests/ScreenStageTests.cpp
            client/ui/ScreenStage.cpp
            client/ui/ScreenStage.hpp
            client/ui/Theme.cpp
            client/ui/Theme.hpp
        )
        target_include_directories(vibez_screen_stage_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(vibez_screen_stage_tests PRIVATE Qt6::Widgets)
        target_compile_options(vibez_screen_stage_tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        add_test(NAME vibez_screen_stage_tests COMMAND vibez_screen_stage_tests)

        if(TARGET vibez_server_lib)
            add_executable(vibez_network_tests tests/NetworkTests.cpp)
            target_link_libraries(vibez_network_tests PRIVATE vibez_net vibez_server_lib)
            target_compile_options(vibez_network_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
            copy_opus_runtime(vibez_network_tests)
            add_test(NAME vibez_network_tests COMMAND vibez_network_tests)

            add_executable(vibez_voice_network_tests tests/VoiceOverNetworkTests.cpp)
            target_link_libraries(vibez_voice_network_tests PRIVATE vibez_net vibez_audio vibez_server_lib)
            target_compile_options(vibez_voice_network_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
            copy_opus_runtime(vibez_voice_network_tests)
            add_test(NAME vibez_voice_network_tests COMMAND vibez_voice_network_tests)
        endif()

        set_tests_properties(
            vibez_update_tests
            vibez_audio_tests
            vibez_audio_device_tests
            vibez_chat_tests
            vibez_chat_input_tests
            vibez_member_list_tests
            vibez_icons_tests
            vibez_presence_tests
            vibez_reconnect_policy_tests
            vibez_screen_stage_tests
            vibez_settings_tests
            vibez_settings_dialog_tests
            PROPERTIES TIMEOUT 60)

        if(TARGET vibez_network_tests)
            set_tests_properties(vibez_network_tests vibez_voice_network_tests PROPERTIES TIMEOUT 60)
        endif()
    endif()

    set_tests_properties(${VIBEZ_CORE_TESTS} PROPERTIES TIMEOUT 60)
endif()

if(VIBEZ_BUILD_CLIENT)
    install(TARGETS VibeZClient VibeZUpdater VibeZConsole RUNTIME DESTINATION .)
endif()
if(VIBEZ_BUILD_SERVER)
    install(TARGETS VibeZServer RUNTIME DESTINATION .)
endif()
