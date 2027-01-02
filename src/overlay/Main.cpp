// SPDX-License-Identifier: AGPL-3.0-only
// Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#ifdef _WIN32
#include <Windows.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <direct.h>
#include <TlHelp32.h>
#else
#include "Folders.h"
#include <cstddef>
#include <cstring>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
extern char** environ;
#endif

#include <string>
#include <thread>
#include <chrono>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <filesystem>
#include <functional>

#include <picojson.h>

#include <imgui.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_vulkan.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_vulkan.h>

#include <openvr.h>

#include "VulkanRenderer.h"
#include "VulkanUtils.h"

#include "ImGuiWindow.h"

#include "VrOverlay.h"
#include "VrUtils.h"

#include "imgui_impl_openvr.h"

#include "Calibration.h"
#include "Configuration.h"
#include "UserInterface.h"
#include "Theme.h"
#include "Sound.h"
#include "Lighthouse.h"

static bool g_desktopPreview = false;
static bool g_desktopForced = false;
static bool g_handoverLaunch = false;
static bool g_handoverToVrInstance = false;
static bool g_shutdownScreen = false;
static bool g_exitStandbyDone = false;
static uint64_t g_shutdownStart = 0;
static uint64_t g_shutdownBudgetMs = 0;
static bool g_ticking = true;
static bool g_dashboardActive = false;

static void MarkExiting();

static lighthouse::Power ExitPowerMode()
{
    return CalCtx.dynamicPowerMode == 1 ? lighthouse::Power::Sleep : lighthouse::Power::Standby;
}

static void BeginClose()
{
    if (g_shutdownScreen)
        return;
    MarkExiting();
    size_t stationCount = lighthouse::Stations().size();
    if (!g_desktopForced && !g_handoverToVrInstance && CalCtx.basestationManagement && CalCtx.dynamicBasestationPower && stationCount > 0)
    {
        lighthouse::Note("close requested (X), showing power-down screen");
        g_shutdownScreen = true;
        g_shutdownStart = SDL_GetTicks();
        g_shutdownBudgetMs = (uint64_t)stationCount * 8000 + 5000;
        lighthouse::BeginPowerDownAll(ExitPowerMode());
    }
    else
    {
        lighthouse::Note("close requested (X), shutting down");
        g_ticking = false;
    }
}
#ifdef _WIN32
static HANDLE g_showWindowEvent = NULL;
static HANDLE g_instanceMutex = NULL;
static HANDLE g_handoverEvent = NULL;
static HANDLE g_desktopMarker = NULL;
static HANDLE g_exitingMarker = NULL;

static bool NamedEventExists(const char* name)
{
    HANDLE h = OpenEventA(SYNCHRONIZE, FALSE, name);
    if (!h)
        return false;
    CloseHandle(h);
    return true;
}

static void SignalNamedEvent(const char* name)
{
    HANDLE h = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
    if (!h)
        return;
    SetEvent(h);
    CloseHandle(h);
}

static void MarkExiting()
{
    if (!g_exitingMarker)
        g_exitingMarker = CreateEventA(NULL, TRUE, TRUE, "SpaceSyncExiting");
}

static bool SteamVRProcessRunning()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32First(snap, &entry))
    {
        do
        {
            if (_stricmp(entry.szExeFile, "vrserver.exe") == 0)
            {
                found = true;
                break;
            }
        } while (Process32Next(snap, &entry));
    }
    CloseHandle(snap);
    return found;
}

static bool AcquireInstance()
{
    HANDLE mutex = CreateMutexA(NULL, FALSE, "SpaceSyncSingleInstance");
    if (!mutex)
        return true;

    DWORD w = WaitForSingleObject(mutex, 0);
    bool owner = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
    if (!owner)
    {
        bool desktopRunning = NamedEventExists("SpaceSyncDesktopInstance");
        bool exiting = NamedEventExists("SpaceSyncExiting");
        bool takeOver = (!g_desktopPreview && desktopRunning) || g_handoverLaunch || exiting;
        if (takeOver)
        {
            if (!g_desktopPreview && desktopRunning)
            {
                lighthouse::Note("steamvr instance: asking the desktop instance to hand over");
                SignalNamedEvent("SpaceSyncHandover");
            }
            for (int i = 0; i < 240 && !owner; i++)
            {
                w = WaitForSingleObject(mutex, 250);
                owner = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
                if (!owner && !NamedEventExists("SpaceSyncDesktopInstance") && !NamedEventExists("SpaceSyncExiting"))
                    break;
            }
        }
    }

    if (!owner)
    {
        lighthouse::Note("second launch: another instance is running, bringing it to front");
        SignalNamedEvent("SpaceSyncShowWindow");
        CloseHandle(mutex);
        return false;
    }

    g_instanceMutex = mutex;
    g_showWindowEvent = CreateEventA(NULL, FALSE, FALSE, "SpaceSyncShowWindow");
    if (g_desktopPreview)
    {
        g_desktopMarker = CreateEventA(NULL, TRUE, TRUE, "SpaceSyncDesktopInstance");
        g_handoverEvent = CreateEventA(NULL, FALSE, FALSE, "SpaceSyncHandover");
    }
    return true;
}

