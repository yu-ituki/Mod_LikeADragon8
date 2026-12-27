// ItemHighlight.cpp v3.0 - Like a Dragon: Infinite Wealth (likeadragon8.exe)
// Improves visibility of ALL field pickups against bright Hawaii & Yokohama
// backgrounds via 3 surgical layers:
//   1. Native 3D shader highlight presets (g_highlightPresets[42], [46])
//      - Uses high-contrast ACES-resistant saturated colors (deep amber-gold
//        for yellow safes/containers/omikuji; vivid neon magenta for white
//        attache cases/silver safes) so items never wash out to white!
//   2. In-memory ARMP DB patches (treasure_treasure_set, particle_far_fade_default)
//   3. Caller-filtered SpawnWorldParticle hook:
//      - Ground/water shiny dots (0x0002/0x3600/0x44F9): kept at 3.0x (+0.12m)
//      - Containers/cases/safes/omikuji (0x4DAA/0x4DCA/0x4DCB): instead of
//        scaling up sparse glitter (which scattered density), replaces them
//        with the crisp, dense shiny dot (0x0002) hovering cleanly on top of
//        the item (1 handle = zero orphan particles on pickup!), or keeps
//        vanilla sparkle tight at 1.0x when UseShinyDotForContainers=0.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <share.h>
#include <cstdio>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>

#pragma intrinsic(_ReturnAddress)

namespace {

constexpr uintptr_t RVA_HIGHLIGHT_PRESETS         = 0x38C8A70;
constexpr uintptr_t RVA_HIGHLIGHT_COUNT           = 0x38C8A78;
constexpr uintptr_t RVA_GET_DB_TABLE              = 0x14478B0;
constexpr uintptr_t RVA_SPAWN_WORLD_PTCL          = 0x16D0790;
constexpr uintptr_t RVA_SPAWN_TREASURE_PTCL_START = 0x1E9F390;
constexpr uintptr_t RVA_SPAWN_TREASURE_PTCL_END   = 0x1E9F75C;

constexpr uint32_t DB_TREASURE_SET      = 0x0CE9; // treasure_treasure_set.bin
constexpr uint32_t DB_PARTICLE_FAR_FADE = 0x153B; // particle_far_fade_default.bin

constexpr uint32_t PRESET_ITEM_YELLOW   = 42;     // EL_item_yellow
constexpr uint32_t PRESET_ITEM_WHITE    = 46;     // EL_item_white

constexpr uint32_t PTCL_SHINY_DOT       = 0x0002u;

constexpr uint8_t EXPECTED_SPAWN_PTCL_PROLOGUE[16] = {
    0x48, 0x89, 0x5C, 0x24, 0x10,
    0x55, 0x56, 0x57,
    0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
};

struct HighlightParam {
    uint32_t version;         // +0x00
    float    period;          // +0x04
    float    masterRgb[3];    // +0x08
    int32_t  screenOffsetX;   // +0x14
    int32_t  screenOffsetY;   // +0x18
    float    paramA_min;      // +0x1C
    float    color0_min[4];   // +0x20 (RGB + Fresnel exponent in [3])
    float    rimCenter;       // +0x30
    float    rimWidth;        // +0x34
    float    color1_min[3];   // +0x38
    float    rimPow_min;      // +0x44
    float    color2_min[3];   // +0x48
    float    paramA_max;      // +0x54
    float    color0_max[4];   // +0x58
    float    pad_68[2];       // +0x68
    float    color1_max[3];   // +0x70
    float    rimPow_max;      // +0x7C
    float    color2_max[3];   // +0x80
    uint32_t modeFlag;        // +0x8C
};
static_assert(sizeof(HighlightParam) == 0x90, "HighlightParam must be 0x90 bytes");

struct Config {
    bool  enable                     = true;
    float yellowBrightness           = 5.0f;
    float whiteBrightness            = 5.0f;
    float bodyGlowStrength           = 1.0f;
    float rimExponent                = 1.6f;
    bool  useCustomTint              = true;
    // Deep saturated amber-gold (0 blue -> never washes out to white in Hawaii sun)
    float yellowTint[3]              = { 1.00f, 0.52f, 0.00f };
    // Vivid neon magenta (near-0 green -> maximum contrast against white Hawaii & asphalt!)
    float whiteTint[3]               = { 1.00f, 0.05f, 0.82f };
    float minGlowRatio               = 0.65f;
    float pulsePeriodSec             = 0.90f;
    bool  highlightOmikujiAndSand    = true;
    bool  addSparkleToCasesAndHidden = true;
    bool  useShinyDotForContainers   = true;
    float groundDotParticleScale     = 3.0f;
    float groundDotHeightOffset      = 0.12f;
    float containerDotScale          = 2.6f;
    float containerDotHeightOffset   = 0.28f;
    float containerParticleScale     = 1.0f;
    bool  extendParticleFadeDistance = true;
    float fadeDistanceScale          = 3.0f;
    bool  debugLog                   = false;
};

using GetDbTableFn = uint8_t* (__fastcall*)(uint32_t dbId);
using SpawnWorldParticleFn = void* (__fastcall*)(void* pm, uint32_t* outHandle, uint32_t particleId, const float* mat4x4, uint32_t flag);

HMODULE               g_selfModule = nullptr;
uintptr_t             g_base = 0;
Config                g_cfg;
FILE*                 g_logFile = nullptr;
CRITICAL_SECTION      g_logLock;
bool                  g_logLockInit = false;
SpawnWorldParticleFn  g_origSpawnWorldParticle = nullptr;
volatile LONG         g_spawnLogCount = 0;

void LogMsg(const char* fmt, ...) {
    if (!g_logFile) return;
    if (g_logLockInit) EnterCriticalSection(&g_logLock);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_logFile, fmt, args);
    va_end(args);
    std::fputc('\n', g_logFile);
    std::fflush(g_logFile);
    if (g_logLockInit) LeaveCriticalSection(&g_logLock);
}

