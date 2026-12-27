#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <share.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <mutex>

// ============================================================================
// Like a Dragon: Infinite Wealth (likeadragon8.exe) - RadioOverhaul.asi v2.2
// ============================================================================
// Verified RVAs (ImageBase 0x140000000):
//   sound_portable_music_player::play   = 0x18FD960 (14-byte safe prologue)
//   sound_portable_music_player::stop   = 0x18FDB40 (16-byte safe prologue)
//   sound_portable_music_player::update = 0x18FDCD0 (15-byte safe prologue)
//   sound_voice::update_volume          = 0x19019F0 (14-byte safe prologue; ONLY caller of criAtomExPlayer_SetVolume)
//   sound_manager::get_time             = 0x18EC0A0
//   sound_category::get_vol_group       = 0x191CF60
//   sound_ctx mutex lock / unlock       = 0x499580 / 0x4996F0
//   criAtomExPlayer_Pause thunk         = 0x28D0A80 (ALL 8 pause sites check voice->flags & 0x08)
//   get_singleton_entity_handle         = 0xFDA990  (ent_0x1 = game_var_manager)
//   game_var_manager::get_bool          = 0x15BCDE0 (bounds-checked O(1) read of game_var.bin flags)
//   get_game_mode_obj                   = 0x1369830
//   entity_slot_table                   = 0x38E6300
//
// Internal calls inside pmp_update (0x18FDCD0) that trigger pause (state 1->2):
//   0x18FDD5B / 0x18FDD6D : call 0x13678B0 (get_game_mode -> checks 0x0B / 0x44)
//   0x18FDE51             : call 0x18D0C00 (ent_0x85 exclusion_control::is_permitted(0x6D))
//   0x18FDFEA             : call 0x1E880F0 (ent_0x97 state check)
//   0x18FE12D             : call 0x18ED680 (sound_manager bgm check == 0x30000/0x30002)
// ============================================================================

static constexpr uintptr_t RVA_PMP_PLAY           = 0x18FD960;
static constexpr uintptr_t RVA_PMP_STOP           = 0x18FDB40;
static constexpr uintptr_t RVA_PMP_UPDATE         = 0x18FDCD0;
static constexpr uintptr_t RVA_VOICE_UPDATE_VOL   = 0x19019F0;
static constexpr uintptr_t RVA_SM_GETTIME         = 0x18EC0A0;
static constexpr uintptr_t RVA_GET_VOL_GROUP      = 0x191CF60;
static constexpr uintptr_t RVA_MUTEX_LOCK         = 0x499580;
static constexpr uintptr_t RVA_MUTEX_UNLOCK       = 0x4996F0;
static constexpr uintptr_t RVA_CRI_PLAYER_PAUSE   = 0x28D0A80;
static constexpr uintptr_t RVA_GET_SINGLETON_ENT  = 0xFDA990;
static constexpr uintptr_t RVA_GET_GAME_VAR_BOOL  = 0x15BCDE0;
static constexpr uintptr_t RVA_GET_MODE_OBJ       = 0x1369830;
static constexpr uintptr_t RVA_ENTITY_TABLE       = 0x38E6300;

static constexpr uintptr_t RVA_PMP_MODE_CALL1     = 0x18FDD5B;
static constexpr uintptr_t RVA_PMP_MODE_CALL2     = 0x18FDD6D;
static constexpr uintptr_t RVA_PMP_CHK85_CALL     = 0x18FDE51;
static constexpr uintptr_t RVA_PMP_CHK97_CALL     = 0x18FDFEA;
static constexpr uintptr_t RVA_PMP_CHKBGM_CALL    = 0x18FE12D;

static constexpr uintptr_t RVA_FN_CHK85           = 0x18D0C00;
static constexpr uintptr_t RVA_FN_CHK97           = 0x1E880F0;
static constexpr uintptr_t RVA_FN_CHKBGM          = 0x18ED680;

static constexpr uintptr_t RET_MANUAL_STOP        = 0x66E9F8;
static constexpr uintptr_t RET_TRACK_CHANGE       = 0x66EAED;
static constexpr uintptr_t RET_HUD_HIDE           = 0x66AC4C;
static constexpr uintptr_t RET_HUD_DESTROY        = 0x66CA1F;
static constexpr uintptr_t RET_EVENT_STOP         = 0x10D318D;

// Offsets inside sound_portable_music_player (e_entity_uid = 0x104)
static constexpr size_t OFF_PMP_SM_HANDLE     = 0xC0;
static constexpr size_t OFF_PMP_PLAY_HANDLE   = 0xC4;
static constexpr size_t OFF_PMP_RESORT_HANDLE = 0xC8;
static constexpr size_t OFF_PMP_TRACK_ID      = 0xCC;
static constexpr size_t OFF_PMP_RESUME_MS     = 0xD0;
static constexpr size_t OFF_PMP_STATE         = 0xD4;

// Offsets inside sound_manager & sound_ctx & sound_voice
static constexpr size_t OFF_SM_SOUND_CTX      = 0x238;
static constexpr size_t OFF_SM_FLAGS          = 0x288;
static constexpr size_t OFF_CTX_VOICE_SLOTS   = 0x38;   // void* slots[0x80], indexed by (handle >> 16) & 0xFF
static constexpr size_t OFF_CTX_MUTEX         = 0x440;
static constexpr size_t OFF_VOICE_PLAYER      = 0x20;   // criAtomExPlayer wrapper*
static constexpr size_t OFF_VOICE_CUE_ID      = 0x50;   // uint32_t cue_id
static constexpr size_t OFF_VOICE_HANDLE      = 0x5C;   // uint32_t play_handle
static constexpr size_t OFF_VOICE_CAT_ID      = 0x60;   // uint32_t category_id (0x00..0x92)
static constexpr size_t OFF_VOICE_VOLUME      = 0x64;   // float base volume
static constexpr size_t OFF_VOICE_FLAGS       = 0x6C;   // uint32_t flags (bit 3 = 0x08 pause-immune, bit 8 = 0x100 paused)
static constexpr size_t OFF_VOICE_VOL_GROUP   = 0xA8;   // uint32_t volume group (2/5=BGM, 3=SE, 4=VOICE, 7/8=MUSIC/RADIO)

static constexpr uint32_t CAT_COUNT           = 0x93;
static constexpr uint32_t CAT_ADV_RADIO       = 0x83;

// Config loaded from RadioOverhaul.ini
struct Config {
    bool  rememberPosition      = true;
    bool  preventAutoStop       = true;
    bool  allowDuringBattle     = true;
    bool  allowDuringCasualTalk = true;
    bool  stopOnEvents          = true;
    float battleBgmVolume       = 0.30f;
    float battleSeVolume        = 0.45f;
    float battleVoiceVolume     = 0.45f;
    bool  debugLog              = false;
};