static void ReleaseInstance()
{
    if (g_instanceMutex)
    {
        ReleaseMutex(g_instanceMutex);
        CloseHandle(g_instanceMutex);
        g_instanceMutex = NULL;
    }
}

static bool AutoLaunchInitialized()
{
    DWORD value = 0, size = sizeof(value);
    return RegGetValueA(HKEY_CURRENT_USER, "Software\\SpaceSync", "AutoLaunchInitialized", RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS && value == 1;
}

static void MarkAutoLaunchInitialized()
{
    DWORD value = 1;
    RegSetKeyValueA(HKEY_CURRENT_USER, "Software\\SpaceSync", "AutoLaunchInitialized", REG_DWORD, &value, sizeof(value));
}
#else
// A socket with a name stands for each of the named objects Windows has. It exists as long as its owner runs
static int g_showWindowEvent = -1;
static int g_instanceMutex = -1;
static int g_handoverEvent = -1;
static int g_desktopMarker = -1;
static int g_exitingMarker = -1;

static socklen_t NamedAddress(const char* name, sockaddr_un& address)
{
    const std::string full = folders::SocketName(name);
    address = {};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, full.data(), full.size());
    return static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + full.size());
}

static int CreateNamed(const char* name)
{
    sockaddr_un address;
    const socklen_t size = NamedAddress(name, address);
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s >= 0 && bind(s, reinterpret_cast<sockaddr*>(&address), size))
    {
        close(s);
        return -1;
    }
    return s;
}

static bool ReachNamed(const char* name, bool signal)
{
    sockaddr_un address;
    const socklen_t size = NamedAddress(name, address);
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s < 0)
        return false;
    bool there = connect(s, reinterpret_cast<sockaddr*>(&address), size) == 0;
    if (there && signal)
        there = send(s, "", 1, MSG_NOSIGNAL) == 1;
    close(s);
    return there;
}

static bool NamedEventExists(const char* name) { return ReachNamed(name, false); }
static void SignalNamedEvent(const char* name) { ReachNamed(name, true); }

static bool Signaled(int event)
{
    char byte;
    return event >= 0 && recv(event, &byte, 1, 0) == 1;
}

static void MarkExiting()
{
    if (g_exitingMarker < 0)
        g_exitingMarker = CreateNamed("SpaceSyncExiting");
}

static bool SteamVRProcessRunning()
{
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/proc", error))
    {
        std::string name;
        if (isdigit(static_cast<unsigned char>(entry.path().filename().string()[0])) && std::getline(std::ifstream(entry.path() / "comm"), name) && name == "vrserver")
            return true;
    }
    return false;
}

static bool AcquireInstance()
{
    int mutex = CreateNamed("SpaceSyncSingleInstance");
    if (mutex < 0)
    {
        bool desktopRunning = NamedEventExists("SpaceSyncDesktopInstance");
        bool exiting = NamedEventExists("SpaceSyncExiting");
        if ((!g_desktopPreview && desktopRunning) || g_handoverLaunch || exiting)
        {
            if (!g_desktopPreview && desktopRunning)
            {
                lighthouse::Note("steamvr instance: asking the desktop instance to hand over");
                SignalNamedEvent("SpaceSyncHandover");
            }
            for (int i = 0; i < 240 && mutex < 0; i++)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                bool leaving = NamedEventExists("SpaceSyncDesktopInstance") || NamedEventExists("SpaceSyncExiting");
                mutex = CreateNamed("SpaceSyncSingleInstance");
                if (!leaving)
                    break;
            }
        }
    }
    if (mutex < 0)
    {
        if (!NamedEventExists("SpaceSyncSingleInstance"))
            return true;
        lighthouse::Note("second launch: another instance is running, bringing it to front");
        SignalNamedEvent("SpaceSyncShowWindow");
        return false;
    }
    g_instanceMutex = mutex;
    g_showWindowEvent = CreateNamed("SpaceSyncShowWindow");
    if (g_desktopPreview)
    {
        g_desktopMarker = CreateNamed("SpaceSyncDesktopInstance");
        g_handoverEvent = CreateNamed("SpaceSyncHandover");
    }
    return true;
}

static void ReleaseInstance()
{
    for (int* s : { &g_showWindowEvent, &g_handoverEvent, &g_desktopMarker, &g_exitingMarker, &g_instanceMutex })
    {
        if (*s >= 0)
            close(*s);
        *s = -1;
    }
}

static bool AutoLaunchInitialized()
{
    std::error_code error;
    return std::filesystem::exists(folders::Config() / "autolaunch-initialized", error);
}

static void MarkAutoLaunchInitialized()
{
    std::ofstream(folders::Config() / "autolaunch-initialized");
}

static void ShowError(const char* text)
{
    fprintf(stderr, "%s\n", text);
    lighthouse::Note(text);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SpaceSync", text, nullptr);
}
#endif

static std::string ExeDirectory()
{
#ifdef _WIN32
    char path[1024] = {};
    GetModuleFileNameA(nullptr, path, sizeof(path));
    std::string s(path);
    size_t slash = s.find_last_of("\\/");
    return slash == std::string::npos ? std::string(".") : s.substr(0, slash);
#else
    return folders::Program().string();
#endif
}

