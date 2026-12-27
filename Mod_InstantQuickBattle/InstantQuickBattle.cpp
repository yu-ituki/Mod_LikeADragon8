// InstantQuickBattle.cpp v4.0 - Like a Dragon: Infinite Wealth (likeadragon8.exe)
// Dynamically fast-forwards Quick-Battle-eligible fights across ALL stages:
//   1. OuterPhase 1 (UpdateBattleStart):
//      - Keeps all real init checks intact (enemy setup +0x585, party setup +0x584,
//        battle UI ready ui1470>=1, controller +0x9F8, fighter spawn readiness).
//      - Temporarily bypasses ONLY the two cut-in wait gates inside UpdateBattleStart
//        (0x1423FA0FD and 0x1423FA142) on the main thread during fast Quick Battles,
//        restoring original bytes immediately on return. Zero Denuvo calls, zero
//        multi-thread hooks, zero effect on bosses/story/strong enemies!
//   2. OuterPhase 2 / State 0 -> State 9 (QuickBattleKillAll) -> battleEndReady (+0x57C=1)
//   3. OuterPhase 4 (Victory 5.0s wait zeroed -> official StopBattleStartAuth + cleanup -> Result)
//
// Verified static offsets (ImageBase 0x140000000):
//   UpdateBattleStart  : RVA 0x23F8EC0 (16B clean prologue)
//   CutInGateA         : RVA 0x23FA0FD (3B: 0F 45 F3 = cmovne esi, ebx -> 90 90 90)
//   CutInGateB         : RVA 0x23FA142 (3B: 40 32 FF = xor dil, dil    -> 40 88 F7 = mov dil, sil)
//   UpdateOuterPhase4  : RVA 0x23FC390 (16B clean prologue)
//   UpdateTurnStart    : RVA 0x23FD340 (18B clean prologue)
//   UpdateState7       : RVA 0x2403630 (16B clean prologue)
//   UpdateState9       : RVA 0x2405070 (17B clean prologue)
//   QB_Hide            : RVA 0x1D97790 (clean helper)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdarg>
#include <string>
#include <share.h>