static Config g_cfg;
static uintptr_t g_base = 0;
static HMODULE g_selfModule = nullptr;
static FILE* g_logFile = nullptr;
static std::mutex g_logMutex;
static std::mutex g_stateMutex;

// Persistent radio state across area transitions / entity teardown
static std::unordered_map<uint32_t, int32_t> g_savedPos;
static bool      g_userWantsPlaying      = false;
static uint32_t  g_lastTrackId           = 0;
static bool      g_pausedByEventStop     = false;
static ULONGLONG g_eventStopResumeAfter  = 0;
static bool      g_internalCall          = false;
static bool      g_wasInBattle           = false;

// Thread-safe atomic state shared with Hook_VoiceUpdateVolume
static std::atomic<bool>     g_battleDuckOn{ false };
static std::atomic<uint32_t> g_activeRadioHandle{ 0 };
static std::atomic<uint32_t> g_activeResortHandle{ 0 };
static std::atomic<uint8_t>  g_catVolGroupCache[CAT_COUNT];
static std::atomic<uint32_t> g_duckUpdatesBgm{ 0 };
static std::atomic<uint32_t> g_duckUpdatesSe{ 0 };
static std::atomic<uint32_t> g_duckUpdatesVoice{ 0 };
static std::atomic<uint32_t> g_duckSkippedRadio{ 0 };

// Per-frame state inside Hook_PmpUpdate
static uint8_t  g_frameRealChk85    = 1;
static uint8_t  g_frameRealChk97    = 0;
static uint32_t g_frameRealChkBgm   = 0;
static bool     g_frameEventActive  = false;
static uint32_t g_frameEventTag     = 0;
static uint32_t g_frameRealMode     = 0;
static bool     g_frameInBattle     = false;

// Last logged values (to keep log concise and clean)
static uint32_t g_lastLoggedMode     = 0xFFFFFFFF;
static int32_t  g_lastLoggedState    = -1;
static uint64_t g_lastLoggedSmFlags  = 0xFFFFFFFFFFFFFFFFULL;
static uint8_t  g_lastLoggedChk85    = 0xFF;
static uint8_t  g_lastLoggedChk97    = 0xFF;
static uint32_t g_lastLoggedChkBgm   = 0xFFFFFFFF;
static uint32_t g_lastLoggedEvTag    = 0xFFFFFFFF;
static DWORD    g_lastPosSampleTick  = 0;
static bool     g_lastDuckLogged     = false;

// Function pointer typedefs
using FnPmpPlay          = void(__fastcall*)(void* pmp, uint32_t cue_id, int32_t start_time_ms);
using FnPmpStop          = void(__fastcall*)(void* pmp, uint8_t save_position);
using FnPmpUpdate        = void(__fastcall*)(void* pmp);
using FnVoiceUpdateVol   = void(__fastcall*)(void* voice);
using FnSmGetTime        = int64_t(__fastcall*)(void* sound_mgr, uint32_t* play_handle);
using FnGetVolGroup      = uint32_t(__fastcall*)(uint32_t catId);
using FnMutexOp          = void(__fastcall*)(void* mutexObj);
using FnCriPlayerPause   = void(__fastcall*)(void* playerWrap, uint8_t pause);
using FnGetSingletonEnt  = uint32_t*(__fastcall*)(uint32_t* outHandle, uint32_t uid);
using FnGetGameVarBool   = uint8_t(__fastcall*)(void* ent1, uint32_t varId);
using FnGetModeObj       = uint32_t*(__fastcall*)();
using FnChk85            = uint8_t(__fastcall*)(void* ent, uint32_t permId);
using FnChk97            = uint8_t(__fastcall*)(void* ent);
using FnChkBgm           = uint32_t(__fastcall*)(void* sm, void* bgmSlot);

static FnPmpPlay         g_origPlay           = nullptr;
static FnPmpStop         g_origStop           = nullptr;
static FnPmpUpdate       g_origUpdate         = nullptr;
static FnVoiceUpdateVol  g_origVoiceUpdateVol = nullptr;
static FnSmGetTime       g_smGetTime          = nullptr;
static FnGetVolGroup     g_fnGetVolGroup      = nullptr;
static FnMutexOp         g_fnMutexLock        = nullptr;
static FnMutexOp         g_fnMutexUnlock      = nullptr;
static FnCriPlayerPause  g_fnCriPlayerPause   = nullptr;
static FnGetSingletonEnt g_fnGetSingletonEnt  = nullptr;
static FnGetGameVarBool  g_fnGetGameVarBool   = nullptr;
static FnGetModeObj      g_getModeObj         = nullptr;
static FnChk85           g_fnChk85            = nullptr;
static FnChk97           g_fnChk97            = nullptr;
static FnChkBgm          g_fnChkBgm           = nullptr;

// ============================================================================
// Logging (opened with _SH_DENYNO so it can be read live while game runs)
// ============================================================================
static void Log(const char* fmt, ...) {
    if (!g_cfg.debugLog) return;
    std::lock_guard<std::mutex> lk(g_logMutex);
    if (!g_logFile) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_logFile, "[%02u:%02u:%02u.%03u] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_logFile, fmt, ap);
    va_end(ap);
    fprintf(g_logFile, "\n");
    fflush(g_logFile);
}

static float ReadIniFloat(const char* section, const char* key, float defVal, const char* iniPath) {
    char buf[64] = {};
    GetPrivateProfileStringA(section, key, "", buf, sizeof(buf), iniPath);
    if (buf[0] == '\0') return defVal;
    float v = static_cast<float>(atof(buf));
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    return v;
}