#ifdef _WIN32
extern "C" __declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
extern "C" __declspec(dllexport) unsigned long AmdPowerXpressRequestHighPerformance = 0x00000001;
#endif

using namespace std::chrono_literals;

static VulkanRenderer* g_vulkanRenderer = new VulkanRenderer();
static ImGuiWindow* g_imGuiWindow = new ImGuiWindow();
static VrOverlay* g_overlay = new VrOverlay();

static vr::VROverlayHandle_t g_notifyOverlayHandle = vr::k_ulOverlayHandleInvalid;

static uint64_t g_last_frame_time = SDL_GetTicksNS();
static float g_hmd_refresh_rate = 90.0f;
static bool g_tracking_lost = false;
static uint64_t g_tracking_lost_time = 0;

#define APP_KEY     "Shinyflvres.SpaceSync"
#define APP_NAME    "SpaceSync"
#define NOTIFY_KEY  "Shinyflvres.SpaceSyncNotifier"

#define WIN_WIDTH   1280
#define WIN_HEIGHT  800

static auto HandleCommandLine(int argc, char** argv) -> void;

static auto UpdateApplicationRefreshRate() -> void
{
    try {
        auto hmd_properties = VrTrackedDeviceProperties::FromDeviceIndex(vr::k_unTrackedDeviceIndex_Hmd);
        hmd_properties.CheckConnection();
        g_hmd_refresh_rate = hmd_properties.GetFloat(vr::Prop_DisplayFrequency_Float);
    }
    catch (std::exception& ex) {
        printf("%s\n\n", ex.what());
    }
}

static auto ActivateMultipleDrivers() -> void
{
    vr::EVRSettingsError settingsError = vr::VRSettingsError_None;
    bool enabled = vr::VRSettings()->GetBool(vr::k_pch_SteamVR_Section, vr::k_pch_SteamVR_ActivateMultipleDrivers_Bool, &settingsError);

    if (settingsError != vr::VRSettingsError_None) {
        std::string err = "Could not read \"" + std::string(vr::k_pch_SteamVR_ActivateMultipleDrivers_Bool) + "\" setting: "
            + vr::VRSettings()->GetSettingsErrorNameFromEnum(settingsError);
        throw std::runtime_error(err);
    }

    if (!enabled) {
        vr::VRSettings()->SetBool(vr::k_pch_SteamVR_Section, vr::k_pch_SteamVR_ActivateMultipleDrivers_Bool, true, &settingsError);
        if (settingsError != vr::VRSettingsError_None) {
            std::string err = "Could not set \"" + std::string(vr::k_pch_SteamVR_ActivateMultipleDrivers_Bool) + "\" setting: "
                + vr::VRSettings()->GetSettingsErrorNameFromEnum(settingsError);
            throw std::runtime_error(err);
        }
        fprintf(stderr, "Enabled \"%s\" setting\n", vr::k_pch_SteamVR_ActivateMultipleDrivers_Bool);
    }
}

static auto CreateNotificationOverlay() -> void
{
    vr::VROverlay()->CreateOverlay(NOTIFY_KEY, "SpaceSync Notification", &g_notifyOverlayHandle);

    vr::HmdMatrix34_t m = {
        1.0f, 0.0f, 0.0f,  0.0f,
        0.0f, 1.0f, 0.0f,  0.0f,
        0.0f, 0.0f, 1.0f, -2.0f
    };

    vr::VROverlay()->SetOverlayTransformTrackedDeviceRelative(g_notifyOverlayHandle, vr::k_unTrackedDeviceIndex_Hmd, &m);
}

static auto ShowNotification(const char* text) -> vr::VRNotificationId
{
    if (g_notifyOverlayHandle == vr::k_ulOverlayHandleInvalid)
        return 0;

    vr::VRNotificationId id = 0;
    vr::VRNotifications()->CreateNotification(
        g_notifyOverlayHandle, 0, vr::EVRNotificationType_Persistent,
        text, vr::EVRNotificationStyle_None, nullptr, &id
    );

    return id;
}

static void RenderFrame()
{
    const bool overlayValid = !g_desktopPreview && vr::VROverlay() && g_overlay->Handle() != vr::k_ulOverlayHandleInvalid;
    const bool dashboardVisible = overlayValid && vr::VROverlay()->IsActiveDashboardOverlay(g_overlay->Handle());

    g_dashboardActive = dashboardVisible;
    g_imGuiWindow->Draw(dashboardVisible, 0.0f);
    ImDrawData* draw_data = ImGui::GetDrawData();

    g_vulkanRenderer->Render(draw_data);

    if (dashboardVisible)
        g_vulkanRenderer->SubmitOverlay(g_overlay);

    const bool is_minimized = g_imGuiWindow->Shown() && g_imGuiWindow->Minimized();
    g_imGuiWindow->WindowData()->is_minimized = is_minimized;

    if (g_imGuiWindow->Shown() && !is_minimized) {
        if (g_vulkanRenderer->ShouldRebuildSwapchain()) {
            ImGui_ImplVulkan_SetMinImageCount(g_vulkanRenderer->MinimumConcurrentImageCount());
            g_vulkanRenderer->SetupSwapchain(g_imGuiWindow->WindowData(), g_imGuiWindow->Width(), g_imGuiWindow->Height());
        }
        g_vulkanRenderer->BlitToWindow(g_imGuiWindow->WindowData());
        g_vulkanRenderer->Present(g_imGuiWindow->WindowData());
    }
}