namespace {

struct Config {
    bool enable                  = true;
    bool autoTriggerQuickBattle  = true;
    bool skipQuickBattleCutscene = true;
    bool skipBattleStartIntro    = true;
    bool skipEnemyIntroCutIn     = true;
    bool skipPostKillAndVictory  = true;
    bool debugLog                = false;
};

Config           g_cfg;
FILE*            g_logFile = nullptr;
CRITICAL_SECTION g_logCs;
bool             g_logCsInit = false;
uintptr_t        g_base = 0;

void*            g_fastQbMgr = nullptr;
ULONGLONG        g_battleStartTick = 0;
bool             g_loggedKill = false;
bool             g_loggedPhase4 = false;
int              g_startFrameCount = 0;
bool             g_cutInGatesReady = false;

constexpr uintptr_t RVA_BATTLE_START_AUTH_MGR = 0x38DCCE8;
constexpr uintptr_t RVA_UPDATE_BATTLE_START   = 0x23F8EC0;
constexpr uintptr_t RVA_CUTIN_GATE_A          = 0x23FA0FD; // 0F 45 F3 (cmovne esi, ebx)
constexpr uintptr_t RVA_CUTIN_GATE_B          = 0x23FA142; // 40 32 FF (xor dil, dil)
constexpr uintptr_t RVA_UPDATE_OUTER_PHASE4   = 0x23FC390;
constexpr uintptr_t RVA_UPDATE_TURN_START     = 0x23FD340;
constexpr uintptr_t RVA_UPDATE_STATE7         = 0x2403630;
constexpr uintptr_t RVA_UPDATE_STATE9         = 0x2405070;
constexpr uintptr_t RVA_QB_HIDE               = 0x1D97790;

constexpr uint8_t ORIG_GATE_A[3]  = { 0x0F, 0x45, 0xF3 };
constexpr uint8_t PATCH_GATE_A[3] = { 0x90, 0x90, 0x90 }; // nop; nop; nop
constexpr uint8_t ORIG_GATE_B[3]  = { 0x40, 0x32, 0xFF };
constexpr uint8_t PATCH_GATE_B[3] = { 0x40, 0x88, 0xF7 }; // mov dil, sil

constexpr uint8_t PROLOGUE_BATTLE_START[16] = {
    0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48,
    0x89, 0x70, 0x18, 0x57, 0x41, 0x54, 0x41, 0x55
};
constexpr uint8_t PROLOGUE_OUTER_PHASE4[16] = {
    0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74,
    0x24, 0x20, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56
};
constexpr uint8_t PROLOGUE_TURN_START[18] = {
    0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x20, 0x55, 0x56, 0x57,
    0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
};
constexpr uint8_t PROLOGUE_STATE7[16] = {
    0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74,
    0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20, 0x55
};
constexpr uint8_t PROLOGUE_STATE9[17] = {
    0x4C, 0x8B, 0xDC, 0x55, 0x41, 0x56, 0x49, 0x8D, 0x6B, 0xE8,
    0x48, 0x81, 0xEC, 0x08, 0x01, 0x00, 0x00
};

using MgrUpdateFn = void(__fastcall*)(void* mgr);
using QbHideFn    = void(__fastcall*)(void* widget);

MgrUpdateFn g_origBattleStart = nullptr;
MgrUpdateFn g_origOuterPhase4 = nullptr;
MgrUpdateFn g_origTurnStart   = nullptr;
MgrUpdateFn g_origState7      = nullptr;
MgrUpdateFn g_origState9      = nullptr;
QbHideFn    g_fnQbHide        = nullptr;

void LogMsg(const char* fmt, ...) {
    if (!g_logFile) return;
    if (g_logCsInit) EnterCriticalSection(&g_logCs);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_logFile, fmt, args);
    va_end(args);
    std::fputc('\n', g_logFile);
    std::fflush(g_logFile);
    if (g_logCsInit) LeaveCriticalSection(&g_logCs);
}

void LogDebug(const char* fmt, ...) {
    if (!g_cfg.debugLog || !g_logFile) return;
    if (g_logCsInit) EnterCriticalSection(&g_logCs);
    ULONGLONG elapsed = g_battleStartTick ? (GetTickCount64() - g_battleStartTick) : 0;
    std::fprintf(g_logFile, "[+%4llums] ", static_cast<unsigned long long>(elapsed));
    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_logFile, fmt, args);
    va_end(args);
    std::fputc('\n', g_logFile);
    std::fflush(g_logFile);
    if (g_logCsInit) LeaveCriticalSection(&g_logCs);
}