static void OpenLogAndLoadConfig() {
    char path[MAX_PATH] = {};
    GetModuleFileNameA(g_selfModule, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    std::string dir = slash ? std::string(path, slash - path + 1) : std::string();

    std::string iniPath = dir + "RadioOverhaul.ini";
    g_cfg.rememberPosition      = GetPrivateProfileIntA("RadioOverhaul", "RememberPosition", 1, iniPath.c_str()) != 0;
    g_cfg.preventAutoStop       = GetPrivateProfileIntA("RadioOverhaul", "PreventAutoStop", 1, iniPath.c_str()) != 0;
    g_cfg.allowDuringBattle     = GetPrivateProfileIntA("RadioOverhaul", "AllowDuringBattle", 1, iniPath.c_str()) != 0;
    g_cfg.allowDuringCasualTalk = GetPrivateProfileIntA("RadioOverhaul", "AllowDuringCasualTalk", 1, iniPath.c_str()) != 0;
    g_cfg.stopOnEvents          = GetPrivateProfileIntA("RadioOverhaul", "StopOnEvents", 1, iniPath.c_str()) != 0;
    g_cfg.battleBgmVolume       = ReadIniFloat("RadioOverhaul", "BattleBgmVolume",   0.30f, iniPath.c_str());
    g_cfg.battleSeVolume        = ReadIniFloat("RadioOverhaul", "BattleSeVolume",    0.45f, iniPath.c_str());
    g_cfg.battleVoiceVolume     = ReadIniFloat("RadioOverhaul", "BattleVoiceVolume", 0.45f, iniPath.c_str());
    g_cfg.debugLog              = GetPrivateProfileIntA("RadioOverhaul", "DebugLog", 0, iniPath.c_str()) != 0;

    if (g_cfg.debugLog) {
        std::string logPath = dir + "RadioOverhaul.log";
        g_logFile = _fsopen(logPath.c_str(), "w", _SH_DENYNO);
    }
}

// ============================================================================
// Entity handle & voice lookup helpers
// ============================================================================
static void* ResolveEntityHandle(uint32_t handle) {
    if (handle == 0) return nullptr;
    uint32_t idx = handle & 0xFFFFF;
    if (idx >= 0x80000) return nullptr;
    uint16_t gen = static_cast<uint16_t>(handle >> 20);
    uintptr_t slot = g_base + RVA_ENTITY_TABLE + (static_cast<uintptr_t>(idx) << 5);
    uint16_t slotGen = *reinterpret_cast<uint16_t*>(slot + 0x08);
    uint16_t slotState = *reinterpret_cast<uint16_t*>(slot + 0x0C);
    if (slotGen != gen || slotState != 3) return nullptr;
    return *reinterpret_cast<void**>(slot);
}

static void* GetGameVarManager() {
    if (!g_fnGetSingletonEnt) return nullptr;
    uint32_t h = 0;
    uint32_t* ph = g_fnGetSingletonEnt(&h, 1);
    uint32_t raw = ph ? *ph : 0;
    if (ph) *ph = 0;
    return ResolveEntityHandle(raw);
}

static uint32_t GetCurrentGameMode() {
    if (!g_getModeObj) return 0;
    uint32_t* obj = g_getModeObj();
    return obj ? *obj : 0;
}

// Caller MUST hold sound_ctx + OFF_CTX_MUTEX when calling FindVoiceByHandleUnlocked!
static void* FindVoiceByHandleUnlocked(void* ctx, uint32_t handle) {
    if (!ctx || handle == 0) return nullptr;
    uint32_t slot = (handle >> 16) & 0xFFu;
    if (slot >= 0x80u) return nullptr;
    void* voice = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ctx) + OFF_CTX_VOICE_SLOTS + static_cast<size_t>(slot) * 8);
    if (!voice) return nullptr;
    if (*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(voice) + OFF_VOICE_HANDLE) != handle) return nullptr;
    return voice;
}

static void SetVoicePauseImmune(void* sm, uint32_t handle, bool immune, const char* tag) {
    if (!sm || handle == 0 || !g_fnMutexLock || !g_fnMutexUnlock) return;
    void* ctx = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(sm) + OFF_SM_SOUND_CTX);
    if (!ctx) return;

    void* ctxMutex = reinterpret_cast<uint8_t*>(ctx) + OFF_CTX_MUTEX;
    g_fnMutexLock(ctxMutex);

    if (void* voice = FindVoiceByHandleUnlocked(ctx, handle)) {
        uint8_t* v = reinterpret_cast<uint8_t*>(voice);
        uint32_t* flags = reinterpret_cast<uint32_t*>(v + OFF_VOICE_FLAGS);
        if (immune) {
            bool wasPaused = ((*flags & 0x100u) != 0);
            bool newlySet  = ((*flags & 0x08u) == 0);
            *flags |= 0x08u; // Bit 3 (0x08): pause-immune across ALL 8 criAtomExPlayer_Pause paths
            if (wasPaused) {
                *flags &= ~0x100u;
                void* playerWrap = *reinterpret_cast<void**>(v + OFF_VOICE_PLAYER);
                if (playerWrap && g_fnCriPlayerPause) {
                    g_fnCriPlayerPause(playerWrap, 0);
                }
            }
            if (newlySet || wasPaused) {
                uint32_t catId    = *reinterpret_cast<uint32_t*>(v + OFF_VOICE_CAT_ID);
                uint32_t volGroup = *reinterpret_cast<uint32_t*>(v + OFF_VOICE_VOL_GROUP);
                uint32_t cueId    = *reinterpret_cast<uint32_t*>(v + OFF_VOICE_CUE_ID);
                Log("RadioVoice(%s): pause-immune ON (handle=0x%08X cue=0x%08X cat=0x%X grp=%u flags=0x%X unpaused=%d)",
                    tag, handle, cueId, catId, volGroup, *flags, wasPaused ? 1 : 0);
            }
        } else {
            if ((*flags & 0x08u) != 0) {
                *flags &= ~0x08u;
                Log("RadioVoice(%s): pause-immune OFF (handle=0x%08X flags=0x%X)", tag, handle, *flags);
            }
        }
    }

    g_fnMutexUnlock(ctxMutex);
}

static void SyncRadioHandlesAndPauseImmunity(void* pmp, void* sm, bool immune, const char* tag) {
    if (!pmp) return;
    uint8_t* p = reinterpret_cast<uint8_t*>(pmp);
    uint32_t playHandle   = *reinterpret_cast<uint32_t*>(p + OFF_PMP_PLAY_HANDLE);
    uint32_t resortHandle = *reinterpret_cast<uint32_t*>(p + OFF_PMP_RESORT_HANDLE);

    g_activeRadioHandle.store(playHandle, std::memory_order_relaxed);
    g_activeResortHandle.store(resortHandle, std::memory_order_relaxed);

    if (sm) {
        if (playHandle != 0)   SetVoicePauseImmune(sm, playHandle, immune, tag);
        if (resortHandle != 0) SetVoicePauseImmune(sm, resortHandle, immune, "resort");
    }
}

// ============================================================================
// Playback position save/sample helpers
// ============================================================================
static int32_t SampleCurrentTimeMs(void* pmp) {
    if (!pmp || !g_smGetTime) return -1;
    uint32_t smHandle = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pmp) + OFF_PMP_SM_HANDLE);
    void* sm = ResolveEntityHandle(smHandle);
    if (!sm) return -1;
    uint32_t* playHandle = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pmp) + OFF_PMP_PLAY_HANDLE);
    if (*playHandle == 0) return -1;
    int64_t t = g_smGetTime(sm, playHandle);
    return (t > 0 && t < 0x7FFFFFFF) ? static_cast<int32_t>(t) : -1;
}

static void SaveCurrentPosition(void* pmp, const char* reason) {
    if (!g_cfg.rememberPosition || !pmp) return;
    uint32_t trackId = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pmp) + OFF_PMP_TRACK_ID);
    if (trackId == 0) return;

    int32_t ms = SampleCurrentTimeMs(pmp);
    if (ms <= 0) {
        int32_t fallback = *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(pmp) + OFF_PMP_RESUME_MS);
        if (fallback > 0) ms = fallback;
    }
    if (ms > 0) {
        std::lock_guard<std::mutex> lk(g_stateMutex);
        g_savedPos[trackId] = ms;
        Log("SavePos(%s): track=0x%08X pos=%d ms", reason, trackId, ms);
    }
}