static bool SDLCALL LiveResizeWatch(void*, SDL_Event* event)
{
    if (!g_ticking || !g_imGuiWindow || !g_imGuiWindow->Window())
        return true;
    if (event->window.windowID != SDL_GetWindowID(g_imGuiWindow->Window()))
        return true;

    if (event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
    {
        ImGui_ImplSDL3_ProcessEvent(event);
        g_imGuiWindow->Resize(g_vulkanRenderer, event->window.data1, event->window.data2);
        RenderFrame();
    }
    else if (event->type == SDL_EVENT_WINDOW_EXPOSED)
    {
        RenderFrame();
    }
    return true;
}

#ifdef _WIN32
// Issue #12: the Vulkan loader injects every *implicit* layer registered on the
// machine into each Vulkan process -- capture/overlay hooks from Medal, Overwolf,
// OBS, Twitch, EOS, RivaTuner, ... Some of these are stale and make the loader
// fail-fast (0xc0000409 inside vulkan-1.dll) during instance creation, which no
// exception handler can catch. SpaceSync's own window never needs them, so the
// loader is told to skip implicit layers while the Vulkan instance is created
// (same effect as launching with VK_LOADER_LAYERS_DISABLE=~implicit~). The
// variable is restored afterwards so processes SpaceSync spawns, e.g. the
// -handover relaunch, start from the user's real environment.
//
// Opt-out: SPACESYNC_VULKAN_LAYERS=1 keeps implicit layers (e.g. for RenderDoc).
// A VK_LOADER_LAYERS_DISABLE the user already set is never overridden.
class ScopedImplicitVulkanLayerFilter
{
public:
    ScopedImplicitVulkanLayerFilter()
    {
        if (EnvSet("SPACESYNC_VULKAN_LAYERS"))
        {
            lighthouse::Note("vulkan: implicit layers kept (SPACESYNC_VULKAN_LAYERS set)");
            return;
        }
        if (EnvSet("VK_LOADER_LAYERS_DISABLE"))
        {
            lighthouse::Note("vulkan: using the user's VK_LOADER_LAYERS_DISABLE");
            return;
        }
        // The loader reads the process environment (GetEnvironmentVariable) when
        // it scans layers; _putenv_s updates both the CRT and the OS copy.
        active_ = _putenv_s("VK_LOADER_LAYERS_DISABLE", "~implicit~") == 0;
        if (active_)
            lighthouse::Note("vulkan: implicit layers disabled for startup");
    }

    ~ScopedImplicitVulkanLayerFilter()
    {
        if (active_)
            _putenv_s("VK_LOADER_LAYERS_DISABLE", "");   // empty value removes it
    }

    ScopedImplicitVulkanLayerFilter(const ScopedImplicitVulkanLayerFilter&) = delete;
    ScopedImplicitVulkanLayerFilter& operator=(const ScopedImplicitVulkanLayerFilter&) = delete;

private:
    static bool EnvSet(const char* name)
    {
        char buf[8];
        DWORD n = GetEnvironmentVariableA(name, buf, sizeof buf);
        return n > 0;
    }

    bool active_ = false;
};

// A loader fail-fast kills the process outright, so the only way to tell the
// user anything is on the next launch: drop a marker before Vulkan init and
// remove it once init succeeds. A marker that survives means the last start
// died inside Vulkan.
static std::string VulkanInitMarkerPath()
{
    const char* localAppData = getenv("LOCALAPPDATA");
    std::string dir = localAppData ? std::string(localAppData) + "\\SpaceSync" : std::string(".");
    CreateDirectoryA(dir.c_str(), NULL);
    return dir + "\\vulkan_init.pending";
}

static void ReportPreviousVulkanCrash(const std::string& marker)
{
    if (GetFileAttributesA(marker.c_str()) == INVALID_FILE_ATTRIBUTES)
        return;

    lighthouse::Note("vulkan: previous launch crashed during graphics (Vulkan) startup");
    MessageBoxA(NULL,
        "SpaceSync closed unexpectedly while starting its graphics (Vulkan) the last time it was opened.\n\n"
        "If SpaceSync doesn't open after this message:\n"
        "  1. Update your graphics driver (a clean install helps).\n"
        "  2. Close or uninstall overlay / capture tools (Medal, Overwolf, OBS, RivaTuner, ReShade, ...).\n"
        "  3. Run \"vulkaninfo --summary\" in a Command Prompt and attach its output to a bug report.",
        APP_NAME, MB_OK | MB_ICONWARNING);
}
#endif

int main(int argc, char** argv)
{
    HandleCommandLine(argc, argv);

    vr::EVRInitError startupVrErr = vr::VRInitError_None;
    if (!g_desktopPreview)
    {
        vr::VR_Init(&startupVrErr, vr::VRApplication_Background);
        if (startupVrErr != vr::VRInitError_None)
        {
            vr::VR_Shutdown();
            g_desktopPreview = true;
        }
    }

    if (!AcquireInstance())
    {
        if (!g_desktopPreview)
            vr::VR_Shutdown();
        return EXIT_SUCCESS;
    }
    if (g_desktopPreview)
    {
        char note[160];
        snprintf(note, sizeof note, "started (desktop mode, SteamVR not available: %s)",
            g_desktopForced ? "forced by -ui" : vr::VR_GetVRInitErrorAsSymbol(startupVrErr));
        lighthouse::Note(note);
    }
    else
        lighthouse::Note(g_handoverLaunch ? "started (SteamVR mode, handover from desktop instance)" : "started (SteamVR mode)");

    if (!g_desktopPreview)
    {
        try {
            ActivateMultipleDrivers();
        }
        catch (std::exception& ex) {
            lighthouse::Note(ex.what());
        }

        UpdateApplicationRefreshRate();

        try {
            if (!OpenVRManifestInstalled(APP_KEY))
            {
                OpenVRManifestInstall(ExeDirectory());
                lighthouse::Note("manifest registered with SteamVR on first run");
            }
        }
        catch (std::exception& ex) {
            lighthouse::Note(ex.what());
        }

        if (!AutoLaunchInitialized() && OpenVRManifestInstalled(APP_KEY))
        {
            vr::EVRApplicationError autoErr = vr::VRApplications()->SetApplicationAutoLaunch(APP_KEY, true);
            if (autoErr == vr::VRApplicationError_None)
            {
                MarkAutoLaunchInitialized();
                lighthouse::Note("autolaunch with SteamVR enabled");
            }
            else
                lighthouse::Note(vr::VRApplications()->GetApplicationsErrorNameFromEnum(autoErr));
        }
    }

    try {
        if (!g_desktopPreview)
        {
            g_overlay->Create(vr::VROverlayType_Dashboard, APP_KEY, APP_NAME);

            std::string thumbnail_path = SDL_GetBasePath();
            thumbnail_path += "/icon.png";
            g_overlay->SetThumbnail(thumbnail_path);

            g_overlay->SetInputMethod(vr::VROverlayInputMethod_Mouse);
            g_overlay->SetWidth(3.0f);

            g_overlay->EnableFlag(vr::VROverlayFlags_SendVRDiscreteScrollEvents);
            g_overlay->EnableFlag(vr::VROverlayFlags_EnableClickStabilization);

            CreateNotificationOverlay();
        }
    }
    catch (std::exception& ex) {
        lighthouse::Note(ex.what());
    }

    sound::Init();
    lighthouse::Init();
    std::atexit([] { lighthouse::Shutdown(); sound::Shutdown(); });
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
#ifdef _WIN32
        MessageBoxA(NULL, SDL_GetError(), APP_NAME, MB_OK);
#else
        ShowError(SDL_GetError());
#endif
        return EXIT_FAILURE;
    }

    g_skipOpenVRVulkanExtensions = g_desktopPreview;
#ifdef _WIN32
    const std::string vulkanMarker = VulkanInitMarkerPath();
    ReportPreviousVulkanCrash(vulkanMarker);
    if (FILE* marker = fopen(vulkanMarker.c_str(), "w"))
        fclose(marker);
#endif
    try {
        {
#ifdef _WIN32
            ScopedImplicitVulkanLayerFilter layerFilter;
#endif
            g_vulkanRenderer->Initialize();
            g_imGuiWindow->Initialize(g_vulkanRenderer, g_overlay, APP_NAME, WIN_WIDTH, WIN_HEIGHT);
        }
#ifdef _WIN32
        DeleteFileA(vulkanMarker.c_str());
#endif
        g_imGuiWindow->Show();
        SDL_AddEventWatch(&LiveResizeWatch, nullptr);
    } catch (std::exception& ex) {
#ifdef _WIN32
        // Init failed cleanly (no crash): the message below says why, so don't
        // also show the "crashed last time" warning on the next launch.
        DeleteFileA(vulkanMarker.c_str());
        lighthouse::Note(ex.what());
        MessageBoxA(NULL, ex.what(), APP_NAME, MB_OK | MB_ICONERROR);
#else
        ShowError(ex.what());
#endif
        return EXIT_FAILURE;
    }

    if (!g_desktopPreview)
    {
        InitCalibrator();
        if (!DriverConnected())
            lighthouse::Note("driver not reachable at startup, will keep retrying");
    }
    try {
        LoadProfile(CalCtx);
        LoadLightSync(CalCtx.lightSync);
    }
    catch (std::exception& ex) {
        lighthouse::Note(ex.what());
    }

    lighthouse::SetManaged(CalCtx.basestationManagement);
    if (!g_desktopForced && CalCtx.basestationManagement && CalCtx.dynamicBasestationPower)
        lighthouse::SetAutoWake(true);
    lighthouse::EnsureScanning();

    SDL_Event event = {};
    vr::VREvent_t vr_event = {};
    vr::VREvent_t sys_event = {};

    while (g_ticking)
    {
        while (SDL_PollEvent(&event))
        {
            const bool desktopMouseEvent = event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                || event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_MOUSE_WHEEL;
            if (!(g_dashboardActive && desktopMouseEvent))
                ImGui_ImplSDL3_ProcessEvent(&event);

            if (event.type == SDL_EVENT_WINDOW_MINIMIZED && event.window.windowID == SDL_GetWindowID(g_imGuiWindow->Window()))
                g_imGuiWindow->SetMinimizedFromEvent(true);
            if (event.type == SDL_EVENT_WINDOW_RESTORED && event.window.windowID == SDL_GetWindowID(g_imGuiWindow->Window()))
                g_imGuiWindow->SetMinimizedFromEvent(false);
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(g_imGuiWindow->Window()))
                BeginClose();
            if (event.type == SDL_EVENT_QUIT)
                BeginClose();
        }

#ifdef _WIN32
        if (g_showWindowEvent && WaitForSingleObject(g_showWindowEvent, 0) == WAIT_OBJECT_0 && !g_shutdownScreen)
            g_imGuiWindow->ShowAndFocus();
        if (g_handoverEvent && WaitForSingleObject(g_handoverEvent, 0) == WAIT_OBJECT_0 && !g_shutdownScreen)
        {
            lighthouse::Note("handover requested by the SteamVR instance, closing desktop instance");
            MarkExiting();
            g_handoverToVrInstance = true;
            g_ticking = false;
        }
#else
        if (Signaled(g_showWindowEvent) && !g_shutdownScreen)
            g_imGuiWindow->ShowAndFocus();
        if (Signaled(g_handoverEvent) && !g_shutdownScreen)
        {
            lighthouse::Note("handover requested by the SteamVR instance, closing desktop instance");
            MarkExiting();
            g_handoverToVrInstance = true;
            g_ticking = false;
        }
#endif

        g_imGuiWindow->SetClosing(g_shutdownScreen);
        if (g_shutdownScreen)
        {
            if (lighthouse::Idle())
            {
                lighthouse::Note("exit: standby screen finished, closing");
                g_exitStandbyDone = true;
                g_ticking = false;
            }
            else if (SDL_GetTicks() - g_shutdownStart > g_shutdownBudgetMs)
            {
                lighthouse::Note("exit: standby screen timed out, closing anyway");
                g_ticking = false;
            }
        }

        if (g_ticking && g_desktopPreview && !g_desktopForced && !g_shutdownScreen)
        {
            static uint64_t lastVrProbe = 0;
            uint64_t nowMs = SDL_GetTicks();
            if (nowMs - lastVrProbe > 5000)
            {
                lastVrProbe = nowMs;
                bool ready = false;
                if (SteamVRProcessRunning())
                {
                    vr::EVRInitError probeErr = vr::VRInitError_None;
                    vr::VR_Init(&probeErr, vr::VRApplication_Background);
                    vr::VR_Shutdown();
                    ready = probeErr == vr::VRInitError_None;
                }
                if (ready)
                {
#ifdef _WIN32
                    char exe[MAX_PATH] = {};
                    GetModuleFileNameA(nullptr, exe, MAX_PATH);
                    std::string dir = ExeDirectory();
                    char cmd[MAX_PATH + 32];
                    snprintf(cmd, sizeof cmd, "\"%s\" -handover", exe);
                    MarkExiting();
                    STARTUPINFOA si = { sizeof(si) };
                    PROCESS_INFORMATION pi = {};
                    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, dir.c_str(), &si, &pi))
                    {
                        CloseHandle(pi.hProcess);
                        CloseHandle(pi.hThread);
#else
                    std::string exe = ExeDirectory() + "/SpaceSync";
                    char handover[] = "-handover";
                    char* const command[] = { exe.data(), handover, nullptr };
                    pid_t pid = 0;
                    MarkExiting();
                    if (posix_spawn(&pid, exe.c_str(), nullptr, nullptr, command, environ) == 0)
                    {
#endif
                        lighthouse::Note("steamvr detected, handing over to a full-mode instance");
                        g_handoverToVrInstance = true;
                        g_ticking = false;
                    }
                    else
                        lighthouse::Note("steamvr detected, but relaunch failed; staying in desktop mode");
                }
            }
        }

        while (!g_desktopPreview && vr::VRSystem() && vr::VRSystem()->PollNextEvent(&sys_event, sizeof(sys_event)))
        {
            if (sys_event.eventType == vr::VREvent_Quit)
            {
                lighthouse::Note("steamvr is shutting down");
                vr::VRSystem()->AcknowledgeQuit_Exiting();
                ImGui_ImplOpenVR_Detach();
                vr::VR_Shutdown();
                g_desktopPreview = true;
                g_dashboardActive = false;
                BeginClose();
                break;
            }
        }

        while (!g_desktopPreview && g_overlay->Handle() != vr::k_ulOverlayHandleInvalid && vr::VROverlay()->PollNextOverlayEvent(g_overlay->Handle(), &vr_event, sizeof(vr_event)))
        {
            ImGui_ImplOpenVR_ProcessOverlayEvent(vr_event);

            static int loggedClicks = 0;
            if (vr_event.eventType == vr::VREvent_MouseButtonDown && loggedClicks < 30)
            {
                loggedClicks++;
                char note[160];
                snprintf(note, sizeof note, "overlay click at (%.0f, %.0f), button %u, ui size %.0fx%.0f",
                    vr_event.data.mouse.x, vr_event.data.mouse.y, vr_event.data.mouse.button,
                    ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y);
                lighthouse::Note(note);
            }

            switch (vr_event.eventType)
            {
                case vr::VREvent_PropertyChanged:
                {
                    // Some drivers such as lighthouse or vrlink are capable of changing
                    // vr::Prop_DisplayFrequency_Float without restarting SteamVR
                    if (vr_event.data.property.prop == vr::Prop_DisplayFrequency_Float) {
                        UpdateApplicationRefreshRate();
                    }
                    break;
                }
                case vr::VREvent_TrackedDeviceUserInteractionStarted:
                {
                    /*
                    auto activityLevel = vr::VRSystem()->GetTrackedDeviceActivityLevel(CalCtx.targetID);
                    if ((activityLevel == vr::k_EDeviceActivityLevel_UserInteraction || activityLevel == vr::k_EDeviceActivityLevel_UserInteraction_Timeout) && g_tracking_lost) {
                        if (SDL_GetTicks() - g_tracking_lost_time >= (30 * 1000)) {
                            CalCtx.Clear();
                            std::thread([]() {
                                std::this_thread::sleep_for(3000ms);
                                CalCtx.notificationId = ShowNotification("Tracking lost - Currently recalibrating, please follow the calibration instructions.\n\nLook left, center, right, center, up, center, down, center - repeated depending on your calibration speed.");
                                StartCalibration();
                            }).detach();
                        }
                        g_tracking_lost = false;
                    }
                    */
                    break;
                }
                case vr::VREvent_TrackedDeviceUserInteractionEnded:
                {
                    /*
                    auto activityLevel = vr::VRSystem()->GetTrackedDeviceActivityLevel(CalCtx.targetID);
                    if (activityLevel == vr::k_EDeviceActivityLevel_Idle && CalCtx.enabled && !g_tracking_lost) {
                        g_tracking_lost = true;
                        g_tracking_lost_time = SDL_GetTicks();
                    }
                    */
                    break;
                }
                case vr::VREvent_Quit:
                {
                    lighthouse::Note("steamvr is shutting down");
                    vr::VRSystem()->AcknowledgeQuit_Exiting();
                    ImGui_ImplOpenVR_Detach();
                    vr::VR_Shutdown();
                    g_desktopPreview = true;
                    g_dashboardActive = false;
                    BeginClose();
                    break;
                }
            }
        }

        const double time = static_cast<double>(SDL_GetTicks()) / 1000.0;
        UpdateOpenHouseDetection(time);
        if (!g_desktopPreview)
        {
            try {
                CalibrationTick(time);
            }
            catch (std::exception& ex) {
                lighthouse::Note(ex.what());
            }
        }

        RenderFrame();

        static int loggedUiClicks = 0;
        if (g_dashboardActive && ImGui::GetIO().MouseClicked[0] && loggedUiClicks < 30)
        {
            loggedUiClicks++;
            char note[128];
            snprintf(note, sizeof note, "ui registered click at (%.0f, %.0f), hovering ui: %d",
                ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y, ImGui::GetIO().WantCaptureMouse ? 1 : 0);
            lighthouse::Note(note);
        }

        const uint64_t target_time_ns = static_cast<uint64_t>(1'000'000'000.0 / g_hmd_refresh_rate);
        uint64_t elapsed_ns = SDL_GetTicksNS() - g_last_frame_time;

        if (elapsed_ns < target_time_ns)
        {
            if (!g_desktopPreview)
                vr::VROverlay()->WaitFrameSync(static_cast<uint32_t>((target_time_ns - elapsed_ns) / 1'000'000));

            elapsed_ns = SDL_GetTicksNS() - g_last_frame_time;
            if (elapsed_ns < target_time_ns)
                SDL_DelayPrecise(target_time_ns - elapsed_ns);
        }

        g_last_frame_time = SDL_GetTicksNS();
    }

    SaveProfile(CalCtx);

    VkResult vk_result = vkDeviceWaitIdle(g_vulkanRenderer->Device());
    VK_VALIDATE_RESULT(vk_result);

    g_vulkanRenderer->DestroyRenderTarget();
    g_vulkanRenderer->DestroyWindow(g_imGuiWindow->WindowData());
    g_imGuiWindow->Destroy(g_vulkanRenderer);
    g_vulkanRenderer->Destroy();

    ImGui::DestroyContext();

    lighthouse::Note("main loop exited");
    MarkExiting();
    if (!g_exitStandbyDone && !g_desktopForced && !g_handoverToVrInstance && CalCtx.basestationManagement && CalCtx.dynamicBasestationPower)
        lighthouse::PowerDownAllAndWait(ExitPowerMode(), 8000);
    lighthouse::Note("teardown");
    lighthouse::Shutdown();
    sound::Shutdown();
    SDL_Quit();
    if (!g_desktopPreview)
        vr::VR_Shutdown();
    ReleaseInstance();

    return 0;
}

