cmake_minimum_required(VERSION 3.20)
project(ViewCam
    VERSION 1.2.3
    DESCRIPTION "Turn your phone into a virtual webcam"
    HOMEPAGE_URL "https://viewcam.tech"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# ── Product metadata (cache vars, overridable on the command line) ──
set(VIEWCAM_DISPLAY_NAME "ViewCam Studio"      CACHE STRING "User-facing product name")
set(VIEWCAM_EDITION      "Studio"              CACHE STRING "Product edition label")
set(VIEWCAM_ORG_NAME     "Sleak Software"      CACHE STRING "Organization name (QSettings)")
set(VIEWCAM_ORG_DOMAIN   "viewcam.io"          CACHE STRING "Organization domain")
set(VIEWCAM_BUNDLE_ID    "tech.viewcam.studio"   CACHE STRING "Reverse-DNS bundle identifier")
set(VIEWCAM_BUILD_NUMBER 1                     CACHE STRING "Monotonic build number")
set(VIEWCAM_COPYRIGHT    "(c) 2026 Sleak Software" CACHE STRING "Copyright line")
set(VIEWCAM_STREAM_PORT  8080                  CACHE STRING "Default TCP stream port")
set(VIEWCAM_BEACON_PORT  8081                  CACHE STRING "UDP discovery beacon port")

# ── Self-update: signing key + endpoints (embedded, overridable) ──
# Ed25519 public key (raw 32-byte key, hex). The matching private key is held
# only by the maintainer (never in the repo). Used verify-only on the client.
set(VIEWCAM_UPDATE_PUBKEY
    "6f121a3aa0cc8795fc33b019de087d8d424d6fc7aa4ea2dc301819d2cf32bb00"
    CACHE STRING "Ed25519 update-signing public key (32-byte raw, hex)")
set(VIEWCAM_UPDATE_CHANNEL "stable"
    CACHE STRING "Update channel (stable | beta)")
set(VIEWCAM_UPDATE_MANIFEST_BASE "https://updates.viewcam.tech"
    CACHE STRING "Base URL for update manifests")

# ── Local .env (gitignored) ───────────────────────────────────
# Reads KEY=VALUE lines from Desktop/.env into normal variables, so ingest keys
# and other local build config stay out of the repo. See .env.example.
# Precedence: -D on the command line  >  .env  >  the defaults below.
function(vc_load_dotenv path)
    if(NOT EXISTS "${path}")
        return()
    endif()
    file(STRINGS "${path}" _lines)
    foreach(_line IN LISTS _lines)
        string(STRIP "${_line}" _line)
        # Skip blanks and comments.
        if(_line STREQUAL "" OR _line MATCHES "^#")
            continue()
        endif()
        if(_line MATCHES "^([A-Za-z_][A-Za-z0-9_]*)=(.*)$")
            set(_k "${CMAKE_MATCH_1}")
            set(_v "${CMAKE_MATCH_2}")
            # An explicit -D creates a CACHE entry. The set() below is a NORMAL
            # variable, and a normal variable shadows the cache for the rest of
            # the configure — so without this guard .env would silently override
            # -D, reversing the precedence documented above and in .env.example.
            if(DEFINED CACHE{${_k}})
                continue()
            endif()
            # Strip optional surrounding quotes.
            string(REGEX REPLACE "^\"(.*)\"$" "\\1" _v "${_v}")
            string(REGEX REPLACE "^'(.*)'$"   "\\1" _v "${_v}")
            set("${_k}" "${_v}" PARENT_SCOPE)
        endif()
    endforeach()
endfunction()
vc_load_dotenv("${CMAKE_CURRENT_SOURCE_DIR}/.env")

# ── Anonymous usage analytics ingest ──────────────────────────
# Empty key = analytics disabled, so forks and local builds never pollute
# production data. Normal (non-cache) set()s so a value from .env wins over the
# default; an explicit -D still overrides both.
if(NOT DEFINED VIEWCAM_ANALYTICS_HOST OR VIEWCAM_ANALYTICS_HOST STREQUAL "")
    set(VIEWCAM_ANALYTICS_HOST "https://eu.i.posthog.com")
endif()
if(NOT DEFINED VIEWCAM_ANALYTICS_KEY)
    set(VIEWCAM_ANALYTICS_KEY "")
endif()
if(VIEWCAM_ANALYTICS_KEY STREQUAL "")
    message(STATUS "Analytics: DISABLED (no key; set VIEWCAM_ANALYTICS_KEY in .env)")
else()
    message(STATUS "Analytics: enabled -> ${VIEWCAM_ANALYTICS_HOST}")
endif()

# ── Gather Metadata ──────────────────────────────────

# 1. Host Machine Information
string(TIMESTAMP VIEWCAM_BUILD_TIME "%Y-%m-%d %H:%M:%S UTC" UTC)

if(CMAKE_HOST_WIN32)
    set(VIEWCAM_BUILD_HOST $ENV{COMPUTERNAME})
    set(VIEWCAM_BUILD_USER $ENV{USERNAME})
else()
    set(VIEWCAM_BUILD_HOST $ENV{HOSTNAME})
    # Fallback shell command if environment variables are blank
    if(NOT VIEWCAM_BUILD_HOST)
        execute_process(COMMAND hostname OUTPUT_VARIABLE VIEWCAM_BUILD_HOST OUTPUT_STRIP_TRAILING_WHITESPACE)
    endif()
    execute_process(COMMAND whoami OUTPUT_VARIABLE VIEWCAM_BUILD_USER OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()

# 2. Rich Git Analytics
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(COMMAND ${GIT_EXECUTABLE} log -1 --format=%h WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE VIEWCAM_GIT_HASH OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --abbrev-ref HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE VIEWCAM_GIT_BRANCH OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND ${GIT_EXECUTABLE} log -1 --format=%ci WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE VIEWCAM_GIT_DATE OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND ${GIT_EXECUTABLE} log -1 --format=%s WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE VIEWCAM_GIT_SUBJECT OUTPUT_STRIP_TRAILING_WHITESPACE)
else()
    set(VIEWCAM_GIT_HASH "unknown")
    set(VIEWCAM_GIT_BRANCH "detached")
    set(VIEWCAM_GIT_DATE "unknown")
    set(VIEWCAM_GIT_SUBJECT "unknown")
endif()
if(VIEWCAM_GIT_HASH)
    set(VIEWCAM_GIT_SHA "${VIEWCAM_GIT_HASH}")
else()
    set(VIEWCAM_GIT_SHA "unknown")
endif()
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# 3. Read Spdlog Version cleanly if pkg-config found it
if(SPDLOG_VERSION)
    set(SPDLOG_VERSION_STR ${SPDLOG_VERSION})
else()
    set(SPDLOG_VERSION_STR "1.15.1 (FetchContent)")
endif()

# ── Find Dependencies ──────────────────────────────────────────
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Qml Quick Network Svg LinguistTools)

# OpenSSL — Ed25519 detached-signature verification for the self-updater.
# Requires >= 1.1.1 (EVP_PKEY_ED25519 / one-shot EVP_DigestVerify). Already
# present on this system (3.x) and pulled in transitively by FFmpeg on most
# platforms; we link it explicitly so the dependency is not implicit.
find_package(OpenSSL 1.1.1 REQUIRED)

qt_standard_project_setup(REQUIRES 6.5)

# ── Generated metadata header (single source of truth) ─────────
# Configured after find_package so Qt6_VERSION is known.
set(VIEWCAM_QT_VERSION "${Qt6_VERSION}")
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ViewCamConfig.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/ViewCamConfig.h
    @ONLY)