// ============================================================================
// Event / Cutscene / Substory / Dialogue detection via game_var.bin & smFlags
//   Verified directly against db.elvis.ja.par (talk_type.bin & game_var.bin):
//     - Street NPC casual talks (talk_type 0x0F "free"), shops (0x02 "shop"),
//       items (0x1D "item"), and walking party chats (0x74 "free_party_chat")
//       all set game_var[0x93] (is_allow_music_player) == 1, even though "free"
//       and "shop" also set is_drama_talk (0x3E) / is_sound_talktype_voice (0x46).
//     - Real Main / Substory / Bond / Drama events (drama, drama_npc, party,
//       free_no_musicplayer, cutscenes, minigames) have is_allow_music_player == 0.
//   Returns non-zero tag identifying the active event cause, or 0 if none.
// ============================================================================
static uint32_t DetectActiveEventTag(uint32_t mode, uint64_t smFlags) {
    if (!g_cfg.stopOnEvents) return 0;

    if (mode == 0) return 0x1001;          // Title / unloaded
    if (smFlags & 0x80ULL) return 0x1080;  // Cutscene / auth playing

    void* gvm = GetGameVarManager();
    auto getVar = [&](uint32_t vid) -> bool {
        return (gvm && g_fnGetGameVarBool) ? (g_fnGetGameVarBool(gvm, vid) != 0) : false;
    };

    // 1. Always-pause events (cinematics, movies, letterbox frames, formal party talks, video calls, minigames)
    static const uint32_t kAlwaysEventVars[] = {
        0x0F, // is_cinematic
        0x15, // is_cinematic_connecting
        0x1D, // is_play_full_screen_movie
        0x2E, // is_chapter_title_playing
        0x71, // is_disp_cinema_frame (letterbox cutscene/drama bars)
        0x7F, // is_party_talk (Drink Link / formal bond talk; NOT walking is_party_chat 0x73)
        0x3F, // video_call_now
        0x59, // is_video_call_talking
        0x18, // is_minigame
        0x82, // is_sjmnbtl (Sujimon battle)
        0x8C, // is_minigame_resort_island
    };
    for (uint32_t vid : kAlwaysEventVars) {
        if (getVar(vid)) return vid;
    }

    // 2. If talk_type explicitly permits music_player (game_var[0x93] == 1: street NPC "free" talk,
    //    "shop", "item", "free_party_chat", "taxi" menu, "save", "trolley"), do NOT pause!
    if (getVar(0x93)) {
        return 0;
    }

    // 3. Otherwise (is_allow_music_player == 0), pause on story/substory/drama/voiced talk events!
    if (smFlags & 0x100ULL) return 0x1100;   // is_sound_talktype_voice
    if (smFlags & 0x10000ULL) return 0x1101; // is_sound_talktype_voice_advbgm_on
    if (smFlags & 0x20000ULL) return 0x1102; // is_sound_talktype_f
    if (smFlags & 0x100000ULL) return 0x1103;// is_sound_talktype_party

    static const uint32_t kDramaTalkVars[] = {
        0x3E, // is_drama_talk (main story & substory dialogue - matches talk_elvis!)
        0x2A, // is_drama_free_talk
        0x2B, // is_trouble_mission_talk
        0x30, // is_trouble_mission_drama_talk
        0x31, // is_drama_hact
        0x42, // is_talktype_voice
        0x46, // is_sound_talktype_voice
        0x49, // is_sound_talktype_auth
        0x5F, // is_sound_talktype_voice_advbgm_on
        0x66, // is_sound_talktype_f
        0x6D, // is_sound_talktype_party
    };
    for (uint32_t vid : kDramaTalkVars) {
        if (getVar(vid)) return vid;
    }

    return 0;
}

static bool ShouldKeepPlayingNow() {
    if (!g_cfg.preventAutoStop || !g_userWantsPlaying || g_frameEventActive) {
        return false;
    }
    if (g_frameInBattle && !g_cfg.allowDuringBattle) {
        return false;
    }
    return true;
}

// ============================================================================
// Hook: sound_voice::update_volume (0x19019F0)
//   Per-voice battle ducking for BGM, SE, and Voices with 0% chance of
//   affecting radio/music player volume. Runs under sound_ctx+0x440 lock.
// ============================================================================
static uint32_t ResolveVolGroupCached(uint32_t catId) {
    if (catId >= CAT_COUNT) return 0;
    uint8_t cached = g_catVolGroupCache[catId].load(std::memory_order_relaxed);
    if (cached != 0xFF) return cached;
    uint32_t vg = g_fnGetVolGroup ? g_fnGetVolGroup(catId) : 0;
    uint8_t toStore = (vg < 0xFE) ? static_cast<uint8_t>(vg) : 0;
    g_catVolGroupCache[catId].store(toStore, std::memory_order_relaxed);
    return toStore;
}

static void __fastcall Hook_VoiceUpdateVolume(void* voice) {
    if (!voice || !g_battleDuckOn.load(std::memory_order_relaxed)) {
        g_origVoiceUpdateVol(voice);
        return;
    }

    uint8_t* v        = reinterpret_cast<uint8_t*>(voice);
    uint32_t handle   = *reinterpret_cast<uint32_t*>(v + OFF_VOICE_HANDLE);
    uint32_t cueId    = *reinterpret_cast<uint32_t*>(v + OFF_VOICE_CUE_ID);
    uint32_t catId    = *reinterpret_cast<uint32_t*>(v + OFF_VOICE_CAT_ID);
    uint32_t volGroup = *reinterpret_cast<uint32_t*>(v + OFF_VOICE_VOL_GROUP);

    // 1. NEVER duck radio / portable music player voices
    uint32_t radioH  = g_activeRadioHandle.load(std::memory_order_relaxed);
    uint32_t resortH = g_activeResortHandle.load(std::memory_order_relaxed);
    if ((radioH != 0 && handle == radioH) ||
        (resortH != 0 && handle == resortH) ||
        catId == CAT_ADV_RADIO ||
        (cueId >> 16) == 0x1776u ||
        volGroup == 7u || volGroup == 8u) {
        g_duckSkippedRadio.fetch_add(1, std::memory_order_relaxed);
        g_origVoiceUpdateVol(voice);
        return;
    }

    // 2. Frame-0 voice construction calls update_volume 2 instructions BEFORE setting [voice+0xA8]
    if (volGroup == 0 && catId < CAT_COUNT) {
        volGroup = ResolveVolGroupCached(catId);
        if (volGroup == 7u || volGroup == 8u) {
            g_duckSkippedRadio.fetch_add(1, std::memory_order_relaxed);
            g_origVoiceUpdateVol(voice);
            return;
        }
    }

    // 3. Select multiplier by user-option volume group (2/5 = BGM, 3 = SE, 4 = VOICE)
    float mul = 1.0f;
    if (volGroup == 2u || volGroup == 5u) {
        mul = g_cfg.battleBgmVolume;
        g_duckUpdatesBgm.fetch_add(1, std::memory_order_relaxed);
    } else if (volGroup == 3u) {
        mul = g_cfg.battleSeVolume;
        g_duckUpdatesSe.fetch_add(1, std::memory_order_relaxed);
    } else if (volGroup == 4u) {
        mul = g_cfg.battleVoiceVolume;
        g_duckUpdatesVoice.fetch_add(1, std::memory_order_relaxed);
    }

    if (mul < 0.999f) {
        float* pVol = reinterpret_cast<float*>(v + OFF_VOICE_VOLUME);
        float origVol = *pVol;
        *pVol = origVol * mul;
        g_origVoiceUpdateVol(voice);
        *pVol = origVol;
        return;
    }

    g_origVoiceUpdateVol(voice);
}

