// MinimapZoom.asi - Configurable HUD minimap zoom-out for GTA VI (ViceHook)
//
// Hooks CMiniMap::ComputeTargetZoom (called exclusively by the HUD minimap camera
// updater, leaving the pause map completely untouched). Dividing the returned zoom
// magnification by the configured zoom-out percentage smoothly widens the minimap
// view while preserving native interpolation, speed scaling, altitude scaling,
// and expanded-radar toggling.

#include "main.h"
#include "natives.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

// Verified unique (count == 1) on GTA VI Xbox Series 1.0.2.1 (0x1408B7E10):
// float CMiniMap::ComputeTargetZoom(void* miniMap)
constexpr const char* kPatComputeTargetZoom =
    "41 57 41 56 41 55 41 54 56 57 55 53 48 81 EC 88 00 00 00 "
    "C5 78 29 54 24 70 C5 78 29 4C 24 60 C5 78 29 44 24 50 "
    "C5 F8 29 7C 24 40 C5 F8 29 74 24 30 48 89 CF E8 ? ? ? ? "
    "80 BF 01 05 00 00 01";

constexpr int kMinZoomPct = 50;
constexpr int kMaxZoomPct = 400;
constexpr int kStepZoomPct = 5;
constexpr int kDefaultOnFootPct = 150;
constexpr int kDefaultInVehiclePct = 150;
constexpr float kMinSafeZoom = 0.0005f;

using FnComputeTargetZoom = float (*)(void* miniMap);

HMODULE g_module = nullptr;
wchar_t g_iniPath[MAX_PATH] = {};

int g_hookId = 0;
FnComputeTargetZoom g_origComputeTargetZoom = nullptr;

// Live settings (read on render/UI thread inside hook, written on script thread)
std::atomic<bool> g_enabled{true};
std::atomic<int>  g_onFootZoomOutPct{kDefaultOnFootPct};
std::atomic<int>  g_inVehicleZoomOutPct{kDefaultInVehiclePct};
std::atomic<bool> g_applyInInteriors{false};

// Player state cached on script thread
std::atomic<bool> g_inVehicle{false};
std::atomic<bool> g_inInterior{false};
std::atomic<bool> g_loggedFirstSample{false};

// ViceMenu handles
int g_menuPage = 0;
int g_itemEnabled = -1;
int g_itemOnFoot = -1;
int g_itemInVehicle = -1;
int g_itemInteriors = -1;

void LogInfo(const char* fmt, ...) {
    char body[384] = {};
    va_list args;
    va_start(args, fmt);
    vsnprintf(body, sizeof(body), fmt, args);
    va_end(args);

    char line[448] = {};
    snprintf(line, sizeof(line), "[MinimapZoom] %s", body);
    logLine(line);
}

int ClampPct(int v) {
    return std::clamp(v, kMinZoomPct, kMaxZoomPct);
}

void InitPaths(HMODULE mod) {
    wchar_t modPath[MAX_PATH] = {};
    if (GetModuleFileNameW(mod, modPath, MAX_PATH) == 0) return;

    std::wstring base(modPath);
    const size_t dot = base.find_last_of(L'.');
    if (dot != std::wstring::npos) {
        base = base.substr(0, dot);
    }
    const std::wstring ini = base + L".ini";
    wcsncpy_s(g_iniPath, ini.c_str(), _TRUNCATE);
}

void LoadSettingsIni() {
    if (!g_iniPath[0]) return;
    g_enabled.store(GetPrivateProfileIntW(L"Settings", L"Enabled", 1, g_iniPath) != 0,
                    std::memory_order_relaxed);
    g_onFootZoomOutPct.store(
        ClampPct(GetPrivateProfileIntW(L"Settings", L"OnFootZoomOutPercent", kDefaultOnFootPct, g_iniPath)),
        std::memory_order_relaxed);
    g_inVehicleZoomOutPct.store(
        ClampPct(GetPrivateProfileIntW(L"Settings", L"InVehicleZoomOutPercent", kDefaultInVehiclePct, g_iniPath)),
        std::memory_order_relaxed);
    g_applyInInteriors.store(
        GetPrivateProfileIntW(L"Settings", L"ApplyInInteriors", 0, g_iniPath) != 0,
        std::memory_order_relaxed);
}