# spdlog: pkg-config on Linux, find_package/FetchContent on Windows
if(UNIX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SPDLOG REQUIRED spdlog)
else()
    find_package(spdlog CONFIG QUIET)
    if(NOT spdlog_FOUND)
        include(FetchContent)
        FetchContent_Declare(spdlog
            GIT_REPOSITORY https://github.com/gabime/spdlog.git
            GIT_TAG        v1.15.1
            GIT_SHALLOW    TRUE
        )
        FetchContent_MakeAvailable(spdlog)
    endif()
endif()

# ── GPU compute backends (optional, gated) ────────────────────
# Abstracted behind GpuBackend (see design/GPU_ABSTRACTION_BRIEF.md): CudaBackend
# (NVIDIA), VulkanComputeBackend (AMD/Intel/portable), CpuBackend (fallback).
# Runtime policy: NVIDIA -> CUDA, else Vulkan compute, else CPU.
#   Disable CUDA:   cmake -B build -DVIEWCAM_ENABLE_CUDA=OFF
#   Disable Vulkan: cmake -B build -DVIEWCAM_ENABLE_VULKAN_COMPUTE=OFF
# The app builds and runs with any combination (CPU fallback always works).
find_package(CUDAToolkit QUIET)
option(VIEWCAM_ENABLE_CUDA "Enable CUDA GPU compute (NVIDIA)" ${CUDAToolkit_FOUND})
set(VIEWCAM_HAVE_CUDA OFF)
if(VIEWCAM_ENABLE_CUDA AND CUDAToolkit_FOUND)
    enable_language(CUDA)
    # enable_language seeds CMAKE_CUDA_ARCHITECTURES with a compiler default, so
    # set our portable fatbin list unconditionally (Turing→Ada; 89 = RTX 4050).
    set(CMAKE_CUDA_ARCHITECTURES "75;86;89")
    set(VIEWCAM_HAVE_CUDA ON)
    message(STATUS "CUDA enabled (Toolkit ${CUDAToolkit_VERSION}, arch ${CMAKE_CUDA_ARCHITECTURES})")
else()
    message(STATUS "CUDA disabled (VIEWCAM_ENABLE_CUDA=OFF or CUDA Toolkit not found)")
endif()

find_package(Vulkan QUIET)
option(VIEWCAM_ENABLE_VULKAN_COMPUTE "Enable Vulkan compute backend (portable)" ${Vulkan_FOUND})
set(VIEWCAM_HAVE_VULKAN OFF)
if(VIEWCAM_ENABLE_VULKAN_COMPUTE AND Vulkan_FOUND)
    set(VIEWCAM_HAVE_VULKAN ON)
    message(STATUS "Vulkan compute enabled (${Vulkan_LIBRARIES})")
    # The proof-of-life compute shader is precompiled to embedded SPIR-V
    # (include/gpu/ProofComputeSpv.h). Regenerate after editing the GLSL:
    #   glslc src/gpu/shaders/proof.comp -o /tmp/proof.spv  (then re-embed)
else()
    message(STATUS "Vulkan compute disabled (option OFF or Vulkan not found)")
endif()