// ============================================================================
// Hooked helper calls inside pmp_update (affect ONLY pmp_update!)
// ============================================================================
static uint32_t __fastcall Hook_GetGameModeForPmp(uint32_t* modeObj) {
    uint32_t realMode = modeObj ? *modeObj : 0;
    g_frameRealMode = realMode;
    if (realMode == 0x0B || realMode == 0x44) return realMode;
    if (ShouldKeepPlayingNow()) return 0x0B;
    return realMode;
}

static uint8_t __fastcall Hook_Chk85ForPmp(void* ent85, uint32_t permId) {
    uint8_t realVal = g_fnChk85 ? g_fnChk85(ent85, permId) : 1;
    g_frameRealChk85 = realVal;
    if (g_frameEventActive) return 0; // Guarantee immediate pause (state 1->2) on any active event!
    if (ShouldKeepPlayingNow()) return 1;
    return realVal;
}

static uint8_t __fastcall Hook_Chk97ForPmp(void* ent) {
    uint8_t realVal = g_fnChk97 ? g_fnChk97(ent) : 0;
    g_frameRealChk97 = realVal;
    if (ShouldKeepPlayingNow()) return 0;
    return realVal;
}

static uint32_t __fastcall Hook_ChkBgmForPmp(void* sm, void* bgmSlot) {
    uint32_t realVal = g_fnChkBgm ? g_fnChkBgm(sm, bgmSlot) : 0;
    g_frameRealChkBgm = realVal;
    if (ShouldKeepPlayingNow()) return 0;
    return realVal;
}

// ============================================================================
// Hook: sound_portable_music_player::play (0x18FD960)
// ============================================================================
static void __fastcall Hook_PmpPlay(void* pmp, uint32_t cue_id, int32_t start_time_ms) {
    if (!g_internalCall && pmp) {
        uint8_t* p = reinterpret_cast<uint8_t*>(pmp);
        uint32_t prevTrack = *reinterpret_cast<uint32_t*>(p + OFF_PMP_TRACK_ID);
        int32_t prevState  = *reinterpret_cast<int32_t*>(p + OFF_PMP_STATE);
        if (prevTrack != 0 && prevTrack != cue_id && prevState != 3) {
            SaveCurrentPosition(pmp, "track_switch");
        }

        if (g_cfg.rememberPosition && start_time_ms <= 0 && cue_id != 0) {
            std::lock_guard<std::mutex> lk(g_stateMutex);
            auto it = g_savedPos.find(cue_id);
            if (it != g_savedPos.end() && it->second > 0) {
                start_time_ms = it->second;
                *reinterpret_cast<int32_t*>(p + OFF_PMP_RESUME_MS) = 0;
                Log("Play: restoring saved pos track=0x%08X pos=%d ms", cue_id, start_time_ms);
            }
        }

        if (cue_id != 0) {
            g_userWantsPlaying  = true;
            g_lastTrackId       = cue_id;
            g_pausedByEventStop = false;
        }
        Log("Play: track=0x%08X start_ms=%d (prev=0x%08X state=%d)", cue_id, start_time_ms, prevTrack, prevState);
    }

    g_origPlay(pmp, cue_id, start_time_ms);

    // Immediately register handle and set pause-immune flag (0-frame window before Map/Item pickup!)
    if (pmp && cue_id != 0) {
        uint32_t smHandle = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pmp) + OFF_PMP_SM_HANDLE);
        void* sm = ResolveEntityHandle(smHandle);
        SyncRadioHandlesAndPauseImmunity(pmp, sm, g_cfg.preventAutoStop && !g_frameEventActive, "play");
    }
}

// ============================================================================
// Hook: sound_portable_music_player::stop (0x18FDB40)
// ============================================================================
static void __fastcall Hook_PmpStop(void* pmp, uint8_t save_position) {
    uintptr_t retRva = reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_base;
    uint32_t trackId = pmp ? *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pmp) + OFF_PMP_TRACK_ID) : 0;
    int32_t state    = pmp ? *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(pmp) + OFF_PMP_STATE) : 0;
    uint32_t mode    = GetCurrentGameMode();

    void* sm = nullptr;
    uint64_t smFlags = 0;
    if (pmp) {
        uint32_t smHandle = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pmp) + OFF_PMP_SM_HANDLE);
        sm = ResolveEntityHandle(smHandle);
        if (sm) smFlags = *reinterpret_cast<uint64_t*>(reinterpret_cast<uint8_t*>(sm) + OFF_SM_FLAGS);
    }

    Log("Stop called: retRVA=0x%llX save=%u track=0x%08X state=%d mode=0x%X smFlags=0x%llX",
        static_cast<unsigned long long>(retRva), save_position, trackId, state, mode,
        static_cast<unsigned long long>(smFlags));

    SaveCurrentPosition(pmp, "stop");

    if (retRva == RET_MANUAL_STOP) {
        g_userWantsPlaying  = false;
        g_pausedByEventStop = false;
        g_activeRadioHandle.store(0, std::memory_order_relaxed);
        g_battleDuckOn.store(false, std::memory_order_relaxed);
        g_origStop(pmp, g_cfg.rememberPosition ? 1 : save_position);
        return;
    }

    if (retRva == RET_TRACK_CHANGE) {
        g_origStop(pmp, g_cfg.rememberPosition ? 1 : save_position);
        return;
    }

    if (retRva == RET_EVENT_STOP) {
        uint32_t evTag = DetectActiveEventTag(mode, smFlags);
        if (mode == 0x47 && evTag == 0 && g_cfg.preventAutoStop) {
            Log("Stop: 0x10D318D during scene transition (mode=0x47), keeping wantsPlay=%d", g_userWantsPlaying ? 1 : 0);
            g_activeRadioHandle.store(0, std::memory_order_relaxed);
            g_origStop(pmp, 1);
            return;
        }
        if (g_cfg.stopOnEvents) {
            Log("Stop: allowing event/minigame stop (0x10D318D, evTag=0x%X)", evTag);
            g_pausedByEventStop    = true;
            g_eventStopResumeAfter = GetTickCount64() + 1500ULL;
            g_activeRadioHandle.store(0, std::memory_order_relaxed);
            g_battleDuckOn.store(false, std::memory_order_relaxed);
            g_origStop(pmp, 1);
            return;
        }
    }

    if (g_cfg.preventAutoStop) {
        if (retRva == RET_HUD_HIDE) {
            uint32_t evTag = DetectActiveEventTag(mode, smFlags);
            if (evTag == 0) {
                Log("Stop: BLOCKED HUD_HIDE stop (mode=0x%X, smFlags=0x%llX)", mode,
                    static_cast<unsigned long long>(smFlags));
                return;
            }
            Log("Stop: allowing HUD_HIDE stop because event is active (evTag=0x%X)", evTag);
            g_pausedByEventStop    = true;
            g_eventStopResumeAfter = GetTickCount64() + 1000ULL;
            g_activeRadioHandle.store(0, std::memory_order_relaxed);
            g_origStop(pmp, 1);
            return;
        }

        if (retRva == RET_HUD_DESTROY) {
            Log("Stop: HUD_DESTROY (keeping wantsPlay=%d for auto-resume)", g_userWantsPlaying ? 1 : 0);
            g_activeRadioHandle.store(0, std::memory_order_relaxed);
            g_origStop(pmp, 1);
            return;
        }
    }

    g_origStop(pmp, g_cfg.rememberPosition ? 1 : save_position);
}