#ifdef _WIN32
static const std::string PathSeparator = "\\";
#else
static const std::string PathSeparator = "/";
#endif

static std::string SteamVRConfigDir()
{
#ifdef _WIN32
    const char* localAppData = getenv("LOCALAPPDATA");
    if (!localAppData)
        return {};
    std::ifstream in(std::string(localAppData) + "\\openvr\\openvrpaths.vrpath");
#else
    std::ifstream in(folders::Below("XDG_CONFIG_HOME", ".config") / "openvr/openvrpaths.vrpath");
#endif
    if (!in)
        return {};
    std::stringstream buf;
    buf << in.rdbuf();
    picojson::value root;
    if (!picojson::parse(root, buf.str()).empty() || !root.is<picojson::object>())
        return {};
    const auto& obj = root.get<picojson::object>();
    auto it = obj.find("config");
    if (it == obj.end() || !it->second.is<picojson::array>() || it->second.get<picojson::array>().empty())
        return {};
    const auto& first = it->second.get<picojson::array>()[0];
    return first.is<std::string>() ? first.get<std::string>() : std::string();
}

static bool EditJsonFile(const std::string& path, const std::function<void(picojson::object&)>& edit)
{
    picojson::value root = picojson::value(picojson::object());
    {
        std::ifstream in(path);
        if (in)
        {
            std::stringstream buf;
            buf << in.rdbuf();
            std::string text = buf.str();
            if (!text.empty())
            {
                picojson::value parsed;
                if (!picojson::parse(parsed, text).empty() || !parsed.is<picojson::object>())
                    return false;
                root = parsed;
            }
        }
    }
    edit(root.get<picojson::object>());
    std::ofstream out(path, std::ios::trunc);
    if (!out)
        return false;
    out << root.serialize(true);
    return (bool)out;
}