std::string GetModuleDir(HMODULE hMod) {
    char path[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(hMod, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return ".";
    char* slash = std::strrchr(path, '\\');
    if (slash) *slash = '\0';
    return std::string(path);
}

void LoadConfig(const std::string& dir) {
    std::string ini = dir + "\\InstantQuickBattle.ini";
    const char* p = ini.c_str();
    g_cfg.enable                  = GetPrivateProfileIntA("General", "Enable", 1, p) != 0;
    g_cfg.autoTriggerQuickBattle  = GetPrivateProfileIntA("General", "AutoTriggerQuickBattle", 1, p) != 0;
    g_cfg.skipQuickBattleCutscene = GetPrivateProfileIntA("General", "SkipQuickBattleCutscene", 1, p) != 0;
    g_cfg.skipBattleStartIntro    = GetPrivateProfileIntA("General", "SkipBattleStartIntro", 1, p) != 0;
    g_cfg.skipEnemyIntroCutIn     = GetPrivateProfileIntA("General", "SkipEnemyIntroCutIn", 1, p) != 0;
    g_cfg.skipPostKillAndVictory  = GetPrivateProfileIntA("General", "SkipPostKillAndVictory", 1, p) != 0;
    g_cfg.debugLog                = GetPrivateProfileIntA("General", "DebugLog", 0, p) != 0;
}

bool InstallAbsHook(uintptr_t targetAddr, const uint8_t* expectedPrologue, size_t stealLen, void* detour, void** outTrampoline) {
    if (stealLen < 14 || stealLen > 32) return false;
    auto* target = reinterpret_cast<uint8_t*>(targetAddr);
    if (std::memcmp(target, expectedPrologue, stealLen) != 0) {
        LogMsg("[ERROR] Prologue mismatch at 0x%llX", static_cast<unsigned long long>(targetAddr));
        return false;
    }

    auto* tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) {
        LogMsg("[ERROR] VirtualAlloc failed for 0x%llX", static_cast<unsigned long long>(targetAddr));
        return false;
    }

    std::memcpy(tramp, target, stealLen);
    tramp[stealLen + 0] = 0xFF;
    tramp[stealLen + 1] = 0x25;
    tramp[stealLen + 2] = 0x00;
    tramp[stealLen + 3] = 0x00;
    tramp[stealLen + 4] = 0x00;
    tramp[stealLen + 5] = 0x00;
    uint64_t resumeAddr = targetAddr + stealLen;
    std::memcpy(tramp + stealLen + 6, &resumeAddr, sizeof(resumeAddr));

    uint8_t patch[32];
    patch[0] = 0xFF;
    patch[1] = 0x25;
    patch[2] = 0x00;
    patch[3] = 0x00;
    patch[4] = 0x00;
    patch[5] = 0x00;
    uint64_t detourAddr = reinterpret_cast<uint64_t>(detour);
    std::memcpy(patch + 6, &detourAddr, sizeof(detourAddr));
    for (size_t i = 14; i < stealLen; ++i) patch[i] = 0x90;

    DWORD oldProt = 0;
    if (!VirtualProtect(target, stealLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        LogMsg("[ERROR] VirtualProtect failed at 0x%llX", static_cast<unsigned long long>(targetAddr));
        return false;
    }

    std::memcpy(target, patch, stealLen);
    FlushInstructionCache(GetCurrentProcess(), target, stealLen);
    VirtualProtect(target, stealLen, oldProt, &oldProt);

    *outTrampoline = tramp;
    return true;
}

bool PrepareCutInGatePages() {
    auto* gateA = reinterpret_cast<uint8_t*>(g_base + RVA_CUTIN_GATE_A);
    auto* gateB = reinterpret_cast<uint8_t*>(g_base + RVA_CUTIN_GATE_B);
    if (std::memcmp(gateA, ORIG_GATE_A, 3) != 0 || std::memcmp(gateB, ORIG_GATE_B, 3) != 0) {
        LogMsg("[WARN] CutInGate byte mismatch -- disabling cut-in gate bypass");
        return false;
    }
    DWORD oldProt = 0;
    if (!VirtualProtect(gateA, (RVA_CUTIN_GATE_B - RVA_CUTIN_GATE_A) + 3, PAGE_EXECUTE_READWRITE, &oldProt)) {
        LogMsg("[WARN] VirtualProtect failed on CutInGate page");
        return false;
    }
    return true;
}

inline uint8_t* BytePtr(void* p, uintptr_t off) {
    return reinterpret_cast<uint8_t*>(p) + off;
}

void HideQuickBattlePrompt(void* mgr) {
    if (!g_fnQbHide || !mgr) return;
    void* uiMain = *reinterpret_cast<void**>(BytePtr(mgr, 0x9E8));
    if (!uiMain) return;
    void* qbWidget = *reinterpret_cast<void**>(BytePtr(uiMain, 0x1430));
    if (!qbWidget) return;
    g_fnQbHide(qbWidget);
}

int32_t SafeReadAuthState() {
    __try {
        void* authMgr = *reinterpret_cast<void* const*>(g_base + RVA_BATTLE_START_AUTH_MGR);
        if (!authMgr) return -1;
        return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(authMgr) + 0xE8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -2;
    }
}

void __fastcall Hook_UpdateBattleStart(void* mgr) {
    if (!g_cfg.enable || !mgr) {
        g_origBattleStart(mgr);
        return;
    }

    bool bypassCutInGates = false;
    if (g_fastQbMgr == mgr) {
        uint8_t enemySetupDone = *BytePtr(mgr, 0x585);
        uint8_t partySetupDone = *BytePtr(mgr, 0x584);
        if (g_cfg.skipBattleStartIntro && enemySetupDone != 0) {
            float* pStartTimer = reinterpret_cast<float*>(BytePtr(mgr, 0x5E4));
            if (*pStartTimer < 99.0f) {
                *pStartTimer = 99.0f;
            }
        }
        // Only bypass the two cut-in wait gates once BOTH enemy (+0x585) and
        // party (+0x584) setup have completed. All real readiness checks
        // (ui1470>=1, +0x9F8, fighter models) still run normally!
        if (g_cfg.skipEnemyIntroCutIn && g_cutInGatesReady && enemySetupDone != 0 && partySetupDone != 0) {
            bypassCutInGates = true;
            std::memcpy(reinterpret_cast<void*>(g_base + RVA_CUTIN_GATE_A), PATCH_GATE_A, 3);
            std::memcpy(reinterpret_cast<void*>(g_base + RVA_CUTIN_GATE_B), PATCH_GATE_B, 3);
        }
    }

    g_origBattleStart(mgr);

    if (bypassCutInGates) {
        std::memcpy(reinterpret_cast<void*>(g_base + RVA_CUTIN_GATE_A), ORIG_GATE_A, 3);
        std::memcpy(reinterpret_cast<void*>(g_base + RVA_CUTIN_GATE_B), ORIG_GATE_B, 3);
    }

    uint8_t* pQbState = BytePtr(mgr, 0x61B);
    if (g_cfg.autoTriggerQuickBattle && *pQbState == 1) {
        g_fastQbMgr = mgr;
        g_battleStartTick = GetTickCount64();
        g_loggedKill = false;
        g_loggedPhase4 = false;
        g_startFrameCount = 0;

        *pQbState = 2;
        HideQuickBattlePrompt(mgr);

        if (g_cfg.skipBattleStartIntro && *BytePtr(mgr, 0x585) != 0) {
            *reinterpret_cast<float*>(BytePtr(mgr, 0x5E4)) = 99.0f;
        }
        LogDebug("BattleStart: eligible -> qbState=2, authState=%d", SafeReadAuthState());
    } else if (*pQbState == 0 && g_fastQbMgr == mgr) {
        g_fastQbMgr = nullptr;
    }

    if (g_fastQbMgr == mgr) {
        int32_t outerPhase = *reinterpret_cast<int32_t*>(BytePtr(mgr, 0x51C));
        if (outerPhase == 2) {
            LogDebug("BattleStart: entered OuterPhase 2 after %d frames (authState=%d)",
                     g_startFrameCount, SafeReadAuthState());
        } else if (g_cfg.debugLog) {
            ++g_startFrameCount;
            if (g_startFrameCount <= 4 || (g_startFrameCount % 20) == 0) {
                void* uiMain = *reinterpret_cast<void**>(BytePtr(mgr, 0x9E8));
                int32_t ui1470 = uiMain ? *reinterpret_cast<int32_t*>(BytePtr(uiMain, 0x1470)) : -1;
                void* p9F8 = *reinterpret_cast<void**>(BytePtr(mgr, 0x9F8));
                LogDebug("BattleStart f=%d: 584=%u 585=%u ui1470=%d 9F8=%d authState=%d",
                         g_startFrameCount,
                         static_cast<unsigned>(*BytePtr(mgr, 0x584)),
                         static_cast<unsigned>(*BytePtr(mgr, 0x585)),
                         ui1470, p9F8 ? 1 : 0, SafeReadAuthState());
            }
        }
    }
}

void __fastcall Hook_UpdateTurnStart(void* mgr) {
    if (g_cfg.enable && g_cfg.skipQuickBattleCutscene && mgr) {
        int32_t turnNum  = *reinterpret_cast<int32_t*>(BytePtr(mgr, 0x558));
        int32_t subPhase = *reinterpret_cast<int32_t*>(BytePtr(mgr, 0x5B4));
        uint8_t qbState  = *BytePtr(mgr, 0x61B);

        if (turnNum == 1 && subPhase == 0 && qbState == 3) {
            *reinterpret_cast<float*>(BytePtr(mgr, 0x5E8)) = 99.0f;
            LogDebug("TurnStart: qbState=3 -> StartQuickBattle");
        }
    }
    g_origTurnStart(mgr);
}

void __fastcall Hook_UpdateState9(void* mgr) {
    if (!g_cfg.enable || !mgr) {
        g_origState9(mgr);
        return;
    }

    float   dragonTimer = *reinterpret_cast<float*>(BytePtr(mgr, 0x608));
    uint8_t dragonState = *BytePtr(mgr, 0x60C);
    bool    isDragonBoost = (dragonTimer > 0.0f || dragonState != 0);

    if (!isDragonBoost) {
        uint8_t qbState = *BytePtr(mgr, 0x61B);
        if (g_cfg.skipQuickBattleCutscene && qbState == 3) {
            *reinterpret_cast<float*>(BytePtr(mgr, 0x5E8)) = 99.0f;
            g_fastQbMgr = mgr;
        }
        if (g_cfg.skipPostKillAndVictory && qbState == 4 && g_fastQbMgr == mgr) {
            *reinterpret_cast<float*>(BytePtr(mgr, 0x610)) = 0.0f;
        }
    }

    g_origState9(mgr);

    if (!isDragonBoost && g_cfg.skipPostKillAndVictory && g_fastQbMgr == mgr) {
        uint8_t qbState = *BytePtr(mgr, 0x61B);
        if (qbState == 4) {
            *reinterpret_cast<float*>(BytePtr(mgr, 0x610)) = 0.0f;
            *BytePtr(mgr, 0x57C) = 1;
            if (!g_loggedKill) {
                g_loggedKill = true;
                LogDebug("State9: QuickBattleKillAll done -> battleEndReady=1");
            }
        }
    }
}

void __fastcall Hook_UpdateState7(void* mgr) {
    if (g_cfg.enable && g_cfg.skipPostKillAndVictory && mgr && g_fastQbMgr == mgr) {
        uint8_t qbState = *BytePtr(mgr, 0x61B);
        if (qbState == 4) {
            *reinterpret_cast<float*>(BytePtr(mgr, 0x560)) = 0.0f;
            *BytePtr(mgr, 0x57C) = 1;
        }
    }
    g_origState7(mgr);
}

void __fastcall Hook_UpdateOuterPhase4(void* mgr) {
    if (g_cfg.enable && g_cfg.skipPostKillAndVictory && mgr && g_fastQbMgr == mgr) {
        *reinterpret_cast<float*>(BytePtr(mgr, 0x560)) = 0.0f;
        if (!g_loggedPhase4) {
            g_loggedPhase4 = true;
            LogDebug("OuterPhase4: zeroed 5.0s victory wait (+0x560=0)");
        }
    }

    g_origOuterPhase4(mgr);

    if (mgr && g_fastQbMgr == mgr) {
        int32_t outerPhase = *reinterpret_cast<int32_t*>(BytePtr(mgr, 0x51C));
        if (outerPhase != 4) {
            *BytePtr(mgr, 0x57C) = 0;
            LogDebug("OuterPhase4: entered OuterPhase %d (Result/Cleanup)", outerPhase);
            g_fastQbMgr = nullptr;
        }
    }
}

DWORD WINAPI InitThread(LPVOID lpParam) {
    HMODULE hSelf = static_cast<HMODULE>(lpParam);
    std::string dir = GetModuleDir(hSelf);
    LoadConfig(dir);

    if (g_cfg.debugLog) {
        std::string logPath = dir + "\\InstantQuickBattle.log";
        g_logFile = _fsopen(logPath.c_str(), "w", _SH_DENYNO);
    }

    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    LogMsg("=== InstantQuickBattle.asi v4.0 loaded (base=0x%llX) ===", static_cast<unsigned long long>(g_base));
    LogMsg("[Config] Enable=%d AutoTrigger=%d SkipQB=%d SkipStartIntro=%d SkipCutIn=%d SkipVictory=%d Debug=%d",
           g_cfg.enable ? 1 : 0, g_cfg.autoTriggerQuickBattle ? 1 : 0,
           g_cfg.skipQuickBattleCutscene ? 1 : 0, g_cfg.skipBattleStartIntro ? 1 : 0,
           g_cfg.skipEnemyIntroCutIn ? 1 : 0, g_cfg.skipPostKillAndVictory ? 1 : 0,
           g_cfg.debugLog ? 1 : 0);

    if (!g_cfg.enable) {
        LogMsg("[Info] Disabled via INI");
        return 0;
    }

    g_fnQbHide = reinterpret_cast<QbHideFn>(g_base + RVA_QB_HIDE);
    g_cutInGatesReady = PrepareCutInGatePages();

    bool ok1 = InstallAbsHook(g_base + RVA_UPDATE_BATTLE_START, PROLOGUE_BATTLE_START, sizeof(PROLOGUE_BATTLE_START),
                              reinterpret_cast<void*>(&Hook_UpdateBattleStart), reinterpret_cast<void**>(&g_origBattleStart));
    bool ok2 = InstallAbsHook(g_base + RVA_UPDATE_TURN_START, PROLOGUE_TURN_START, sizeof(PROLOGUE_TURN_START),
                              reinterpret_cast<void*>(&Hook_UpdateTurnStart), reinterpret_cast<void**>(&g_origTurnStart));
    bool ok3 = InstallAbsHook(g_base + RVA_UPDATE_STATE9, PROLOGUE_STATE9, sizeof(PROLOGUE_STATE9),
                              reinterpret_cast<void*>(&Hook_UpdateState9), reinterpret_cast<void**>(&g_origState9));
    bool ok4 = InstallAbsHook(g_base + RVA_UPDATE_STATE7, PROLOGUE_STATE7, sizeof(PROLOGUE_STATE7),
                              reinterpret_cast<void*>(&Hook_UpdateState7), reinterpret_cast<void**>(&g_origState7));
    bool ok5 = InstallAbsHook(g_base + RVA_UPDATE_OUTER_PHASE4, PROLOGUE_OUTER_PHASE4, sizeof(PROLOGUE_OUTER_PHASE4),
                              reinterpret_cast<void*>(&Hook_UpdateOuterPhase4), reinterpret_cast<void**>(&g_origOuterPhase4));

    LogMsg("[Hooks] BattleStart=%d TurnStart=%d State9=%d State7=%d OuterPhase4=%d CutInGates=%d",
           ok1 ? 1 : 0, ok2 ? 1 : 0, ok3 ? 1 : 0, ok4 ? 1 : 0, ok5 ? 1 : 0, g_cutInGatesReady ? 1 : 0);
    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
        InitializeCriticalSection(&g_logCs);
        g_logCsInit = true;
        HANDLE hThread = CreateThread(nullptr, 0, InitThread, hinstDLL, 0, nullptr);
        if (hThread) CloseHandle(hThread);
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        if (g_logFile) {
            std::fclose(g_logFile);
            g_logFile = nullptr;
        }
        if (g_logCsInit) {
            DeleteCriticalSection(&g_logCs);
            g_logCsInit = false;
        }
    }
    return TRUE;
}