// ============================================================================
// Hook: sound_portable_music_player::update (0x18FDCD0)
// ============================================================================
static void __fastcall Hook_PmpUpdate(void* pmp) {
    if (!pmp) {
        g_origUpdate(pmp);
        return;
    }

    uint8_t* p = reinterpret_cast<uint8_t*>(pmp);
    int32_t  stateBefore = *reinterpret_cast<int32_t*>(p + OFF_PMP_STATE);
    uint32_t trackBefore = *reinterpret_cast<uint32_t*>(p + OFF_PMP_TRACK_ID);
    uint32_t mode        = GetCurrentGameMode();

    uint32_t smHandle = *reinterpret_cast<uint32_t*>(p + OFF_PMP_SM_HANDLE);
    void* sm = ResolveEntityHandle(smHandle);
    uint64_t* smFlagsPtr = sm ? reinterpret_cast<uint64_t*>(reinterpret_cast<uint8_t*>(sm) + OFF_SM_FLAGS) : nullptr;
    uint64_t smFlags = smFlagsPtr ? *smFlagsPtr : 0;

    // Track battle state (including battle result screen mode=0x39 immediately after battle)
    if (mode == 0x0D || mode == 0x0C) {
        g_wasInBattle = true;
    } else if (mode != 0x39) {
        g_wasInBattle = false;
    }
    bool inBattle = (mode == 0x0D || mode == 0x0C) || (mode == 0x39 && g_wasInBattle);

    // Reset saved position ONLY when a track finishes naturally (state == 3)
    if (stateBefore == 3 && trackBefore != 0) {
        std::lock_guard<std::mutex> lk(g_stateMutex);
        g_savedPos[trackBefore] = 0;
    }

    // Periodically sample playback position while playing
    if (g_cfg.rememberPosition && stateBefore == 1 && trackBefore != 0) {
        DWORD now = GetTickCount();
        if (now - g_lastPosSampleTick >= 250) {
            g_lastPosSampleTick = now;
            int32_t ms = SampleCurrentTimeMs(pmp);
            if (ms > 0) {
                std::lock_guard<std::mutex> lk(g_stateMutex);
                g_savedPos[trackBefore] = ms;
            }
        }
    }

    // Detect story/substory/dialogue/cutscene/minigame events BEFORE g_origUpdate
    uint32_t evTag = DetectActiveEventTag(mode, smFlags);
    g_frameRealMode    = mode;
    g_frameInBattle    = inBattle;
    g_frameEventTag    = evTag;
    g_frameEventActive = (evTag != 0);

    // If an event started while playing, save position & clear pause-immune BEFORE g_origUpdate
    if (g_frameEventActive && stateBefore == 1 && g_cfg.stopOnEvents) {
        SaveCurrentPosition(pmp, "event_start");
        SyncRadioHandlesAndPauseImmunity(pmp, sm, false, "event");
    }

    // Temporarily mask talk-type smFlags ONLY when !g_frameEventActive (e.g., street NPC "free" talk
    // where is_allow_music_player==1 sets 0x100, item/shop sets 0x200, casual party chat sets 0x80000).
    // When g_frameEventActive==true, nothing is masked so pmp_update pauses cleanly (state 1->2).
    uint64_t savedSmFlags = smFlags;
    uint64_t maskToClear = 0;
    if (!g_frameEventActive) {
        if (g_cfg.allowDuringCasualTalk) maskToClear |= 0x80000ULL;
        if (g_cfg.preventAutoStop)       maskToClear |= 0x130300ULL;
    }

    bool maskedFlags = false;
    if (smFlagsPtr && (savedSmFlags & maskToClear)) {
        *smFlagsPtr = savedSmFlags & ~maskToClear;
        maskedFlags = true;
    }

    g_origUpdate(pmp);

    if (maskedFlags && smFlagsPtr) {
        *smFlagsPtr = savedSmFlags;
    }

    int32_t stateAfter = *reinterpret_cast<int32_t*>(p + OFF_PMP_STATE);

    // Keep radio voice immune to Map/Item-pickup pause (voice->flags |= 0x08) whenever playing
    if (stateAfter == 1 && ShouldKeepPlayingNow()) {
        SyncRadioHandlesAndPauseImmunity(pmp, sm, true, "update");
    } else if (stateAfter != 1) {
        g_activeRadioHandle.store(0, std::memory_order_relaxed);
    }

    // Update atomic battle ducking flag read by Hook_VoiceUpdateVolume (0x19019F0)
    bool shouldDuckBattle = (inBattle && stateAfter == 1 && g_cfg.allowDuringBattle && !g_frameEventActive);
    g_battleDuckOn.store(shouldDuckBattle, std::memory_order_relaxed);

    if (shouldDuckBattle != g_lastDuckLogged) {
        g_lastDuckLogged = shouldDuckBattle;
        if (shouldDuckBattle) {
            g_duckUpdatesBgm.store(0, std::memory_order_relaxed);
            g_duckUpdatesSe.store(0, std::memory_order_relaxed);
            g_duckUpdatesVoice.store(0, std::memory_order_relaxed);
            g_duckSkippedRadio.store(0, std::memory_order_relaxed);
            Log("BattleDuck: ON (bgm=%.2f se=%.2f voice=%.2f mode=0x%X)",
                g_cfg.battleBgmVolume, g_cfg.battleSeVolume, g_cfg.battleVoiceVolume, mode);
        } else {
            Log("BattleDuck: OFF (ducked updates: bgm=%u se=%u voice=%u, skipped radio=%u)",
                g_duckUpdatesBgm.load(std::memory_order_relaxed),
                g_duckUpdatesSe.load(std::memory_order_relaxed),
                g_duckUpdatesVoice.load(std::memory_order_relaxed),
                g_duckSkippedRadio.load(std::memory_order_relaxed));
        }
    }

    // Concise state-transition diagnostic logging
    if (mode != g_lastLoggedMode || stateAfter != g_lastLoggedState || smFlags != g_lastLoggedSmFlags ||
        g_frameRealChk85 != g_lastLoggedChk85 || g_frameRealChk97 != g_lastLoggedChk97 ||
        g_frameRealChkBgm != g_lastLoggedChkBgm || g_frameEventTag != g_lastLoggedEvTag) {
        Log("Update: mode=0x%X state=%d->%d track=0x%08X smFlags=0x%llX chk85=%u chk97=%u chkBgm=0x%X ev=0x%X wants=%d",
            mode, stateBefore, stateAfter, trackBefore, static_cast<unsigned long long>(smFlags),
            g_frameRealChk85, g_frameRealChk97, g_frameRealChkBgm,
            g_frameEventTag, g_userWantsPlaying ? 1 : 0);
        g_lastLoggedMode    = mode;
        g_lastLoggedState   = stateAfter;
        g_lastLoggedSmFlags = smFlags;
        g_lastLoggedChk85   = g_frameRealChk85;
        g_lastLoggedChk97   = g_frameRealChk97;
        g_lastLoggedChkBgm  = g_frameRealChkBgm;
        g_lastLoggedEvTag   = g_frameEventTag;
    }

    // Clear g_pausedByEventStop once any event/minigame finishes and free roam resumes (with cooldown)
    if (g_pausedByEventStop && !g_frameEventActive && (mode == 0x0B || mode == 0x44) && g_frameRealChk85 == 1) {
        if (GetTickCount64() >= g_eventStopResumeAfter) {
            g_pausedByEventStop = false;
        }
    }

    // Auto-resume after area transition / HUD destroy / event end (NEVER during active story/substory events!)
    if (g_cfg.preventAutoStop && g_userWantsPlaying && g_lastTrackId != 0 &&
        stateAfter == 0 && !g_frameEventActive && !g_pausedByEventStop) {
        bool modeAllowsResume = (mode == 0x0B || mode == 0x44) || (g_cfg.allowDuringBattle && inBattle);
        if (modeAllowsResume) {
            int32_t resumeMs = 0;
            {
                std::lock_guard<std::mutex> lk(g_stateMutex);
                auto it = g_savedPos.find(g_lastTrackId);
                if (it != g_savedPos.end()) resumeMs = it->second;
            }
            Log("AutoResume: track=0x%08X pos=%d ms (mode=0x%X)", g_lastTrackId, resumeMs, mode);
            *reinterpret_cast<int32_t*>(p + OFF_PMP_RESUME_MS) = 0;
            g_internalCall = true;
            g_origPlay(pmp, g_lastTrackId, resumeMs);
            g_internalCall = false;
            SyncRadioHandlesAndPauseImmunity(pmp, sm, true, "autoresume");
        }
    }
}