static std::string LowerCase(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

static bool IsSpaceSyncManifestPath(const std::string& path)
{
    std::string lower = LowerCase(path);
#ifdef _WIN32
    const std::string tail = "spacesync\\manifest.vrmanifest";
#else
    const std::string tail = "spacesync/manifest.vrmanifest";
#endif
    return lower.size() >= tail.size() && lower.compare(lower.size() - tail.size(), tail.size(), tail) == 0;
}

static int WriteManifestRegistration(bool install)
{
    std::string config = SteamVRConfigDir();
    if (config.empty())
    {
        fprintf(stderr, "SteamVR config directory not found\n");
        return -2;
    }

    std::string manifest = ExeDirectory() + PathSeparator + "manifest.vrmanifest";
    bool ok = EditJsonFile(config + PathSeparator + "appconfig.json", [&](picojson::object& obj) {
        picojson::array paths;
        auto it = obj.find("manifest_paths");
        if (it != obj.end() && it->second.is<picojson::array>())
            for (const auto& v : it->second.get<picojson::array>())
                if (!v.is<std::string>() || !IsSpaceSyncManifestPath(v.get<std::string>()))
                    paths.push_back(v);
        if (install)
            paths.push_back(picojson::value(manifest));
        obj["manifest_paths"] = picojson::value(paths);
    });
    if (!ok)
    {
        fprintf(stderr, "Could not update appconfig.json\n");
        return -3;
    }

    if (install)
    {
        std::string dir = config + PathSeparator + "vrappconfig";
        std::error_code error;
        std::filesystem::create_directory(dir, error);
        ok = EditJsonFile(dir + PathSeparator + APP_KEY + ".vrappconfig", [](picojson::object& obj) {
            obj["autolaunch"] = picojson::value(true);
            if (obj.find("last_launch_time") == obj.end())
                obj["last_launch_time"] = picojson::value(std::string("0"));
        });
        if (!ok)
        {
            fprintf(stderr, "Could not enable autolaunch\n");
            return -4;
        }
    }
    return 0;
}

static int WriteActivateMultipleDrivers()
{
    std::string config = SteamVRConfigDir();
    if (config.empty())
    {
        fprintf(stderr, "SteamVR config directory not found\n");
        return -2;
    }
    bool ok = EditJsonFile(config + PathSeparator + "steamvr.vrsettings", [](picojson::object& obj) {
        picojson::object section;
        auto it = obj.find("steamvr");
        if (it != obj.end() && it->second.is<picojson::object>())
            section = it->second.get<picojson::object>();
        section["activateMultipleDrivers"] = picojson::value(true);
        obj["steamvr"] = picojson::value(section);
    });
    if (!ok)
    {
        fprintf(stderr, "Could not update steamvr.vrsettings\n");
        return -3;
    }
    return 0;
}

static auto HandleCommandLine(int argc, char** argv) -> void
{
    if (argc < 2)
        return;

    const std::string arg = argv[1];

    if (arg == "-ui")
    {
        g_desktopPreview = true;
        g_desktopForced = true;
        return;
    }

    if (arg == "-handover")
    {
        g_handoverLaunch = true;
        return;
    }

    if (arg == "-openvrpath")
    {
        char runtimePath[1024] = { 0 };
        unsigned int pathLen = 0;
        if (vr::VR_GetRuntimePath(runtimePath, sizeof(runtimePath), &pathLen) && runtimePath[0])
        {
            printf("%s", runtimePath);
            fflush(stdout);
            exit(0);
        }
        fprintf(stderr, "SteamVR runtime path not found\n");
        exit(-2);
    }
    else if (arg == "-installmanifest")
    {
        exit(WriteManifestRegistration(true));
    }
    else if (arg == "-removemanifest")
    {
        exit(WriteManifestRegistration(false));
    }
    else if (arg == "-activatemultipledrivers")
    {
        exit(WriteActivateMultipleDrivers());
    }
}