# ── Vendored miniz (zip read) for the self-updater ────────────
# Single-file public-domain/MIT unzip (third_party/miniz/LICENSE). Used by the
# shared InstallLayout to extract the .zip update package on BOTH platforms, so
# the app and the vc-updater helper share one dependency-free extraction path.
add_library(vc_miniz STATIC third_party/miniz/miniz.c)
target_include_directories(vc_miniz PUBLIC ${CMAKE_SOURCE_DIR}/third_party/miniz)
set_target_properties(vc_miniz PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ── Shared install-layout helper (app + vc-updater) ───────────
# QtCore + miniz only; no Gui/Qml so the standalone helper can reuse it.
add_library(vc_updater_core STATIC
    src/updater/InstallLayout.cpp
    include/updater/InstallLayout.h)
target_include_directories(vc_updater_core PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(vc_updater_core PUBLIC Qt6::Core vc_miniz)
set_target_properties(vc_updater_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ── Sources (backend + viewmodels, no widget UI) ──────────────
set(SOURCES
    src/main.cpp
    $<$<PLATFORM_ID:Windows>:${CMAKE_CURRENT_SOURCE_DIR}/resources/viewcam.rc>
    src/core/Settings.cpp
    src/core/Logger.cpp
    src/core/QmlDevMode.cpp
    src/core/FramePipeline.cpp
    src/network/StreamReceiver.cpp
    src/network/DeviceDiscovery.cpp
    src/network/FrameDecoder.cpp
    src/network/H264Decoder.cpp
    src/network/AudioChannel.cpp
    src/audio/VirtualMicSink.cpp
    src/audio/SystemAudioCapture.cpp
    src/audio/AudioEncoder.cpp
    src/audio/AudioDecoder.cpp
    src/gpu/GpuBackendFactory.cpp
    src/gpu/CudaBackend.cpp
    src/gpu/VulkanComputeBackend.cpp
    src/updater/UpdateChecker.cpp
    src/analytics/Analytics.cpp
    src/analytics/AnalyticsClient.cpp
    src/analytics/EventQueue.cpp
)

set(HEADERS
    include/core/Settings.h
    include/core/FrameData.h
    include/core/Logger.h
    include/core/QmlDevMode.h
    include/core/FramePipeline.h
    include/network/StreamReceiver.h
    include/network/DeviceDiscovery.h
    include/network/FrameDecoder.h
    include/network/H264Decoder.h
    include/network/AudioChannel.h
    include/audio/VirtualMicSink.h
    include/audio/SystemAudioCapture.h
    include/audio/AudioEncoder.h
    include/audio/AudioDecoder.h
    include/gpu/GpuBackend.h
    include/gpu/GpuFrameFilter.h
    include/gpu/CpuBackend.h
    include/gpu/CudaBackend.h
    include/gpu/VulkanComputeBackend.h
    include/updater/UpdateChecker.h
    include/analytics/Analytics.h
    include/analytics/AnalyticsClient.h
    include/analytics/AnalyticsEvent.h
    include/analytics/EventQueue.h
)

# The CUDA proof-of-life kernel is compiled by nvcc only when CUDA is enabled.
if(VIEWCAM_HAVE_CUDA)
    list(APPEND SOURCES src/gpu/CudaProof.cu)
endif()

# ── Virtual Camera (platform-specific) ───────────────────────
if(LINUX)
    list(APPEND SOURCES src/virtualcam/linux/V4L2LoopbackWriter.cpp)
    list(APPEND HEADERS include/virtualcam/V4L2LoopbackWriter.h)
elseif(WIN32)
    list(APPEND SOURCES src/virtualcam/windows/DirectShowVirtualCam.cpp
                        src/virtualcam/windows/FilterRegistrar.cpp
                        src/virtualcam/windows/MFVirtualCamManager.cpp
                        src/network/windows/FirewallGuard.cpp)
    list(APPEND HEADERS include/virtualcam/DirectShowVirtualCam.h
                        include/virtualcam/SharedFrameProtocol.h
                        include/virtualcam/FilterRegistrar.h
                        include/virtualcam/MFVirtualCamDefs.h
                        src/virtualcam/windows/MFVirtualCamManager.h
                        include/network/FirewallGuard.h)
endif()

# ── Build ──────────────────────────────────────────────────────
qt_add_executable(${PROJECT_NAME} ${SOURCES} ${HEADERS})

# Release on Windows: no console window when double-clicked.
# When launched from a terminal, main.cpp calls AttachConsole so stdout still works.
if(WIN32)
    set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE $<CONFIG:Release>)
endif()

# ── QML module: ViewModels (QML_ELEMENT) + QML UI + assets ───
set(VIEWCAM_QML_FILES
    qml/Main.qml
    qml/AppContent.qml
    qml/Theme.qml
    qml/components/Monogram.qml
    qml/components/VcBadge.qml
    qml/components/VcButton.qml
    qml/components/VcProBadge.qml
    qml/components/VcProGateDialog.qml
    qml/components/VcCard.qml
    qml/components/VcDeviceCard.qml
    qml/components/VcDeviceRow.qml
    qml/components/VcIcon.qml
    qml/components/VcIconButton.qml
    qml/components/VcIpBox.qml
    qml/components/VcMeter.qml
    qml/components/VcNavItem.qml
    qml/components/VcOptRow.qml
    qml/components/VcPhoneGlyph.qml
    qml/components/VcSeg.qml
    qml/components/VcSettingRow.qml
    qml/components/VcSlider.qml
    qml/components/VcStatRow.qml
    qml/components/VcToggle.qml
    qml/components/VcTooltip.qml
    qml/screens/AppShell.qml
    qml/screens/Launcher.qml
    qml/screens/LiveView.qml
    qml/screens/RightPanel.qml
    qml/screens/Sidebar.qml
    qml/screens/SourcesPage.qml
    qml/screens/SettingsPage.qml
    qml/screens/UpdateScreen.qml
    qml/screens/UpdateBanner.qml
)

file(GLOB VIEWCAM_ICON_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} resources/icons/*.svg)

# Singleton QML components (need the "singleton" keyword in the qmldir)
set(VIEWCAM_QML_SINGLETONS Theme)

# Fonts/images bundled next to the qml inside the external blob
set(VIEWCAM_ASSET_FILES
    resources/images/Logo.svg
    resources/fonts/Geist-Regular.ttf
    resources/fonts/Geist-Medium.ttf
    resources/fonts/Geist-SemiBold.ttf
    resources/fonts/Geist-Bold.ttf
    resources/fonts/GeistMono-Regular.ttf
    resources/fonts/GeistMono-Medium.ttf
    ${VIEWCAM_ICON_FILES}
)

# Register ONLY the C++ QML_ELEMENT types into the executable. We deliberately
# pass NO QML_FILES / RESOURCES and NO_GENERATE_QMLDIR, so nothing UI-facing is
# embedded in the binary. The qml, qmldir, assets and translations all ship in
# the external, opaque viewcam.rcc (built below) and are registered at startup.
qt_add_qml_module(${PROJECT_NAME}
    URI ViewCam.Studio
    VERSION 1.0
    NO_GENERATE_QMLDIR
    SOURCES
        include/viewmodels/AppInfo.h
        src/viewmodels/AppInfo.cpp
        include/viewmodels/AppController.h
        src/viewmodels/AppController.cpp
        include/viewmodels/ConnectionViewModel.h
        src/viewmodels/ConnectionViewModel.cpp
        include/viewmodels/CameraControlViewModel.h
        src/viewmodels/CameraControlViewModel.cpp
        include/viewmodels/AudioViewModel.h
        src/viewmodels/AudioViewModel.cpp
        include/viewmodels/DeviceListModel.h
        src/viewmodels/DeviceListModel.cpp
        include/viewmodels/FrameView.h
        src/viewmodels/FrameView.cpp
        include/viewmodels/SettingsViewModel.h
        src/viewmodels/SettingsViewModel.cpp
        include/viewmodels/VirtualCamViewModel.h
        src/viewmodels/VirtualCamViewModel.cpp
        include/updater/UpdateChecker.h
        src/updater/UpdateChecker.cpp
)

# ── External opaque resource bundle: bin/viewcam.rcc ──────────
# Built with `rcc --binary`, registered at runtime via QResource. Layout:
#   /qt/qml/ViewCam/Studio/   qmldir + every *.qml + fonts/images/icons
#   /i18n/                    compiled *.qm translation catalogs
# Nothing below is compiled into the executable.
include(ViewCamBundle)
viewcam_build_bundle()

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    # qmltyperegistrations includes QML_ELEMENT headers by basename
    ${CMAKE_SOURCE_DIR}/include/viewmodels
    ${CMAKE_SOURCE_DIR}/include/updater
    ${CMAKE_CURRENT_BINARY_DIR}/generated   # ViewCamConfig.h
    ${CMAKE_CURRENT_BINARY_DIR}
    # MFVirtualCamManager.h lives next to its .cpp (not in public include/)
    $<$<PLATFORM_ID:Windows>:${CMAKE_SOURCE_DIR}/src/virtualcam/windows>
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::Network
    Qt6::Svg
    OpenSSL::Crypto
    vc_updater_core
)

if(UNIX AND SPDLOG_FOUND)
    target_include_directories(${PROJECT_NAME} PRIVATE ${SPDLOG_INCLUDE_DIRS})
    target_link_libraries(${PROJECT_NAME} PRIVATE ${SPDLOG_LIBRARIES})
else()
    target_link_libraries(${PROJECT_NAME} PRIVATE spdlog::spdlog)
endif()

# ── PipeWire (OPTIONAL, Linux): native "ViewCam Microphone" source node ──────
# Found → the virtual mic is a first-class pw_stream (lowest latency, crash-
# safe). Not found (or no daemon at runtime) → pactl module-pipe-source
# fallback, which also covers pure-PulseAudio systems.
if(LINUX)
    if(NOT PkgConfig_FOUND)
        find_package(PkgConfig QUIET)
    endif()
    if(PkgConfig_FOUND)
        pkg_check_modules(VC_PIPEWIRE IMPORTED_TARGET libpipewire-0.3)
    endif()
    if(VC_PIPEWIRE_FOUND)
        target_link_libraries(${PROJECT_NAME} PRIVATE PkgConfig::VC_PIPEWIRE)
        target_compile_definitions(${PROJECT_NAME} PRIVATE VIEWCAM_HAVE_PIPEWIRE)
        message(STATUS "ViewCam: libpipewire found — native virtual mic ENABLED")
    else()
        message(STATUS "ViewCam: libpipewire NOT found — pactl pipe-source fallback")
    endif()
endif()

# ── FFmpeg (OPTIONAL): H264 decode for the phone's hardware encoder ──────────
# Found → the desktop advertises "h264" to phones and decodes format=1 frames.
# Not found → build stays MJPEG-only and fully functional (phones fall back
# automatically). Windows: install FFmpeg dev libs + pkgconf, or vcpkg
# (ffmpeg[avcodec,swscale]) with CMAKE_TOOLCHAIN_FILE; until then Windows
# builds simply ship without H264.
if(NOT PkgConfig_FOUND)
    find_package(PkgConfig QUIET)
endif()
if(PkgConfig_FOUND)
    pkg_check_modules(VC_FFMPEG IMPORTED_TARGET libavcodec libavutil libswscale)
endif()
if(VC_FFMPEG_FOUND)
    target_link_libraries(${PROJECT_NAME} PRIVATE PkgConfig::VC_FFMPEG)
    target_compile_definitions(${PROJECT_NAME} PRIVATE VIEWCAM_HAVE_FFMPEG)
    message(STATUS "ViewCam: FFmpeg found — H264 decode ENABLED")
else()
    message(STATUS "ViewCam: FFmpeg not found — H264 decode disabled (MJPEG only)")
endif()

# ── QML hot-reload (Debug only) ───────────────────────────────
# VIEWCAM_HOT_RELOAD activates QmlDevMode in QmlDevMode.cpp. The source
# qml/ directory is baked in as an absolute path at configure time so no
# env var is needed — just build Debug and live edits reload instantly.
# To use a different source dir at runtime, set VIEWCAM_QML_DIR env.
get_property(_vc_multiConfig GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_vc_multiConfig)
    # Multi-config generators (VS, Xcode): CMAKE_BUILD_TYPE is meaningless here.
    # Bake the path unconditionally (used only inside #ifdef VIEWCAM_HOT_RELOAD in
    # QmlDevMode.cpp, so it has zero overhead in Release). Gate the reload flag itself
    # per-config via a generator expression.
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        VIEWCAM_QML_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml")
    set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY COMPILE_DEFINITIONS
        $<$<CONFIG:Debug>:VIEWCAM_HOT_RELOAD>
        $<$<CONFIG:Debug>:VIEWCAM_DEBUG>)
    message(STATUS "QML hot-reload: per-config (Debug=ENABLED, Release=disabled)")
elseif(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        VIEWCAM_HOT_RELOAD
        VIEWCAM_DEBUG
        VIEWCAM_QML_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml")
    message(STATUS "QML hot-reload: ENABLED (Debug build, source: ${CMAKE_CURRENT_SOURCE_DIR}/qml)")
else()
    message(STATUS "QML hot-reload: disabled (${CMAKE_BUILD_TYPE} build)")
endif()

# GPU backends: compile-define gate + runtime lib per backend. All CUDA/Vulkan
# code is behind #ifdef VIEWCAM_HAVE_CUDA / VIEWCAM_HAVE_VULKAN, so these are the
# only places the dependencies appear.
if(VIEWCAM_HAVE_CUDA)
    target_compile_definitions(${PROJECT_NAME} PRIVATE VIEWCAM_HAVE_CUDA)
    target_link_libraries(${PROJECT_NAME} PRIVATE CUDA::cudart)
endif()
if(VIEWCAM_HAVE_VULKAN)
    target_compile_definitions(${PROJECT_NAME} PRIVATE VIEWCAM_HAVE_VULKAN)
    target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Vulkan)
endif()

if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE advapi32 shell32 mfplat mfuuid ole32 oleaut32)
endif()

# ── Deploy (portable bin/ directory) ──────────────────────────
# Shipped layout: bin/ViewCam (exe) + bin/viewcam.rcc (opaque UI+i18n blob)
# + Qt runtime (lib/, plugins/, qml/ for the Qt-provided imports only).
set(DEPLOY_DIR "${CMAKE_SOURCE_DIR}/bin" CACHE PATH "Deployment output directory (overridable via -DDEPLOY_DIR=...)")

# Copy the external resource bundle next to the executable.
# Attached to BOTH the rcc target and the binary so it runs whenever the rcc
# is regenerated (QML-only changes don't relink the C++ binary).
add_custom_command(TARGET viewcam_rcc POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${VIEWCAM_RCC_FILE}" "${DEPLOY_DIR}/viewcam.rcc"
    COMMENT "Deploying viewcam.rcc to bin/ (rcc target)")
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${VIEWCAM_RCC_FILE}" "${DEPLOY_DIR}/viewcam.rcc"
    COMMENT "Deploying viewcam.rcc next to the executable")

if(WIN32)
    # ── Windows Deployment ────────────────────────────────────
    set_target_properties(${PROJECT_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${DEPLOY_DIR}"
    )

    get_target_property(_qt_qmake_loc Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_qt_bin_dir "${_qt_qmake_loc}" DIRECTORY)
    find_program(WINDEPLOYQT_EXECUTABLE NAMES windeployqt6 windeployqt
        HINTS "${_qt_bin_dir}"
    )

    if(WINDEPLOYQT_EXECUTABLE)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND "${WINDEPLOYQT_EXECUTABLE}" --qmldir "${CMAKE_SOURCE_DIR}/qml" "$<TARGET_FILE:${PROJECT_NAME}>"
            WORKING_DIRECTORY "${DEPLOY_DIR}"
            COMMENT "Running windeployqt to deploy Qt DLLs + QML imports..."
        )
    else()
        message(WARNING "windeployqt not found — Qt DLLs will NOT be copied automatically.")
    endif()

    # Ship the FFmpeg runtime next to the exe (windeployqt knows nothing about
    # it). LGPL-shared build only — dynamic linking keeps the proprietary app
    # compliant. avcodec pulls in avutil + swresample; swscale is linked
    # directly for the color-space conversion.
    if(VC_FFMPEG_FOUND)
        pkg_get_variable(_vc_ffmpeg_prefix libavcodec prefix)
        file(GLOB _vc_ffmpeg_dlls
            "${_vc_ffmpeg_prefix}/bin/avcodec-*.dll"
            "${_vc_ffmpeg_prefix}/bin/avutil-*.dll"
            "${_vc_ffmpeg_prefix}/bin/swscale-*.dll"
            "${_vc_ffmpeg_prefix}/bin/swresample-*.dll")
        if(_vc_ffmpeg_dlls)
            add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${_vc_ffmpeg_dlls} "${DEPLOY_DIR}"
                COMMENT "Deploying FFmpeg runtime DLLs (H264 decode)")
        else()
            message(WARNING "FFmpeg found but no runtime DLLs under ${_vc_ffmpeg_prefix}/bin — H264 will fail to load at runtime.")
        endif()
    endif()

else()
    # ── Linux Deployment ──────────────────────────────────────
    set(DEPLOY_LIB_DIR "${DEPLOY_DIR}/lib")
    set(DEPLOY_PLUGINS_DIR "${DEPLOY_DIR}/plugins/platforms")
    set(DEPLOY_QML_DIR "${DEPLOY_DIR}/qml")

    set_target_properties(${PROJECT_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${DEPLOY_DIR}"
    )

    # Resolve Qt library and plugin paths
    get_target_property(_qt_core_loc Qt6::Core LOCATION)
    get_filename_component(QT_LIB_DIR "${_qt_core_loc}" DIRECTORY)
    find_path(QT_PLUGINS_DIR NAMES platforms
        PATHS
            "${QT_LIB_DIR}/../plugins"
            "${QT_LIB_DIR}/qt6/plugins"
            "${QT_LIB_DIR}/qt/plugins"
        NO_DEFAULT_PATH
    )
    find_path(QT_QML_DIR NAMES QtQuick
        PATHS
            "${QT_LIB_DIR}/../qml"
            "${QT_LIB_DIR}/qt6/qml"
            "${QT_LIB_DIR}/qt/qml"
        NO_DEFAULT_PATH
    )

    # Resolve spdlog/fmt library paths
    pkg_get_variable(SPDLOG_LIBDIR spdlog libdir)

    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_LIB_DIR}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_PLUGINS_DIR}"

        # Copy Qt shared libraries (QML/Quick stack, no Widgets)
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${QT_LIB_DIR}/libQt6Core.so.6"
            "${QT_LIB_DIR}/libQt6Gui.so.6"
            "${QT_LIB_DIR}/libQt6Qml.so.6"
            "${QT_LIB_DIR}/libQt6QmlMeta.so.6"
            "${QT_LIB_DIR}/libQt6QmlModels.so.6"
            "${QT_LIB_DIR}/libQt6QmlWorkerScript.so.6"
            "${QT_LIB_DIR}/libQt6Quick.so.6"
            "${QT_LIB_DIR}/libQt6QuickEffects.so.6"
            "${QT_LIB_DIR}/libQt6OpenGL.so.6"
            "${QT_LIB_DIR}/libQt6Network.so.6"
            "${QT_LIB_DIR}/libQt6DBus.so.6"
            "${QT_LIB_DIR}/libQt6Svg.so.6"
            "${DEPLOY_LIB_DIR}"

        # Copy spdlog + fmt shared libraries
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SPDLOG_LIBDIR}/libspdlog.so"
            "${SPDLOG_LIBDIR}/libfmt.so"
            "${DEPLOY_LIB_DIR}"

        COMMENT "Deploying shared libraries to bin/lib/"
    )

    # Copy QML import dirs needed at runtime (QtQuick base + Effects, QtQml)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DEPLOY_QML_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${QT_QML_DIR}/QtQml" "${DEPLOY_QML_DIR}/QtQml"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${QT_QML_DIR}/QtQuick" "${DEPLOY_QML_DIR}/QtQuick"
        COMMENT "Deploying QML imports to bin/qml/"
    )

    # Copy Qt platform plugins (safe — skips missing ones)
    set(_qt_platform_plugins libqxcb.so libqwayland.so)
    foreach(_plugin ${_qt_platform_plugins})
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                -Dsrc=${QT_PLUGINS_DIR}/platforms/${_plugin}
                -Ddst=${DEPLOY_PLUGINS_DIR}
                -P ${CMAKE_SOURCE_DIR}/cmake/copy_if_exists.cmake
            COMMENT "Copying platform plugin ${_plugin} (if present)"
        )
    endforeach()

    # Copy GL + Wayland integration plugins. WITHOUT xcbglintegrations the bundled
    # Qt cannot create an OpenGL context on X11/XWayland ("neither GLX nor EGL are
    # enabled") and Qt Quick aborts ("Failed to create RHI"). The wayland-* dirs let
    # it run as a native Wayland client instead of falling back to xcb. tls is
    # required for HTTPS (update checks fail without it).
    set(_qt_integration_plugin_dirs
        tls
        xcbglintegrations
        wayland-shell-integration
        wayland-graphics-integration-client
        wayland-decoration-client)
    foreach(_pdir ${_qt_integration_plugin_dirs})
        if(EXISTS "${QT_PLUGINS_DIR}/${_pdir}")
            add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${QT_PLUGINS_DIR}/${_pdir}" "${DEPLOY_DIR}/plugins/${_pdir}"
                COMMENT "Copying Qt integration plugin dir ${_pdir}")
        endif()
    endforeach()

    # Copy the Qt image-format plugins. These are runtime-loaded by QImage /
    # QImageReader; the deployed app sees ONLY what's bundled here. SVG is needed
    # for icons, and JPEG (libqjpeg.so) is REQUIRED to decode the phone's incoming
    # MJPEG video frames — without it QImage::loadFromData(...,"JPEG") fails on
    # every frame and the live preview stays blank. Copy the whole directory so we
    # don't have to enumerate (and silently miss) individual format plugins.
    set(DEPLOY_IMAGEFORMATS_DIR "${DEPLOY_DIR}/plugins/imageformats")
    if(EXISTS "${QT_PLUGINS_DIR}/imageformats")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${QT_PLUGINS_DIR}/imageformats" "${DEPLOY_IMAGEFORMATS_DIR}"
            COMMENT "Copying Qt image-format plugins (SVG icons + JPEG video decode)"
        )
    endif()

    # Ship the FFmpeg runtime next to lib/ (mirrors the Windows DLL bundling
    # above — "windeployqt/the distro knows nothing about it"). System FFmpeg
    # is NOT ABI-stable across a distro's own package upgrades: its SONAME
    # bumps on every major release (e.g. libavcodec.so.62 -> .so.63 going
    # from FFmpeg 8 to 9), which breaks an already-installed ViewCam the
    # moment the system package updates out from under it. Bundle exactly
    # what this binary resolved against at build time via ldd, rather than
    # depending on the system copy staying put. LGPL-shared build only —
    # dynamic linking (not static) keeps the proprietary app compliant.
    if(VC_FFMPEG_FOUND)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                -DTARGET_BIN=$<TARGET_FILE:${PROJECT_NAME}>
                -DDEST_DIR=${DEPLOY_LIB_DIR}
                -DNAME_PATTERNS=avcodec,avutil,swscale,swresample
                -P ${CMAKE_SOURCE_DIR}/cmake/copy_needed_libs.cmake
            COMMENT "Bundling FFmpeg runtime libraries (H264 decode) into bin/lib/"
        )
    endif()

    # Must run AFTER every plugin/QML copy above: bundles each Qt module that
    # anything in the deployed tree links against (see the script for why).
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DTARGET_BIN=$<TARGET_FILE:${PROJECT_NAME}>
            -DDEPLOY_DIR=${DEPLOY_DIR}
            -DDEST_DIR=${DEPLOY_LIB_DIR}
            -P ${CMAKE_SOURCE_DIR}/cmake/bundle_qt_closure.cmake
        COMMENT "Bundling Qt dependency closure of plugins/QML into bin/lib/"
    )

    # Generate launcher script at configure time
    file(WRITE "${DEPLOY_DIR}/viewcam.sh"
[=[#!/bin/bash
# ViewCam launcher — sets up library paths for portable deployment
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
export LD_LIBRARY_PATH="$SCRIPT_DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$SCRIPT_DIR/plugins"
export QML_IMPORT_PATH="$SCRIPT_DIR/qml"
exec "$SCRIPT_DIR/ViewCam" "$@"
]=])
    file(CHMOD "${DEPLOY_DIR}/viewcam.sh"
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
                    GROUP_READ GROUP_EXECUTE
                    WORLD_READ WORLD_EXECUTE
    )
endif()

# Translations are compiled (.ts -> .qm) and bundled into viewcam.rcc by
# cmake/ViewCamBundle.cmake — no loose .qm are shipped. Refresh catalogs with:
#   cmake --build build --target viewcam_lupdate

# ── DirectShow Virtual Camera Filter DLL (Windows only) ──────
if(WIN32)
    add_library(ViewCamFilter SHARED
        src/virtualcam/windows/filter/VcamFilter.cpp
        src/virtualcam/windows/filter/VcamFilter.def
    )

    target_include_directories(ViewCamFilter PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/src/virtualcam/windows/filter
    )

    target_link_libraries(ViewCamFilter PRIVATE
        strmiids
        ole32
        oleaut32
        uuid
        advapi32
    )

    set_target_properties(ViewCamFilter PROPERTIES
        PREFIX ""                          # GCC adds "lib" by default; strip it so the DLL is ViewCamFilter.dll
        RUNTIME_OUTPUT_DIRECTORY "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${DEPLOY_DIR}"
    )
endif()

# ── MF Virtual Camera Source DLL (Windows 11 virtual camera API) ──────────────
if(WIN32)
    add_library(ViewCamMFSource SHARED
        src/virtualcam/windows/VcamMFSource.cpp
        src/virtualcam/windows/VcamMFSource.def
    )

    target_include_directories(ViewCamMFSource PRIVATE
        ${CMAKE_SOURCE_DIR}/include
    )

    target_link_libraries(ViewCamMFSource PRIVATE
        mfplat
        mfuuid
        ole32
        oleaut32
        uuid
        advapi32
    )

    # Static-link libgcc and libstdc++ so the DLL has no MSYS2 runtime
    # dependencies — the Windows Frame Server broker loads this DLL in a
    # separate process and won't find MSYS2 DLLs in its search path.
    # GCC only — MSVC uses /MT[d] via CMAKE_MSVC_RUNTIME_LIBRARY.
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
        target_link_options(ViewCamMFSource PRIVATE -static-libgcc -static-libstdc++)
    endif()

    set_target_properties(ViewCamMFSource PROPERTIES
        PREFIX ""
        RUNTIME_OUTPUT_DIRECTORY "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${DEPLOY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${DEPLOY_DIR}"
    )
endif()

# ── Connectivity self-test (Linux) ───────────────────────────
# Single-process end-to-end proof of the discovery/stream path. Reuses the
# real Desktop network + virtualcam sources. Build+run:
#   cmake --build build --target vc_proto_selftest && build/vc_proto_selftest
if(LINUX)
    add_executable(vc_proto_selftest
        tools/proto_selftest.cpp
        src/network/DeviceDiscovery.cpp   include/network/DeviceDiscovery.h
        src/network/StreamReceiver.cpp    include/network/StreamReceiver.h
        src/network/FrameDecoder.cpp      include/network/FrameDecoder.h
        src/virtualcam/linux/V4L2LoopbackWriter.cpp include/virtualcam/V4L2LoopbackWriter.h
        src/core/Logger.cpp
        # StreamReceiver and V4L2LoopbackWriter report funnel events, so the
        # selftest needs the analytics subsystem to link. Analytics no-ops
        # without init(), so this proof-of-path binary sends nothing.
        src/analytics/Analytics.cpp       include/analytics/Analytics.h
        src/analytics/AnalyticsClient.cpp include/analytics/AnalyticsClient.h
        src/analytics/EventQueue.cpp      include/analytics/EventQueue.h
    )
    target_include_directories(vc_proto_selftest PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_link_libraries(vc_proto_selftest PRIVATE
        Qt6::Core Qt6::Gui Qt6::Network)
    if(UNIX AND SPDLOG_FOUND)
        target_include_directories(vc_proto_selftest PRIVATE ${SPDLOG_INCLUDE_DIRS})
        target_link_libraries(vc_proto_selftest PRIVATE ${SPDLOG_LIBRARIES})
    else()
        target_link_libraries(vc_proto_selftest PRIVATE spdlog::spdlog)
    endif()
endif()

# ── Analytics unit tests ─────────────────────────────────────
# Pure-logic coverage for the analytics subsystem (serialisation, queue
# eviction/persistence, payload shape, privacy guarantees). Build+run:
#   cmake --build build --target vc_analytics_selftest && build/vc_analytics_selftest
# Skipped entirely when Qt6::Test is not installed, so it can never break a
# release build on a machine without the test module.
find_package(Qt6 QUIET COMPONENTS Test)
if(Qt6Test_FOUND)
    add_executable(vc_analytics_selftest
        tools/analytics_selftest.cpp
        include/analytics/AnalyticsEvent.h
        src/analytics/EventQueue.cpp      include/analytics/EventQueue.h
        src/analytics/AnalyticsClient.cpp include/analytics/AnalyticsClient.h
        src/analytics/Analytics.cpp       include/analytics/Analytics.h
        src/core/Logger.cpp
    )
    target_include_directories(vc_analytics_selftest PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_link_libraries(vc_analytics_selftest PRIVATE
        Qt6::Core Qt6::Network Qt6::Test)
    if(UNIX AND SPDLOG_FOUND)
        target_include_directories(vc_analytics_selftest PRIVATE ${SPDLOG_INCLUDE_DIRS})
        target_link_libraries(vc_analytics_selftest PRIVATE ${SPDLOG_LIBRARIES})
    else()
        target_link_libraries(vc_analytics_selftest PRIVATE spdlog::spdlog)
    endif()
endif()

# ── vc-updater helper (standalone, QtCore only) ───────────────
# Lives at the install ROOT (bin/ in the dev deploy), NOT inside a version dir,
# so it can atomically swap current/ and roll back. No Gui/Qml linkage.
add_executable(vc-updater src/updater/helper/vc_updater_main.cpp)
target_link_libraries(vc-updater PRIVATE Qt6::Core vc_updater_core)
set_target_properties(vc-updater PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${DEPLOY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${DEPLOY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${DEPLOY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${DEPLOY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${DEPLOY_DIR}"
)

# ── Install ────────────────────────────────────────────────────
install(TARGETS ${PROJECT_NAME} DESTINATION bin)
install(TARGETS vc-updater DESTINATION .)

# ── Release packaging (full-folder update archive) ─────────────
# Produces dist/ViewCam-<VERSION>-<platform>.zip whose ROOT entries are the
# deployed bin/ contents (exe + viewcam.rcc + vc-updater + lib/plugins/qml) —
# exactly what the client extracts into versions/<ver>/. Standardized on .zip
# for BOTH platforms (client extracts via vendored miniz). Sign it + emit the
# manifest with scripts/release.sh afterwards.
#
#   cmake --build <build> --target ViewCam vc-updater   # deploy bin/ first
#   cmake --build <build> --target viewcam_package       # -> dist/<zip>
#
# Platform tag derives from the build HOST: linux-x86_64 / win-x64.
set(VIEWCAM_DIST_DIR "${CMAKE_SOURCE_DIR}/dist")
if(WIN32)
    set(VIEWCAM_PKG_PLATFORM "win-x64")
else()
    set(VIEWCAM_PKG_PLATFORM "linux-x86_64")
endif()

add_custom_target(viewcam_package
    COMMAND ${CMAKE_COMMAND}
        -DDEPLOY_DIR=${DEPLOY_DIR}
        -DDIST_DIR=${VIEWCAM_DIST_DIR}
        -DVERSION=${PROJECT_VERSION}
        -DPLATFORM=${VIEWCAM_PKG_PLATFORM}
        -P ${CMAKE_SOURCE_DIR}/cmake/Package.cmake
    DEPENDS ${PROJECT_NAME} vc-updater
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    COMMENT "Packaging ViewCam-${PROJECT_VERSION}-${VIEWCAM_PKG_PLATFORM}.zip into dist/"
    VERBATIM
    USES_TERMINAL
)