// ============================================================================
// Minimal x64 inline hook & +-2GB call-patch helper
// ============================================================================
static void* AllocNearModule(uintptr_t target, size_t size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity;
    uintptr_t start = (target > 0x70000000ULL) ? ((target - 0x70000000ULL) & ~(gran - 1)) : gran;
    uintptr_t end   = target + 0x70000000ULL;
    for (uintptr_t addr = start; addr < end; addr += gran) {
        void* p = VirtualAlloc(reinterpret_cast<void*>(addr), size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    return nullptr;
}

static bool InstallAbsHook(uintptr_t targetAddr, void* detour, size_t stolenBytes, void** outOrig) {
    if (stolenBytes < 14) return false;
    uint8_t* tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, stolenBytes + 14, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return false;

    memcpy(tramp, reinterpret_cast<void*>(targetAddr), stolenBytes);
    uint8_t* back = tramp + stolenBytes;
    back[0] = 0xFF; back[1] = 0x25;
    *reinterpret_cast<uint32_t*>(back + 2) = 0;
    *reinterpret_cast<uint64_t*>(back + 6) = static_cast<uint64_t>(targetAddr + stolenBytes);

    DWORD oldProt = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(targetAddr), stolenBytes, PAGE_EXECUTE_READWRITE, &oldProt)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return false;
    }

    uint8_t* dst = reinterpret_cast<uint8_t*>(targetAddr);
    dst[0] = 0xFF; dst[1] = 0x25;
    *reinterpret_cast<uint32_t*>(dst + 2) = 0;
    *reinterpret_cast<uint64_t*>(dst + 6) = reinterpret_cast<uint64_t>(detour);
    for (size_t i = 14; i < stolenBytes; ++i) dst[i] = 0x90;

    VirtualProtect(reinterpret_cast<void*>(targetAddr), stolenBytes, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(targetAddr), stolenBytes);

    *outOrig = tramp;
    return true;
}

static bool PatchRelCall(uintptr_t callSite, void* targetFn) {
    uint8_t* stub = static_cast<uint8_t*>(AllocNearModule(callSite, 16));
    if (!stub) return false;
    stub[0] = 0xFF; stub[1] = 0x25;
    *reinterpret_cast<uint32_t*>(stub + 2) = 0;
    *reinterpret_cast<uint64_t*>(stub + 6) = reinterpret_cast<uint64_t>(targetFn);

    int64_t rel = reinterpret_cast<int64_t>(stub) - static_cast<int64_t>(callSite + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) return false;

    DWORD oldProt = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(callSite), 5, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    uint8_t* dst = reinterpret_cast<uint8_t*>(callSite);
    dst[0] = 0xE8;
    *reinterpret_cast<int32_t*>(dst + 1) = static_cast<int32_t>(rel);
    VirtualProtect(reinterpret_cast<void*>(callSite), 5, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(callSite), 5);
    return true;
}

static bool VerifyBytes(uintptr_t addr, const uint8_t* expected, size_t len) {
    return memcmp(reinterpret_cast<const void*>(addr), expected, len) == 0;
}