void SaveSettingsIni() {
    if (!g_iniPath[0]) return;
    auto writeInt = [](const wchar_t* key, int val) {
        wchar_t buf[32] = {};
        swprintf_s(buf, L"%d", val);
        WritePrivateProfileStringW(L"Settings", key, buf, g_iniPath);
    };
    writeInt(L"Enabled", g_enabled.load(std::memory_order_relaxed) ? 1 : 0);
    writeInt(L"OnFootZoomOutPercent", g_onFootZoomOutPct.load(std::memory_order_relaxed));
    writeInt(L"InVehicleZoomOutPercent", g_inVehicleZoomOutPct.load(std::memory_order_relaxed));
    writeInt(L"ApplyInInteriors", g_applyInInteriors.load(std::memory_order_relaxed) ? 1 : 0);
}

float HookComputeTargetZoom(void* miniMap) {
    const float origZoom = g_origComputeTargetZoom(miniMap);
    if (!g_enabled.load(std::memory_order_relaxed) || origZoom <= 0.0f) {
        return origZoom;
    }

    const bool inVehicle = g_inVehicle.load(std::memory_order_relaxed);
    const bool inInterior = g_inInterior.load(std::memory_order_relaxed);

    if (!inVehicle && inInterior && !g_applyInInteriors.load(std::memory_order_relaxed)) {
        return origZoom;
    }

    const int pct = inVehicle
        ? g_inVehicleZoomOutPct.load(std::memory_order_relaxed)
        : g_onFootZoomOutPct.load(std::memory_order_relaxed);
    const float factor = static_cast<float>(ClampPct(pct)) * 0.01f;
    const float scaledZoom = std::max(origZoom / factor, kMinSafeZoom);

    if (!g_loggedFirstSample.exchange(true, std::memory_order_relaxed)) {
        LogInfo("Active zoom sample: orig=%.4f -> scaled=%.4f (onFoot=%d%% inVeh=%d%% inInt=%d)",
                origZoom, scaledZoom,
                g_onFootZoomOutPct.load(std::memory_order_relaxed),
                g_inVehicleZoomOutPct.load(std::memory_order_relaxed),
                inInterior ? 1 : 0);
    }

    return scaledZoom;
}

bool InstallZoomHook() {
    int count = 0;
    void* target = patternFind(kPatComputeTargetZoom, &count);
    if (!target || count != 1) {
        LogInfo("ComputeTargetZoom pattern NOT unique (count=%d) - hook disabled", count);
        return false;
    }

    g_hookId = hookInstall(
        g_module,
        target,
        reinterpret_cast<void*>(&HookComputeTargetZoom),
        reinterpret_cast<void**>(&g_origComputeTargetZoom),
        nullptr,
        0);
    if (g_hookId <= 0 || !g_origComputeTargetZoom) {
        LogInfo("hookInstall failed for ComputeTargetZoom");
        g_hookId = 0;
        return false;
    }

    LogInfo("Hooked CMiniMap::ComputeTargetZoom cleanly (id=%d)", g_hookId);
    return true;
}

void RemoveZoomHook() {
    if (g_hookId > 0) {
        hookRemove(g_hookId);
        g_hookId = 0;
    }
    g_origComputeTargetZoom = nullptr;
}

// ---------------------------------------------------------------------------
// ViceMenu Plugin Page (F4 -> Plugins -> Minimap Zoom)
// ---------------------------------------------------------------------------
void OnToggleEnabled(int, int, int value, void*) {
    g_enabled.store(value != 0, std::memory_order_relaxed);
    SaveSettingsIni();
}

void OnSliderOnFoot(int, int, int value, void*) {
    g_onFootZoomOutPct.store(ClampPct(value), std::memory_order_relaxed);
    SaveSettingsIni();
}

void OnSliderInVehicle(int, int, int value, void*) {
    g_inVehicleZoomOutPct.store(ClampPct(value), std::memory_order_relaxed);
    SaveSettingsIni();
}

void OnToggleInteriors(int, int, int value, void*) {
    g_applyInInteriors.store(value != 0, std::memory_order_relaxed);
    SaveSettingsIni();
}