std::string GetModuleDirectory(HMODULE mod) {
    char path[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(mod, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return ".";
    char* slash = std::strrchr(path, '\\');
    if (slash) *slash = '\0';
    return std::string(path);
}

float ReadIniFloat(const char* section, const char* key, float defVal, const char* iniPath) {
    char buf[64] = {};
    DWORD n = GetPrivateProfileStringA(section, key, "", buf, static_cast<DWORD>(sizeof(buf)), iniPath);
    if (n == 0) return defVal;
    char* endPtr = nullptr;
    float v = std::strtof(buf, &endPtr);
    if (endPtr == buf || !std::isfinite(v)) return defVal;
    return v;
}

bool ReadIniBool(const char* section, const char* key, bool defVal, const char* iniPath) {
    return GetPrivateProfileIntA(section, key, defVal ? 1 : 0, iniPath) != 0;
}

void LoadConfig(const std::string& dir) {
    std::string iniPath = dir + "\\ItemHighlight.ini";
    const char* p = iniPath.c_str();

    g_cfg.enable                     = ReadIniBool("General", "Enable", true, p);
    g_cfg.debugLog                   = ReadIniBool("General", "DebugLog", false, p);

    g_cfg.yellowBrightness           = ReadIniFloat("ShaderHighlight", "YellowBrightness", 5.0f, p);
    g_cfg.whiteBrightness            = ReadIniFloat("ShaderHighlight", "WhiteBrightness", 5.0f, p);
    g_cfg.bodyGlowStrength           = ReadIniFloat("ShaderHighlight", "BodyGlowStrength", 1.0f, p);
    g_cfg.rimExponent                = ReadIniFloat("ShaderHighlight", "RimExponent", 1.6f, p);
    g_cfg.useCustomTint              = ReadIniBool("ShaderHighlight", "UseCustomTint", true, p);
    g_cfg.yellowTint[0]              = ReadIniFloat("ShaderHighlight", "YellowTintR", 1.00f, p);
    g_cfg.yellowTint[1]              = ReadIniFloat("ShaderHighlight", "YellowTintG", 0.52f, p);
    g_cfg.yellowTint[2]              = ReadIniFloat("ShaderHighlight", "YellowTintB", 0.00f, p);
    g_cfg.whiteTint[0]               = ReadIniFloat("ShaderHighlight", "WhiteTintR", 1.00f, p);
    g_cfg.whiteTint[1]               = ReadIniFloat("ShaderHighlight", "WhiteTintG", 0.05f, p);
    g_cfg.whiteTint[2]               = ReadIniFloat("ShaderHighlight", "WhiteTintB", 0.82f, p);
    g_cfg.minGlowRatio               = ReadIniFloat("ShaderHighlight", "MinGlowRatio", 0.65f, p);
    g_cfg.pulsePeriodSec             = ReadIniFloat("ShaderHighlight", "PulsePeriodSec", 0.90f, p);

    g_cfg.highlightOmikujiAndSand    = ReadIniBool("Database", "HighlightOmikujiAndSand", true, p);
    g_cfg.addSparkleToCasesAndHidden = ReadIniBool("Database", "AddSparkleToCasesAndHidden", true, p);
    g_cfg.extendParticleFadeDistance = ReadIniBool("Database", "ExtendParticleFadeDistance", true, p);
    g_cfg.fadeDistanceScale          = ReadIniFloat("Database", "FadeDistanceScale", 3.0f, p);

    g_cfg.useShinyDotForContainers   = ReadIniBool("Particles", "UseShinyDotForContainers", true, p);
    g_cfg.groundDotParticleScale     = ReadIniFloat("Particles", "GroundDotParticleScale", 3.0f, p);
    g_cfg.groundDotHeightOffset      = ReadIniFloat("Particles", "GroundDotHeightOffset", 0.12f, p);
    g_cfg.containerDotScale          = ReadIniFloat("Particles", "ContainerDotScale", 2.6f, p);
    g_cfg.containerDotHeightOffset   = ReadIniFloat("Particles", "ContainerDotHeightOffset", 0.28f, p);
    g_cfg.containerParticleScale     = ReadIniFloat("Particles", "ContainerParticleScale", 1.0f, p);
}

bool SafeWriteBytes(void* dst, const void* src, size_t size) {
    DWORD oldProt = 0;
    if (!VirtualProtect(dst, size, PAGE_READWRITE, &oldProt)) {
        return false;
    }
    std::memcpy(dst, src, size);
    VirtualProtect(dst, size, oldProt, &oldProt);
    return true;
}

bool SafeWriteU16(void* dst, uint16_t val) { return SafeWriteBytes(dst, &val, sizeof(val)); }
bool SafeWriteU32(void* dst, uint32_t val) { return SafeWriteBytes(dst, &val, sizeof(val)); }
bool SafeWriteF32(void* dst, float val)    { return SafeWriteBytes(dst, &val, sizeof(val)); }

bool InstallAbsHook16(uintptr_t targetAddr, const uint8_t* expectedPrologue, void* detourFunc, void** outTrampoline) {
    auto* target = reinterpret_cast<uint8_t*>(targetAddr);
    if (std::memcmp(target, expectedPrologue, 16) != 0) {
        LogMsg("[ERROR] Prologue mismatch at 0x%llX", static_cast<unsigned long long>(targetAddr));
        return false;
    }

    auto* tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) {
        LogMsg("[ERROR] VirtualAlloc failed for trampoline");
        return false;
    }

    std::memcpy(tramp, target, 16);
    tramp[16] = 0xFF;
    tramp[17] = 0x25;
    tramp[18] = 0x00;
    tramp[19] = 0x00;
    tramp[20] = 0x00;
    tramp[21] = 0x00;
    uint64_t resumeAddr = targetAddr + 16;
    std::memcpy(tramp + 22, &resumeAddr, sizeof(resumeAddr));

    uint8_t patch[16];
    patch[0] = 0xFF;
    patch[1] = 0x25;
    patch[2] = 0x00;
    patch[3] = 0x00;
    patch[4] = 0x00;
    patch[5] = 0x00;
    uint64_t detourAddr = reinterpret_cast<uint64_t>(detourFunc);
    std::memcpy(patch + 6, &detourAddr, sizeof(detourAddr));
    patch[14] = 0x90;
    patch[15] = 0x90;

    DWORD oldProt = 0;
    if (!VirtualProtect(target, 16, PAGE_EXECUTE_READWRITE, &oldProt)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        LogMsg("[ERROR] VirtualProtect failed at 0x%llX", static_cast<unsigned long long>(targetAddr));
        return false;
    }

    std::memcpy(target, patch, 16);
    FlushInstructionCache(GetCurrentProcess(), target, 16);
    VirtualProtect(target, 16, oldProt, &oldProt);

    *outTrampoline = tramp;
    return true;
}

void* __fastcall Hook_SpawnWorldParticle(void* pm, uint32_t* outHandle, uint32_t particleId, const float* mat4x4, uint32_t flag) {
    uintptr_t retAddr = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (g_cfg.enable &&
        mat4x4 != nullptr &&
        retAddr >= g_base + RVA_SPAWN_TREASURE_PTCL_START &&
        retAddr <  g_base + RVA_SPAWN_TREASURE_PTCL_END) {

        bool isGroundDot = (particleId == 0x0002u || particleId == 0x3600u || particleId == 0x44F9u);
        uint32_t outId = particleId;
        float scale = 1.0f;
        float yOff  = 0.0f;

        if (isGroundDot) {
            scale = g_cfg.groundDotParticleScale;
            yOff  = g_cfg.groundDotHeightOffset;
        } else if (g_cfg.useShinyDotForContainers) {
            // Replace sparse/wide container glitter (0x4DAA/0x4DCA/0x4DCB) with
            // the crisp, high-density shiny dot (0x0002) right above the item!
            // Single handle => 100% clean despawn the moment the item is picked up.
            outId = PTCL_SHINY_DOT;
            scale = g_cfg.containerDotScale;
            yOff  = g_cfg.containerDotHeightOffset;
        } else {
            scale = g_cfg.containerParticleScale;
            yOff  = 0.0f;
        }

        if (outId != particleId || scale != 1.0f || yOff != 0.0f) {
            alignas(16) float scaled[16];
            std::memcpy(scaled, mat4x4, sizeof(scaled));

            if (scale > 0.05f && scale != 1.0f) {
                scaled[0] *= scale; scaled[1] *= scale; scaled[2]  *= scale;
                scaled[4] *= scale; scaled[5] *= scale; scaled[6]  *= scale;
                scaled[8] *= scale; scaled[9] *= scale; scaled[10] *= scale;
            }
            scaled[13] += yOff;

            if (g_cfg.debugLog) {
                LONG n = InterlockedIncrement(&g_spawnLogCount);
                if (n <= 16) {
                    LogMsg("[Particle] Treasure #%ld: id=0x%04X->0x%04X scale=%.2f yOff=%.2f pos=(%.1f, %.1f, %.1f)",
                           n, particleId, outId, scale, yOff, scaled[12], scaled[13], scaled[14]);
                }
            }
            return g_origSpawnWorldParticle(pm, outHandle, outId, scaled, flag);
        }
    }

    return g_origSpawnWorldParticle(pm, outHandle, particleId, mat4x4, flag);
}

void EnhancePreset(HighlightParam* p, uint32_t index, const char* name, float brightness, const float tint[3], float minBaseMag) {
    if (!p) return;

    HighlightParam orig = *p;
    LogMsg("[Shader] Preset %u (%s) BEFORE: period=%.2f master=(%.2f,%.2f,%.2f) c0_min=(%.2f,%.2f,%.2f,%.2f) c0_max=(%.2f,%.2f,%.2f,%.2f) c1_max=(%.2f,%.2f,%.2f)",
           index, name, orig.period,
           orig.masterRgb[0], orig.masterRgb[1], orig.masterRgb[2],
           orig.color0_min[0], orig.color0_min[1], orig.color0_min[2], orig.color0_min[3],
           orig.color0_max[0], orig.color0_max[1], orig.color0_max[2], orig.color0_max[3],
           orig.color1_max[0], orig.color1_max[1], orig.color1_max[2]);

    HighlightParam mod = orig;

    float mag = orig.masterRgb[0];
    if (orig.masterRgb[1] > mag) mag = orig.masterRgb[1];
    if (orig.masterRgb[2] > mag) mag = orig.masterRgb[2];
    if (mag < minBaseMag) mag = minBaseMag;

    if (g_cfg.useCustomTint) {
        mod.masterRgb[0] = mag * tint[0] * brightness;
        mod.masterRgb[1] = mag * tint[1] * brightness;
        mod.masterRgb[2] = mag * tint[2] * brightness;
    } else {
        float origMax = orig.masterRgb[0];
        if (orig.masterRgb[1] > origMax) origMax = orig.masterRgb[1];
        if (orig.masterRgb[2] > origMax) origMax = orig.masterRgb[2];
        float scale = (origMax > 0.01f) ? (mag / origMax) : 1.0f;
        mod.masterRgb[0] = orig.masterRgb[0] * scale * brightness;
        mod.masterRgb[1] = orig.masterRgb[1] * scale * brightness;
        mod.masterRgb[2] = orig.masterRgb[2] * scale * brightness;
    }

    if (g_cfg.pulsePeriodSec > 0.05f) {
        mod.period = g_cfg.pulsePeriodSec;
    }

    float body = g_cfg.bodyGlowStrength;
    if (body < 0.0f) body = 0.0f;
    if (body > 2.5f) body = 2.5f;

    float ratio = g_cfg.minGlowRatio;
    if (ratio < 0.0f) ratio = 0.0f;
    if (ratio > 1.0f) ratio = 1.0f;

    for (int i = 0; i < 3; ++i) {
        if (g_cfg.useCustomTint) {
            // Set exact saturated tint on both c0 and c1 so ACES HDR never washes
            // out the color to pale white against sunny Hawaii backgrounds!
            mod.color0_max[i] = body * tint[i];
            mod.color1_max[i] = body * tint[i];
        } else {
            if (mod.color0_max[i] < body) mod.color0_max[i] = body;
            if (mod.color1_max[i] < body) mod.color1_max[i] = body;
        }
        mod.color0_min[i] = mod.color0_max[i] * ratio;
        mod.color1_min[i] = mod.color1_max[i] * ratio;
        if (mod.color2_min[i] < mod.color2_max[i] * ratio) {
            mod.color2_min[i] = mod.color2_max[i] * ratio;
        }
    }

    if (g_cfg.rimExponent > 0.2f && mod.color0_min[3] > g_cfg.rimExponent) {
        mod.color0_min[3] = g_cfg.rimExponent;
    }

    if (mod.paramA_min < mod.paramA_max * ratio) {
        mod.paramA_min = mod.paramA_max * ratio;
    }

    if (SafeWriteBytes(p, &mod, sizeof(mod))) {
        LogMsg("[Shader] Preset %u (%s) AFTER : period=%.2f master=(%.2f,%.2f,%.2f) c0_min=(%.2f,%.2f,%.2f,%.2f) c0_max=(%.2f,%.2f,%.2f,%.2f) c1_max=(%.2f,%.2f,%.2f)",
               index, name, mod.period,
               mod.masterRgb[0], mod.masterRgb[1], mod.masterRgb[2],
               mod.color0_min[0], mod.color0_min[1], mod.color0_min[2], mod.color0_min[3],
               mod.color0_max[0], mod.color0_max[1], mod.color0_max[2], mod.color0_max[3],
               mod.color1_max[0], mod.color1_max[1], mod.color1_max[2]);
    } else {
        LogMsg("[ERROR] Failed to write preset %u", index);
    }
}

uint8_t* SafeCallGetDbTable(uint32_t dbId) {
    __try {
        auto fn = reinterpret_cast<GetDbTableFn>(g_base + RVA_GET_DB_TABLE);
        return fn(dbId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool TryGetHighlightPresets(HighlightParam** outPtr, uint32_t* outCount) {
    __try {
        HighlightParam* ptr = *reinterpret_cast<HighlightParam* const*>(g_base + RVA_HIGHLIGHT_PRESETS);
        uint32_t count = *reinterpret_cast<const uint32_t*>(g_base + RVA_HIGHLIGHT_COUNT);
        if (!ptr || count <= PRESET_ITEM_WHITE) return false;
        if (ptr[PRESET_ITEM_YELLOW].period <= 0.0f || ptr[PRESET_ITEM_WHITE].period <= 0.0f) return false;
        *outPtr = ptr;
        *outCount = count;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool PatchTreasureSetDb(uint8_t* table, int* outHighlightPatched, int* outParticlePatched) {
    __try {
        uint32_t hdrOff = *reinterpret_cast<const uint32_t*>(table + 0x10);
        const uint8_t* hdr = table + hdrOff;
        uint32_t nrows = *reinterpret_cast<const uint32_t*>(hdr + 0x00);
        uint32_t flags = *reinterpret_cast<const uint32_t*>(hdr + 0x20);
        if (nrows == 0 || nrows > 10000 || (flags & 0x40000000u) == 0) {
            return false;
        }
        uint32_t rowPtrsOff = *reinterpret_cast<const uint32_t*>(hdr + 0x1C);
        const uint32_t* rowPtrs = reinterpret_cast<const uint32_t*>(table + rowPtrsOff);

        int hlCount = 0;
        int ptCount = 0;
        for (uint32_t i = 0; i < nrows; ++i) {
            if (rowPtrs[i] == 0) continue;
            uint8_t* row = table + rowPtrs[i];
            uint16_t assetId     = *reinterpret_cast<const uint16_t*>(row + 0x08);
            uint16_t particleId  = *reinterpret_cast<const uint16_t*>(row + 0x0A);
            uint32_t boxType     = *reinterpret_cast<const uint32_t*>(row + 0x0C);
            uint32_t highlightId = *reinterpret_cast<const uint32_t*>(row + 0x18);

            if (g_cfg.highlightOmikujiAndSand) {
                if ((boxType == 15u || boxType == 9u) && highlightId == 0u) {
                    if (SafeWriteU32(row + 0x18, PRESET_ITEM_YELLOW)) {
                        ++hlCount;
                    }
                }
            }

            if (g_cfg.addSparkleToCasesAndHidden && particleId == 0u) {
                uint16_t newParticle = 0u;
                if (assetId != 0u &&
                    (boxType == 13u || boxType == 23u || boxType == 24u || boxType == 25u || boxType == 35u || boxType == 5u)) {
                    newParticle = 0x4DAAu;
                } else if (boxType == 9u || boxType == 18u || boxType == 21u) {
                    newParticle = 0x0002u;
                }

                if (newParticle != 0u && SafeWriteU16(row + 0x0A, newParticle)) {
                    ++ptCount;
                }
            }
        }

        *outHighlightPatched = hlCount;
        *outParticlePatched = ptCount;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool PatchParticleFarFadeDb(uint8_t* table, float* outOldOff, float* outOldDis, float* outNewOff, float* outNewDis) {
    __try {
        uint32_t hdrOff = *reinterpret_cast<const uint32_t*>(table + 0x10);
        const uint8_t* hdr = table + hdrOff;
        uint32_t nrows = *reinterpret_cast<const uint32_t*>(hdr + 0x00);
        uint32_t flags = *reinterpret_cast<const uint32_t*>(hdr + 0x20);
        if (nrows == 0 || nrows > 100 || (flags & 0x40000000u) == 0) {
            return false;
        }
        uint32_t rowPtrsOff = *reinterpret_cast<const uint32_t*>(hdr + 0x1C);
        const uint32_t* rowPtrs = reinterpret_cast<const uint32_t*>(table + rowPtrsOff);
        if (rowPtrs[0] == 0) return false;

        uint8_t* row0 = table + rowPtrs[0];
        float oldOff = *reinterpret_cast<const float*>(row0 + 0x04);
        float oldDis = *reinterpret_cast<const float*>(row0 + 0x08);
        if (oldOff <= 1.0f || oldOff > 1000.0f || oldDis <= 1.0f || oldDis > 1000.0f) {
            return false;
        }

        float scale = g_cfg.fadeDistanceScale;
        if (scale < 1.0f) scale = 1.0f;
        if (scale > 10.0f) scale = 10.0f;

        float newOff = oldOff * scale;
        float newDis = oldDis * scale;
        if (!SafeWriteF32(row0 + 0x04, newOff)) return false;
        if (!SafeWriteF32(row0 + 0x08, newDis)) return false;

        *outOldOff = oldOff;
        *outOldDis = oldDis;
        *outNewOff = newOff;
        *outNewDis = newDis;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

DWORD WINAPI InitThread(LPVOID) {
    std::string dir = GetModuleDirectory(g_selfModule);
    LoadConfig(dir);

    if (g_cfg.debugLog) {
        std::string logPath = dir + "\\ItemHighlight.log";
        g_logFile = _fsopen(logPath.c_str(), "w", _SH_DENYNO);
    }

    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    LogMsg("=== ItemHighlight.asi v3.0 loaded (base=0x%llX) ===", static_cast<unsigned long long>(g_base));
    LogMsg("[Config] Enable=%d YellowBright=%.2f WhiteBright=%.2f BodyGlow=%.2f RimExp=%.2f CustomTint=%d MinGlow=%.2f Period=%.2f",
           g_cfg.enable ? 1 : 0, g_cfg.yellowBrightness, g_cfg.whiteBrightness,
           g_cfg.bodyGlowStrength, g_cfg.rimExponent,
           g_cfg.useCustomTint ? 1 : 0, g_cfg.minGlowRatio, g_cfg.pulsePeriodSec);
    LogMsg("[Config] ShinyDotForContainers=%d GroundScale=%.2f GroundYOff=%.2f ContainerDotScale=%.2f ContainerDotYOff=%.2f FadeScale=%.2f",
           g_cfg.useShinyDotForContainers ? 1 : 0, g_cfg.groundDotParticleScale, g_cfg.groundDotHeightOffset,
           g_cfg.containerDotScale, g_cfg.containerDotHeightOffset, g_cfg.fadeDistanceScale);

    if (!g_cfg.enable) {
        LogMsg("[Info] Disabled via ItemHighlight.ini");
        return 0;
    }

    if (InstallAbsHook16(g_base + RVA_SPAWN_WORLD_PTCL,
                         EXPECTED_SPAWN_PTCL_PROLOGUE,
                         reinterpret_cast<void*>(&Hook_SpawnWorldParticle),
                         reinterpret_cast<void**>(&g_origSpawnWorldParticle))) {
        LogMsg("[OK] Hooked SpawnWorldParticle at 0x%llX",
               static_cast<unsigned long long>(g_base + RVA_SPAWN_WORLD_PTCL));
    } else {
        LogMsg("[WARN] Failed to hook SpawnWorldParticle");
    }

    bool presetsDone = false;
    bool treasureDbDone = false;
    bool fadeDbDone = !g_cfg.extendParticleFadeDistance;

    for (int attempt = 0; attempt < 600; ++attempt) {
        if (!presetsDone) {
            HighlightParam* presets = nullptr;
            uint32_t count = 0;
            if (TryGetHighlightPresets(&presets, &count)) {
                LogMsg("[OK] Found g_highlightPresets=%p (count=%u) at attempt %d",
                       static_cast<void*>(presets), count, attempt);
                EnhancePreset(&presets[PRESET_ITEM_YELLOW], PRESET_ITEM_YELLOW, "EL_item_yellow",
                              g_cfg.yellowBrightness, g_cfg.yellowTint, 4.0f);
                EnhancePreset(&presets[PRESET_ITEM_WHITE], PRESET_ITEM_WHITE, "EL_item_white",
                              g_cfg.whiteBrightness, g_cfg.whiteTint, 3.5f);
                presetsDone = true;
            }
        }

        if (presetsDone && !treasureDbDone) {
            uint8_t* tbl = SafeCallGetDbTable(DB_TREASURE_SET);
            if (tbl) {
                int hlPatched = 0, ptPatched = 0;
                if (PatchTreasureSetDb(tbl, &hlPatched, &ptPatched)) {
                    LogMsg("[OK] Patched treasure_treasure_set (0x%X): +%d highlight rows, +%d sparkle rows",
                           DB_TREASURE_SET, hlPatched, ptPatched);
                    treasureDbDone = true;
                }
            }
        }

        if (presetsDone && !fadeDbDone) {
            uint8_t* tbl = SafeCallGetDbTable(DB_PARTICLE_FAR_FADE);
            if (tbl) {
                float o1 = 0, o2 = 0, n1 = 0, n2 = 0;
                if (PatchParticleFarFadeDb(tbl, &o1, &o2, &n1, &n2)) {
                    LogMsg("[OK] Patched particle_far_fade_default (0x%X): %.1f/%.1f -> %.1f/%.1f m",
                           DB_PARTICLE_FAR_FADE, o1, o2, n1, n2);
                    fadeDbDone = true;
                }
            }
        }

        if (presetsDone && treasureDbDone && fadeDbDone) {
            LogMsg("=== All ItemHighlight v3.0 layers active ===");
            break;
        }
        Sleep(200);
    }

    if (!presetsDone || !treasureDbDone || !fadeDbDone) {
        LogMsg("[WARN] Init timeout: presets=%d treasureDb=%d fadeDb=%d",
               presetsDone ? 1 : 0, treasureDbDone ? 1 : 0, fadeDbDone ? 1 : 0);
    }

    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_selfModule = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InitializeCriticalSection(&g_logLock);
        g_logLockInit = true;
        HANDLE hThread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (hThread) CloseHandle(hThread);
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        if (g_logFile) {
            std::fclose(g_logFile);
            g_logFile = nullptr;
        }
        if (g_logLockInit) {
            DeleteCriticalSection(&g_logLock);
            g_logLockInit = false;
        }
    }
    return TRUE;
}