// ============================================================================
// Initialization thread
// ============================================================================
static DWORD WINAPI InitThread(LPVOID) {
    for (uint32_t i = 0; i < CAT_COUNT; ++i) {
        g_catVolGroupCache[i].store(0xFF, std::memory_order_relaxed);
    }

    OpenLogAndLoadConfig();
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    Log("RadioOverhaul v2.2 initializing. ImageBase=0x%llX", static_cast<unsigned long long>(g_base));
    Log("Config: RememberPos=%d PreventAutoStop=%d Battle=%d CasualTalk=%d StopEvents=%d BattleVol(bgm=%.2f se=%.2f voice=%.2f)",
        g_cfg.rememberPosition, g_cfg.preventAutoStop, g_cfg.allowDuringBattle,
        g_cfg.allowDuringCasualTalk, g_cfg.stopOnEvents,
        g_cfg.battleBgmVolume, g_cfg.battleSeVolume, g_cfg.battleVoiceVolume);

    Sleep(500);

    const uint8_t sigPlay[]       = { 0x4C, 0x8B, 0xDC, 0x55, 0x57, 0x41, 0x57 };
    const uint8_t sigStop[]       = { 0x48, 0x89, 0x5C, 0x24, 0x20, 0x56, 0x48, 0x83, 0xEC, 0x20 };
    const uint8_t sigUpdate[]     = { 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10 };
    const uint8_t sigVoiceVol[]   = { 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55 };
    const uint8_t sigGameVar[]    = { 0x4C, 0x8B, 0x81, 0xC0, 0x00, 0x00, 0x00, 0x41, 0x8B, 0x40, 0x08 };
    const uint8_t sigCall1[]      = { 0xE8, 0x50, 0x9B, 0xA6, 0xFF };
    const uint8_t sigCall2[]      = { 0xE8, 0x3E, 0x9B, 0xA6, 0xFF };
    const uint8_t sigChk85[]      = { 0xE8, 0xAA, 0x2D, 0xFD, 0xFF };
    const uint8_t sigChk97[]      = { 0xE8, 0x01, 0xA1, 0x58, 0x00 };
    const uint8_t sigChkBgm[]     = { 0xE8, 0x4E, 0xF5, 0xFE, 0xFF };

    bool ok = true;
    ok &= VerifyBytes(g_base + RVA_PMP_PLAY,          sigPlay,     sizeof(sigPlay));
    ok &= VerifyBytes(g_base + RVA_PMP_STOP,          sigStop,     sizeof(sigStop));
    ok &= VerifyBytes(g_base + RVA_PMP_UPDATE,        sigUpdate,   sizeof(sigUpdate));
    ok &= VerifyBytes(g_base + RVA_VOICE_UPDATE_VOL,  sigVoiceVol, sizeof(sigVoiceVol));
    ok &= VerifyBytes(g_base + RVA_GET_GAME_VAR_BOOL, sigGameVar,  sizeof(sigGameVar));
    ok &= VerifyBytes(g_base + RVA_PMP_MODE_CALL1,    sigCall1,    sizeof(sigCall1));
    ok &= VerifyBytes(g_base + RVA_PMP_MODE_CALL2,    sigCall2,    sizeof(sigCall2));
    ok &= VerifyBytes(g_base + RVA_PMP_CHK85_CALL,    sigChk85,    sizeof(sigChk85));
    ok &= VerifyBytes(g_base + RVA_PMP_CHK97_CALL,    sigChk97,    sizeof(sigChk97));
    ok &= VerifyBytes(g_base + RVA_PMP_CHKBGM_CALL,   sigChkBgm,   sizeof(sigChkBgm));

    if (!ok) {
        Log("ERROR: Signature mismatch! Hooks NOT installed.");
        return 0;
    }

    g_smGetTime        = reinterpret_cast<FnSmGetTime>(g_base + RVA_SM_GETTIME);
    g_fnGetVolGroup    = reinterpret_cast<FnGetVolGroup>(g_base + RVA_GET_VOL_GROUP);
    g_fnMutexLock      = reinterpret_cast<FnMutexOp>(g_base + RVA_MUTEX_LOCK);
    g_fnMutexUnlock    = reinterpret_cast<FnMutexOp>(g_base + RVA_MUTEX_UNLOCK);
    g_fnCriPlayerPause = reinterpret_cast<FnCriPlayerPause>(g_base + RVA_CRI_PLAYER_PAUSE);
    g_fnGetSingletonEnt= reinterpret_cast<FnGetSingletonEnt>(g_base + RVA_GET_SINGLETON_ENT);
    g_fnGetGameVarBool = reinterpret_cast<FnGetGameVarBool>(g_base + RVA_GET_GAME_VAR_BOOL);
    g_getModeObj       = reinterpret_cast<FnGetModeObj>(g_base + RVA_GET_MODE_OBJ);
    g_fnChk85          = reinterpret_cast<FnChk85>(g_base + RVA_FN_CHK85);
    g_fnChk97          = reinterpret_cast<FnChk97>(g_base + RVA_FN_CHK97);
    g_fnChkBgm         = reinterpret_cast<FnChkBgm>(g_base + RVA_FN_CHKBGM);

    bool h1 = InstallAbsHook(g_base + RVA_PMP_PLAY,         &Hook_PmpPlay,           14, reinterpret_cast<void**>(&g_origPlay));
    bool h2 = InstallAbsHook(g_base + RVA_PMP_STOP,         &Hook_PmpStop,           16, reinterpret_cast<void**>(&g_origStop));
    bool h3 = InstallAbsHook(g_base + RVA_PMP_UPDATE,       &Hook_PmpUpdate,         15, reinterpret_cast<void**>(&g_origUpdate));
    bool h4 = InstallAbsHook(g_base + RVA_VOICE_UPDATE_VOL, &Hook_VoiceUpdateVolume, 14, reinterpret_cast<void**>(&g_origVoiceUpdateVol));
    bool p1 = PatchRelCall(g_base + RVA_PMP_MODE_CALL1,  &Hook_GetGameModeForPmp);
    bool p2 = PatchRelCall(g_base + RVA_PMP_MODE_CALL2,  &Hook_GetGameModeForPmp);
    bool p3 = PatchRelCall(g_base + RVA_PMP_CHK85_CALL,  &Hook_Chk85ForPmp);
    bool p4 = PatchRelCall(g_base + RVA_PMP_CHK97_CALL,  &Hook_Chk97ForPmp);
    bool p5 = PatchRelCall(g_base + RVA_PMP_CHKBGM_CALL, &Hook_ChkBgmForPmp);

    Log("Hooks installed: play=%d stop=%d update=%d voiceVol=%d mode=%d/%d chk85=%d chk97=%d chkBgm=%d",
        h1, h2, h3, h4, p1, p2, p3, p4, p5);
    return 0;
}

BOOL WINAPI DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE hThread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (hThread) CloseHandle(hThread);
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        if (g_logFile) {
            fclose(g_logFile);
            g_logFile = nullptr;
        }
    }
    return TRUE;
}