void OnActionResetDefaults(int, int, int, void*) {
    g_enabled.store(true, std::memory_order_relaxed);
    g_onFootZoomOutPct.store(kDefaultOnFootPct, std::memory_order_relaxed);
    g_inVehicleZoomOutPct.store(kDefaultInVehiclePct, std::memory_order_relaxed);
    g_applyInInteriors.store(false, std::memory_order_relaxed);
    SaveSettingsIni();

    if (g_menuPage > 0) {
        if (g_itemEnabled >= 0)   menuItemSet(g_menuPage, g_itemEnabled, 1);
        if (g_itemOnFoot >= 0)    menuItemSet(g_menuPage, g_itemOnFoot, kDefaultOnFootPct);
        if (g_itemInVehicle >= 0) menuItemSet(g_menuPage, g_itemInVehicle, kDefaultInVehiclePct);
        if (g_itemInteriors >= 0) menuItemSet(g_menuPage, g_itemInteriors, 0);
    }
    showNotification("Minimap Zoom: reset to defaults (150%)");
}

void RegisterViceMenuPage(bool hookOk) {
    g_menuPage = menuPageAdd(g_module, "Minimap Zoom");
    if (g_menuPage <= 0) return;

    auto addToggle = [](const char* label, bool initial, VhMenuCallback cb) {
        VhMenuItem item = {};
        item.size = sizeof(item);
        item.kind = VH_ITEM_TOGGLE;
        item.label = label;
        item.value = initial ? 1 : 0;
        item.callback = cb;
        return menuItemAdd(g_menuPage, &item);
    };

    auto addSlider = [](const char* label, int initial, int minVal, int maxVal, int stepVal, VhMenuCallback cb) {
        VhMenuItem item = {};
        item.size = sizeof(item);
        item.kind = VH_ITEM_SLIDER;
        item.label = label;
        item.value = initial;
        item.min = minVal;
        item.max = maxVal;
        item.step = stepVal;
        item.callback = cb;
        return menuItemAdd(g_menuPage, &item);
    };

    g_itemEnabled = addToggle("Enable Minimap Zoom-Out",
                              g_enabled.load(std::memory_order_relaxed),
                              &OnToggleEnabled);
    g_itemOnFoot = addSlider("On-Foot Zoom-Out (%)",
                             g_onFootZoomOutPct.load(std::memory_order_relaxed),
                             kMinZoomPct, kMaxZoomPct, kStepZoomPct,
                             &OnSliderOnFoot);
    g_itemInVehicle = addSlider("In-Vehicle Zoom-Out (%)",
                                g_inVehicleZoomOutPct.load(std::memory_order_relaxed),
                                kMinZoomPct, kMaxZoomPct, kStepZoomPct,
                                &OnSliderInVehicle);
    g_itemInteriors = addToggle("Zoom Out Inside Interiors",
                                g_applyInInteriors.load(std::memory_order_relaxed),
                                &OnToggleInteriors);

    VhMenuItem resetItem = {};
    resetItem.size = sizeof(resetItem);
    resetItem.kind = VH_ITEM_ACTION;
    resetItem.label = "Reset to Defaults (150%)";
    resetItem.callback = &OnActionResetDefaults;
    menuItemAdd(g_menuPage, &resetItem);

    VhMenuItem infoItem = {};
    infoItem.size = sizeof(infoItem);
    infoItem.kind = VH_ITEM_INFO;
    infoItem.label = hookOk ? "100% = Vanilla | Higher = More Zoomed Out" : "Hook Inactive (see ViceHook.log)";
    menuItemAdd(g_menuPage, &infoItem);
}

void UpdatePlayerState() {
    const Ped ped = PLAYER::PLAYER_PED_ID();
    if (!ped.valid()) return;

    const bool onFoot = (PED::IS_PED_ON_FOOT(ped) != FALSE);
    g_inVehicle.store(!onFoot, std::memory_order_relaxed);

    const int interior = INTERIOR::GET_INTERIOR_FROM_ENTITY(ped);
    g_inInterior.store(interior != 0, std::memory_order_relaxed);
}

void ScriptMain() {
    LoadSettingsIni();
    SaveSettingsIni();

    const bool ok = InstallZoomHook();
    RegisterViceMenuPage(ok);

    if (ok) {
        showNotification("Minimap Zoom loaded (F4 > Plugins > Minimap Zoom)");
    } else {
        showNotification("Minimap Zoom: pattern mismatch (see ViceHook.log)");
    }

    while (true) {
        if (ok) {
            UpdatePlayerState();
        }
        WAIT(50);
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*lpReserved*/) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            g_module = hModule;
            DisableThreadLibraryCalls(hModule);
            InitPaths(hModule);
            scriptRegister(hModule, &ScriptMain);
            break;
        case DLL_PROCESS_DETACH:
            RemoveZoomHook();
            scriptUnregister(hModule);
            break;
        default:
            break;
    }
    return TRUE;
}
