# Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md
cmake_minimum_required(VERSION 3.20)

if (POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:EditAndContinue>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake/Modules/")

project(SpaceSync)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The Vulkan validation layer adds extra reporting that also surfaces validation    
# issues originating from external sources (e.g. SteamVR). Defaults on.
option(ENABLE_VULKAN_VALIDATION "Enable Vulkan validation layers" OFF)

set(SPACESYNC_VERSION "dev" CACHE STRING "Version shown in the app and the driver log, set by build.bat")
set_source_files_properties(
    "src/overlay/UserInterface.cpp"
    "src/driver/ServerTrackedDeviceProvider.cpp"
    PROPERTIES COMPILE_DEFINITIONS "SPACESYNC_VERSION=\"${SPACESYNC_VERSION}\""
)

set(OpenVR_ROOT ${CMAKE_SOURCE_DIR}/3rdparty/OpenVR)

find_package(OpenVR REQUIRED)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Include rest of the CMake bindings
add_subdirectory(3rdparty)

message(STATUS "ENABLE_VULKAN_VALIDATION = ${ENABLE_VULKAN_VALIDATION}")

add_executable(SpaceSync
    "src/overlay/Main.cpp"
    "src/overlay/VulkanRenderer.cpp"
    "src/overlay/ImGuiWindow.cpp"
    "src/overlay/Calibration.cpp"
    "src/overlay/Configuration.cpp"
    "src/overlay/IPCClient.cpp"
    "src/overlay/UserInterface.cpp"
    "src/overlay/Theme.cpp"
    "src/overlay/Widgets.cpp"
    "src/overlay/TrackingPreview.cpp"
    "src/overlay/MotionPreview.cpp"
    "src/overlay/LogView.cpp"
    "src/overlay/Lighthouse.cpp"
    "src/overlay/Localization.cpp"
    "src/overlay/Sound.cpp"
    "src/overlay/EmbeddedFiles.cpp"
    "src/overlay/HeadsetSetup.cpp"
)

target_compile_features(SpaceSync PUBLIC cxx_std_20)

target_include_directories(SpaceSync
    PRIVATE
        "${CMAKE_SOURCE_DIR}/include/overlay"
        "${CMAKE_SOURCE_DIR}/include/shared"
        "${CMAKE_SOURCE_DIR}/include/driver"
)

target_compile_definitions(SpaceSync
    PRIVATE
        _HAS_DEPRECATED_NEGATORS=1
        _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS
)

if (ENABLE_VULKAN_VALIDATION)
    target_compile_definitions(SpaceSync PRIVATE ENABLE_VULKAN_VALIDATION)
endif()

if (MSVC)
    target_compile_options(SpaceSync PRIVATE /bigobj)
endif()

# Windows executable icon
if (WIN32)
    target_sources(SpaceSync PRIVATE "resources/winicon.rc")
endif()


target_link_libraries(SpaceSync
    PRIVATE
        OpenVR::API
        ImGui
        Eigen
        PicoJSON
)

if (WIN32)
    target_link_libraries(SpaceSync PRIVATE winmm windowsapp bcrypt cfgmgr32 urlmon shell32 ole32 dwmapi)
    set_target_properties(SpaceSync PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_options(SpaceSync PRIVATE "/ENTRY:mainCRTStartup")
    target_compile_options(SpaceSync PRIVATE "/utf-8")
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)
    find_package(ZLIB REQUIRED)
    find_package(Threads REQUIRED)
    target_sources(SpaceSync PRIVATE "src/overlay/Bluez.cpp")
    target_include_directories(SpaceSync PRIVATE "${CMAKE_SOURCE_DIR}/include/posix")
    target_link_libraries(SpaceSync PRIVATE PkgConfig::DBUS ZLIB::ZLIB Threads::Threads)
    # SteamVR starts both parts in its own container, which can have an older C++ library
    target_link_options(SpaceSync PRIVATE -static-libstdc++ -static-libgcc)
    set_target_properties(SpaceSync PROPERTIES BUILD_RPATH "$ORIGIN" BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN")
endif()

file(GLOB HEADSET_PROFILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/driver/profiles/*.cpp")

add_library(driver_spacesync SHARED
    "src/driver/Main.cpp"
    "src/driver/ServerTrackedDeviceProvider.cpp"
    "src/driver/IPCServer.cpp"
    "src/driver/InterfaceHookInjector.cpp"
    "src/driver/Hooking.cpp"
    "src/driver/Logging.cpp"
    "src/driver/TimingLog.cpp"
    "src/driver/KalmanFilter.cpp"
    "src/driver/CameraLink.cpp"
    "src/driver/CameraSolver.cpp"
    "src/driver/CameraSource.cpp"
    "src/driver/HeadsetProfile.cpp"
    "src/driver/WorldSolver.cpp"
    "src/driver/PimaxCameras.cpp"
    ${HEADSET_PROFILES}
)

target_compile_features(driver_spacesync PRIVATE cxx_std_20)

target_include_directories(driver_spacesync PRIVATE
    "${CMAKE_SOURCE_DIR}/include/driver"
    "${CMAKE_SOURCE_DIR}/include/shared"
    "${CMAKE_SOURCE_DIR}/App Module/Shared"
)

target_link_libraries(driver_spacesync PRIVATE
    OpenVR::Driver
    Monocypher
)

if (WIN32)
    target_link_libraries(driver_spacesync PRIVATE MinHook)
else()
    find_package(Threads REQUIRED)
    target_include_directories(driver_spacesync PRIVATE "${CMAKE_SOURCE_DIR}/include/posix")
    target_compile_options(driver_spacesync PRIVATE -fvisibility=hidden)
    target_link_libraries(driver_spacesync PRIVATE Threads::Threads)
    target_link_options(driver_spacesync PRIVATE -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -Wl,--no-undefined)
endif()

if (MSVC)
    target_link_options(driver_spacesync PRIVATE "/DELAYLOAD:ws2_32.dll" "/DELAYLOAD:iphlpapi.dll" "/DELAYLOAD:crypt32.dll" "/DELAYLOAD:bcrypt.dll" "/DELAYLOAD:mfplat.dll" "/DELAYLOAD:mf.dll" "/DELAYLOAD:mfreadwrite.dll" "/DELAYLOAD:setupapi.dll")
    target_link_libraries(driver_spacesync PRIVATE delayimp)
endif()

set_property(TARGET driver_spacesync PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
set_target_properties(driver_spacesync PROPERTIES PREFIX "")