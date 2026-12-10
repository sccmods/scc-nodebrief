// ConvictionNoDebrief - Ultimate ASI Loader plugin for Splinter Cell: Conviction (PC, Conviction_game.exe retail 1.04
// and the Ubisoft Connect 2015 build; addresses in the comments below are retail).
//
// Deniable Ops Hunter / Infiltration start-of-match clutter:
//   * StartVoice: the handler's spoken intro ("You know the drill...", bark HUN_GST / INF_GST).
//     In co-op both players should run the same setting (bark playback may draw on the synced RNG).
//   * ModeBanner: the centred "HUNTER: ELIMINATE HOSTILES. REMAIN UNDETECTED TO PREVENT ENEMY
//     REINFORCEMENTS." line (tutorial glb_tuto_COOP_2; Infiltration glb_tuto_COOP_4), shown by each map's
//     Global_GameMode sequence through DisplayTutorialWithDuration (ForceVisible=1, so the game's tutorial
//     option does not turn it off). See "Tutorial lines" below.
//   * StartReport / AreaReports: the FlashHudHunter report panel (stats debrief).
//   * CommandVoices / ArcherKestrelVoices / EnemyBarkFrequency / MuteBarks: voice barks, any game mode
//     (see "Voice barks" below). Both co-op players should use the same values.
//
// Report panel (see notes\hunter-infiltration.md, "Report panel"):
//   FlashHudHunter (vtable 0x11B70E4) is the Hunter / Infiltration HUD element.
//     +0xC4 Reset()        0xDAFEDC: hud+0x98 = -1, hud+0x9C = old hud+0x98, report state cleared
//     +0xD8 Gather(arg)    0xDAFB47: hud+0x9C = hud+0x98, hud+0x98 = mm+0x478 (last completed area id);
//                          also builds hud+0x1A4 = localized HunterInst / InfiltrationInst (the banner)
//     +0xD4 Update(dt)     0xDB08E4: hud+0x98 != hud+0x9C -> hud+0xB0 = 1 (report request); next update
//                          shows _root.HunterDisplayReport, titled with hud+0x1A4 while mm+0x448 == -1,
//                          and hides it after hud+0xC4 seconds.
//   hud+0xB0 is set nowhere else, so every report comes from a change of hud+0x98. After Reset it is -1,
//   and the first Gather copies mm+0x478 into it: that change is the start-of-match report. A change from
//   any other value is a real "area cleared" debrief.
// The plugin wraps Reset and Gather and, for the reports it hides, makes Update see no change
// (hud+0x9C = hud+0x98). HUD only: nothing in the simulation changes, so co-op peers may differ.
// Only slots +0xC4 and +0xD8 are replaced; the rest of the vtable is left to the game and other mods.
// Every address is checked against its expected bytes first; on any mismatch nothing is patched.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <share.h>
#include "scc.h"

using scc::g_log;
using scc::g_ini;
using scc::IsGameProcess;
using scc::OpenLog;
using scc::Log;
using scc::IniTime;
using scc::CheckBytes;

namespace {

// ---------------------------------------------------------------------------------------------
// Game addresses (Conviction_game.exe, image base 0x400000, no ASLR)
// ---------------------------------------------------------------------------------------------
// scc::VA(retail 1.04, Ubisoft Connect 2015): the running build's address, 0 on any other build.
const DWORD MM_Global = scc::VA(0x0141E8FC, 0x0141F9BC);  // AEMatchManager*
const DWORD VT_HunterMM = scc::VA(0x00FF2E74, 0x00FF2EAC);
const DWORD VT_StealthMM = scc::VA(0x00FF3414, 0x00FF344C);

const DWORD VT_FlashHudHunter = scc::VA(0x011B70E4, 0x011B730C);
constexpr DWORD SLOT_HudReset = 0xC4;   // void __thiscall(hud)
constexpr DWORD SLOT_HudGather = 0xD8;  // void __thiscall(hud, DWORD), ret 4
const DWORD FN_HudReset = scc::VA(0x00DAFEDC, 0x00DAFE52);
const DWORD FN_HudGather = scc::VA(0x00DAFB47, 0x00DAFABD);

constexpr DWORD HUD_AreaDone = 0x98;      // last completed area id seen (-1 after reset)
constexpr DWORD HUD_PrevAreaDone = 0x9C;  // previous value; a difference requests the report

// Sequence jobs that put a tutorial line on screen. Each map's Global_GameMode sequence runs
// DisplayTutorialWithDuration(Key=glb_tuto_COOP_2 [Hunter] / glb_tuto_COOP_4 [Infiltration], ForceVisible=1)
// for both characters at match start: that is the "HUNTER: ELIMINATE HOSTILES..." banner.
// Execute (vtable +0x60, void __thiscall(job)) only displays when job+0x38 (Character) is set, then
// completes the job either way; the hook clears Character for hidden keys so the script runs on unchanged.
const DWORD VT_JobTutorialDur = scc::VA(0x00F62754, 0x00F6278C);  // UESEQJobDisplayTutorialWithDuration
const DWORD VT_JobTutorial = scc::VA(0x00F626C4, 0x00F626FC);     // UESEQJobDisplayTutorial
constexpr DWORD SLOT_JobExecute = 0x60;
const DWORD FN_TutorialDurExec = scc::VA(0x004F31FC, 0x004F3634);  // key FString at +0x3C
const DWORD FN_TutorialExec = scc::VA(0x004F300C, 0x004F343D);     // key FString at +0x54
constexpr DWORD JOB_Character = 0x38;

// Handler voice at match start ("You know the drill. Keep it clean, efficient and quiet."): bark family
// COOP HANDLERS, state HUN_GST (Coop_HunterMode_GameStart) / INF_GST. The match manager's vtable slot
// +0x57C (void __thiscall(mm), plain ret) builds the key and calls +0x4AC (0x5511E2: the first player's
// bark manager +0x5C). It is a voice bark, so the music / ambience / SFX sliders don't affect it.
constexpr DWORD SLOT_MMGameStartBark = 0x57C;
const DWORD FN_HunterGameStartBark = scc::VA(0x00553AF3, 0x00554230);   // "HUN_GST"
const DWORD FN_StealthGameStartBark = scc::VA(0x00553D4C, 0x00554489);  // "INF_GST"

// Voice barks (see notes\hunter-infiltration.md, "Voice barks"). Every bark request goes through
// UEAIBarkManager vtable +0x5C (0x6C1D67, the only reference is the vtable slot):
//   int __thiscall Request(mgr, pawn, FString key {char* data, int num, int max} by value, a5..a9), ret 0x24.
// The callee frees the key. It returns the playing entry or 0; on most rejections it first calls
// pawn vtable +0x650(&key, 0, a9, 0) (bark failed), which the plugin repeats when it mutes a bark.
// The key is the barks.xml state name (TCHAR = char in this build). pawn+0x6C5 is the speaker's bark class
// (0x16 Archer, 0x17 Kestrel, 14..19 enemy factions). Handler lines (family COOP HANDLERS: Ben Hansen,
// Maya Valentina; family GRIMSDOTTIR: Infiltration INF_*) are requested with a player pawn, so they are
// told apart by key.
const DWORD VT_BarkManager = scc::VA(0x01063F54, 0x01063FBC);
constexpr DWORD SLOT_BarkRequest = 0x5C;
const DWORD FN_BarkRequest = scc::VA(0x006C1D67, 0x006C211C);
const DWORD FN_FStringFree = scc::VA(0x0040C431, 0x0040CB0B);  // void __thiscall(FString*)
const DWORD FN_StrHash = scc::VA(0x00416385, 0x00416F60);      // int __cdecl(const char*): bark state map key
const DWORD FN_StateFind = scc::VA(0x0081C129, 0x0081C5B0);    // State* __thiscall(map, int* hash)
const DWORD VA_StateMap = scc::VA(0x01426844, 0x01427904);
const DWORD FN_GetELI = scc::VA(0x005817C7, 0x00581D3F);       // EchelonLevelInfo* __cdecl()
const DWORD FN_GetLevelInfo = scc::VA(0x00592735, 0x00592CA9);  // ALevelInfo* __cdecl() (FN_GetELI calls it first)
constexpr DWORD LI_TimeSeconds = 0x688;
const DWORD G_NetSession = scc::VA(0x0142DFC4, 0x0142F084);     // != 0: networked lockstep session
constexpr DWORD PAWN_BarkClass = 0x6C5;
constexpr DWORD PAWN_VSLOT_BarkFailed = 0x650;
constexpr DWORD MGR_StoryPrefix = 0xB8;       // FString, prefixed to AWT_CHAT in story maps
// Bark state (0x5C bytes, from barks.xml <State>): +0x14 float Delay (seconds; Request refuses the state
// while LevelTime - +0x30 (last played) < Delay), +0x18 Priority, +0x1C Polyphony.
constexpr DWORD STATE_Delay = 0x14;
// Unprompted enemy lines are started from EchelonLevelInfo timers (script floats, never written natively):
//   0x58A2E6 FIG_INSULT       when LevelTime >= +0x93C (last insult) + +0x940 + 2
//   0x58A43F PCOM_GENSS / PCO_LFS_A / FIG_READY, 0x58A5F0 AWT_CHAT (walkie-talkie), 0x625F72 / 0x687E81 FIG_ULKP
//                             when LevelTime >= +0x944 (last unprompted line) + +0x948
constexpr DWORD ELI_InsultGap = 0x940;
constexpr DWORD ELI_VoluntaryGap = 0x948;

// hex = the retail 1.04 bytes; ubiHex = the Ubisoft Connect bytes where they differ (call targets and
// absolute addresses inside the instructions), null when they are the same.
struct Sig {
    DWORD va;
    const char* hex;
    const char* what;
    const char* ubiHex = nullptr;
    const char* Hex() const { return ubiHex && scc::UbiLayout() ? ubiHex : hex; }
};

const Sig kSigs[] = {
    {FN_HudGather, "53 55 56 8B F1 8B 46 38 33 ED 89 6E 28 39 A8 90", "FlashHudHunter::Gather"},
    {scc::VA(0x00DAFC83, 0x00DAFBF9), "8B 8F 78 04 00 00 8D 86 98 00 00 00 8B 10 89 08 89 50 04", "Gather: hud+0x98 = mm+0x478, +0x9C = old"},
    {scc::VA(0x00DAFDA0, 0x00DAFD16), "5F 5E 5D 5B C2 04 00", "Gather: ret 4"},
    {FN_HudReset, "55 8B EC 83 EC 48 56 8B F1 E8 06 AD FF FF 33 C9", "FlashHudHunter::Reset",
     "55 8B EC 83 EC 48 56 8B F1 E8 ED AC FF FF 33 C9"},
    {scc::VA(0x00DAFF1B, 0x00DAFE91), "8D 86 98 00 00 00 8B 10 83 08 FF 89 50 04", "Reset: hud+0x98 = -1, +0x9C = old"},
    {scc::VA(0x00DAFF3A, 0x00DAFEB0), "89 8E B0 00 00 00", "Reset: hud+0xB0 = 0"},
    {scc::VA(0x00DAFFA4, 0x00DAFF1A), "C9 C3", "Reset: ret"},
    {scc::VA(0x00DB0B77, 0x00DB0AED), "8B 86 98 00 00 00 3B 86 9C 00 00 00 74 5E", "Update: hud+0x98 vs +0x9C"},
    {scc::VA(0x00DB0BD9, 0x00DB0B4F), "C7 86 B0 00 00 00 01 00 00 00", "Update: report request hud+0xB0 = 1"},
};

const Sig kTutorialSigs[] = {
    {FN_TutorialDurExec, "55 8B EC 83 EC 18 53 56 57 8B F1 33 FF 39 7E 38 0F 84 94 00 00 00 39 7E 40 74 05 8B 46 3C",
     "DisplayTutorialWithDuration::Execute (+0x38 character, +0x3C key)"},
    {scc::VA(0x004F32A6, 0x004F36DE), "8B CE E8 98 01 2E 00 5F 5E 5B C9 C3", "DisplayTutorialWithDuration::Execute: complete, ret",
     "8B CE E8 30 01 2E 00 5F 5E 5B C9 C3"},
    {FN_TutorialExec, "55 8B EC 83 EC 18 53 56 57 8B F1 33 FF 39 7E 38 0F 84 CC 00 00 00 39 7E 58 74 05 8B 46 54",
     "DisplayTutorial::Execute (+0x38 character, +0x54 key)"},
    {scc::VA(0x004F30EE, 0x004F351F), "8B CE E8 50 03 2E 00 5F 5E 5B C9 C3", "DisplayTutorial::Execute: complete, ret",
     "8B CE E8 EF 02 2E 00 5F 5E 5B C9 C3"},
};

const Sig kVoiceSigs[] = {
    {FN_HunterGameStartBark, "56 57 83 EC 14 8B F1 8B 3E 8B CC 68 24 9C 00 01 E8 69 8A EB FF 8B CE FF 97 AC 04 00 00 5F 5E C3",
     "HunterMM game-start bark (HUN_GST)",
     "56 57 83 EC 14 8B F1 8B 3E 8B CC 68 6C 9C 00 01 E8 6E 85 EB FF 8B CE FF 97 AC 04 00 00 5F 5E C3"},
    {FN_StealthGameStartBark, "56 57 83 EC 14 8B F1 8B 3E 8B CC 68 64 9C 00 01 E8 10 88 EB FF 8B CE FF 97 AC 04 00 00 5F 5E C3",
     "PureStealthMM game-start bark (INF_GST)",
     "56 57 83 EC 14 8B F1 8B 3E 8B CC 68 AC 9C 00 01 E8 15 83 EB FF 8B CE FF 97 AC 04 00 00 5F 5E C3"},
    {scc::VA(0x01009C24, 0x01009C6C), "48 55 4E 5F 47 53 54 00", "string HUN_GST"},
    {scc::VA(0x01009C64, 0x01009CAC), "49 4E 46 5F 47 53 54 00", "string INF_GST"},
};

const Sig kBarkSigs[] = {
    {FN_BarkRequest, "55 8B EC 83 EC 54 53 56 8B 75 08 85 F6 57 8B F9 0F 84 10 01 00 00", "BarkManager::Request"},
    {scc::VA(0x006C1E68, 0x006C221D),
     "51 8B C4 81 20 00 00 F8 FF 8B 08 FF 75 28 81 E1 FF FF 07 00 89 08 8B 06 53 8D 4D 0C 51 8B CE FF 90 50 06 00 00 "
     "8D 4D 0C E8 9C A5 D4 FF 33 C0 5F 5E 5B C9 C2 24 00",
     "Request: bark failed (+0x650), free key, ret 0x24",
     "51 8B C4 81 20 00 00 F8 FF 8B 08 FF 75 28 81 E1 FF FF 07 00 89 08 8B 06 53 8D 4D 0C 51 8B CE FF 90 50 06 00 00 "
     "8D 4D 0C E8 C1 A8 D4 FF 33 C0 5F 5E 5B C9 C2 24 00"},
    {scc::VA(0x006C1FBD, 0x006C2372), "8A 86 C5 06 00 00 3C 16 74 08 3C 17", "Request: pawn+0x6C5 bark class"},
    {scc::VA(0x006C2108, 0x006C24BD), "50 E8 77 42 D5 FF 59 89 45 08 8D 45 08 50 B9 44 68 42 01 E8 09 A0 15 00", "Request: state lookup",
     "50 E8 9D 4A D5 FF 59 89 45 08 8D 45 08 50 B9 04 79 42 01 E8 DB A0 15 00"},
    {scc::VA(0x006C1B2D, 0x006C1EE2), "8B 43 2C F3 0F 10 80 88 06 00 00 F3 0F 5C 46 30 F3 0F 10 4E 14 0F 2F C8 77 DF", "state Delay check"},
    {scc::VA(0x006C326C, 0x006C3621), "8B 46 34 33 45 5C F3 0F 11 46 14", "barks.xml parser: State Delay at +0x14"},
    {FN_StrHash, "56 8B 74 24 08 0F B6 06 57 33 FF EB", "state key hash"},
    {FN_StateFind, "8B 41 14 85 C0 56 74 29 8B 54 24 08 8B 12 8B 71 10", "state map find"},
    {FN_GetELI, "E8 69 0F 01 00 85 C0 74 07 8B 80 B8 11 00 00 C3", "EchelonLevelInfo accessor",
     "E8 65 0F 01 00 85 C0 74 07 8B 80 B8 11 00 00 C3"},
    {FN_GetLevelInfo, "E8 29 05 20 00 85 C0 74 0C 8B 10 8B C8 FF 92 04 01 00 00", "GetLevelInfo",
     "E8 1E 02 20 00 85 C0 74 0C 8B 10 8B C8 FF 92 04 01 00 00"},
    {FN_FStringFree, "56 8B F1 33 C0 39 46 08 89 46 04", "FString free"},
    {scc::VA(0x0058A301, 0x0058A81B), "D9 86 3C 09 00 00 F3 0F 10 86 40 09 00 00 F3 0F 58 05 64 3F", "FIG_INSULT timer (+0x93C, +0x940)",
     "D9 86 3C 09 00 00 F3 0F 10 86 40 09 00 00 F3 0F 58 05 88 EB"},
    {scc::VA(0x0058A6E1, 0x0058ABFB), "D9 86 48 09 00 00 51 51 D9 5C 24 04 D9 86 44 09 00 00", "unprompted line timer (+0x944, +0x948)"},
};

// ---------------------------------------------------------------------------------------------
// Config / log
// ---------------------------------------------------------------------------------------------
struct Config {
    bool hunter = true;
    bool infiltration = true;
    bool modeBanner = false;   // false = hide
    bool startVoice = false;   // false = hide
    bool startReport = false;  // false = hide
    bool areaReports = true;   // false = hide
    char extraTutorials[512] = "";  // comma-separated tutorial keys to hide as well
    bool commandVoices = true;      // false = mute handler lines
    bool agentVoices = true;        // false = mute Archer / Kestrel spoken lines
    float enemyBarkFrequency = 1.0f;
    char enemyBarkKeys[512] = "FIG_INSULT,FIG_ULKP,PCOM_GENSS,PCO_LFS_A,FIG_READY,AWT_CHAT";
    char muteBarks[512] = "";       // comma-separated bark keys to mute as well
    bool logBarks = false;
    bool log = true;
};
Config g_cfg;
char g_dir[MAX_PATH];
FILETIME g_iniTime = {};
DWORD g_lastIniCheck = 0;
bool g_pruneStates = false;  // set by LoadConfig: the next bark puts back delays of keys no longer listed
bool g_barksHooked = false;  // the bark addresses checked out and +0x5C is hooked

void LoadConfig() {
    g_cfg.hunter = GetPrivateProfileIntA("MAIN", "Hunter", 1, g_ini) != 0;
    g_cfg.infiltration = GetPrivateProfileIntA("MAIN", "Infiltration", 1, g_ini) != 0;
    g_cfg.modeBanner = GetPrivateProfileIntA("MAIN", "ModeBanner", 0, g_ini) != 0;
    g_cfg.startVoice = GetPrivateProfileIntA("MAIN", "StartVoice", 0, g_ini) != 0;
    g_cfg.startReport = GetPrivateProfileIntA("MAIN", "StartReport", 0, g_ini) != 0;
    g_cfg.areaReports = GetPrivateProfileIntA("MAIN", "AreaReports", 1, g_ini) != 0;
    GetPrivateProfileStringA("MAIN", "ExtraTutorials", "", g_cfg.extraTutorials, sizeof(g_cfg.extraTutorials), g_ini);
    g_cfg.commandVoices = GetPrivateProfileIntA("MAIN", "CommandVoices", 1, g_ini) != 0;
    g_cfg.agentVoices = GetPrivateProfileIntA("MAIN", "ArcherKestrelVoices", 1, g_ini) != 0;
    char buf[64];
    GetPrivateProfileStringA("MAIN", "EnemyBarkFrequency", "0.5", buf, sizeof(buf), g_ini);
    float f = static_cast<float>(atof(buf));
    g_cfg.enemyBarkFrequency = f < 0.0f ? 0.0f : f > 10.0f ? 10.0f : f;
    GetPrivateProfileStringA("MAIN", "EnemyBarkKeys", "FIG_INSULT,FIG_ULKP,PCOM_GENSS,PCO_LFS_A,FIG_READY,AWT_CHAT",
                             g_cfg.enemyBarkKeys, sizeof(g_cfg.enemyBarkKeys), g_ini);
    GetPrivateProfileStringA("MAIN", "MuteBarks", "", g_cfg.muteBarks, sizeof(g_cfg.muteBarks), g_ini);
    g_cfg.logBarks = GetPrivateProfileIntA("MAIN", "LogBarks", 0, g_ini) != 0;
    g_cfg.log = GetPrivateProfileIntA("MAIN", "Log", 1, g_ini) != 0;
    IniTime(&g_iniTime);
    g_pruneStates = true;
}

void ApplyBarkSettings();

void LogConfig(const char* what) {
    Log("%s: Hunter=%d Infiltration=%d StartVoice=%d ModeBanner=%d StartReport=%d AreaReports=%d "
        "ExtraTutorials=\"%s\" CommandVoices=%d ArcherKestrelVoices=%d EnemyBarkFrequency=%.2f "
        "EnemyBarkKeys=\"%s\" MuteBarks=\"%s\" LogBarks=%d",
        what, g_cfg.hunter, g_cfg.infiltration, g_cfg.startVoice, g_cfg.modeBanner, g_cfg.startReport,
        g_cfg.areaReports, g_cfg.extraTutorials, g_cfg.commandVoices, g_cfg.agentVoices, g_cfg.enemyBarkFrequency,
        g_cfg.enemyBarkKeys, g_cfg.muteBarks, g_cfg.logBarks);
}

bool Networked() {
    __try {
        return *reinterpret_cast<volatile DWORD*>(G_NetSession) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Live reload: the INI is re-read when it changes (checked at most once a second). Not in a networked
// session: there only Conviction.Sync changes settings, on both PCs at the same time.
void MaybeReload() {
    if (Networked()) return;
    DWORD now = GetTickCount();
    if (now - g_lastIniCheck < 1000) return;
    g_lastIniCheck = now;
    FILETIME t;
    if (!IniTime(&t) || CompareFileTime(&t, &g_iniTime) == 0) return;
    LoadConfig();
    LogConfig("INI reloaded");
    ApplyBarkSettings();
}

inline int& I32(BYTE* p, DWORD off) { return *reinterpret_cast<int*>(p + off); }
inline DWORD& U32(BYTE* p, DWORD off) { return *reinterpret_cast<DWORD*>(p + off); }

// -1 = no Hunter / Infiltration match manager (or unknown), 0 = Hunter, 1 = Infiltration.
int CurrentMode() {
    __try {
        BYTE* mm = *reinterpret_cast<BYTE**>(MM_Global);
        if (!mm) return -1;
        DWORD vt = *reinterpret_cast<DWORD*>(mm);
        if (vt == VT_HunterMM) return 0;
        if (vt == VT_StealthMM) return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return -1;
}

// Unknown mode counts as enabled: FlashHudHunter only exists in these two modes.
bool ModeEnabled(int mode) { return mode == 0 ? g_cfg.hunter : mode == 1 ? g_cfg.infiltration : true; }
const char* ModeName(int mode) { return mode == 0 ? "Hunter" : mode == 1 ? "Infiltration" : "?"; }

// ---------------------------------------------------------------------------------------------
// Hooks (game thread only)
// ---------------------------------------------------------------------------------------------
using ResetFn = void(__fastcall*)(BYTE* hud, void*);
using GatherFn = void(__fastcall*)(BYTE* hud, void*, DWORD arg);

// Reset leaves hud+0x9C = the old area id and hud+0x98 = -1. An Update that runs before the next Gather
// would see that as a change and request the report, so line them up when start reports are hidden.
void __fastcall Hook_HudReset(BYTE* hud, void* edx) {
    reinterpret_cast<ResetFn>(FN_HudReset)(hud, edx);
    __try {
        MaybeReload();
        if (!g_cfg.startReport && ModeEnabled(CurrentMode())) I32(hud, HUD_PrevAreaDone) = I32(hud, HUD_AreaDone);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void __fastcall Hook_HudGather(BYTE* hud, void* edx, DWORD arg) {
    int before = -2;
    __try {
        MaybeReload();
        before = I32(hud, HUD_AreaDone);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    reinterpret_cast<GatherFn>(FN_HudGather)(hud, edx, arg);
    __try {
        int after = I32(hud, HUD_AreaDone);
        if (before == -2 || after == before) return;
        int mode = CurrentMode();
        bool start = before == -1;
        bool hide = ModeEnabled(mode) && (start ? !g_cfg.startReport : !g_cfg.areaReports);
        if (hide) I32(hud, HUD_PrevAreaDone) = after;  // Update sees no change: no report
        Log("%s: %s report (area id %d -> %d) %s", ModeName(mode), start ? "start" : "area cleared", before, after,
            hide ? "hidden" : "shown");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ---------------------------------------------------------------------------------------------
// Tutorial lines (the mode banner)
// ---------------------------------------------------------------------------------------------
using JobExecFn = void(__fastcall*)(BYTE* job, void*);

// Copies an FString's text ({TCHAR* data, int count, int max}; wide in this build, narrow handled too) to ASCII.
void KeyText(BYTE* job, DWORD off, char* out, size_t n) {
    out[0] = 0;
    const BYTE* data = *reinterpret_cast<BYTE**>(job + off);
    int count = I32(job, off + 4);
    if (!data || count <= 0) return;
    bool wide = count > 1 && data[1] == 0;
    size_t i = 0;
    for (; i + 1 < n; ++i) {
        unsigned c = wide ? reinterpret_cast<const wchar_t*>(data)[i] : data[i];
        if (!c) break;
        out[i] = c < 128 ? static_cast<char>(c) : '?';
    }
    out[i] = 0;
}

bool InList(const char* list, const char* key) {
    size_t kl = strlen(key);
    for (const char* p = list; *p;) {
        while (*p == ' ' || *p == ',' || *p == '\t') ++p;
        const char* e = p;
        while (*e && *e != ',') ++e;
        const char* t = e;
        while (t > p && (t[-1] == ' ' || t[-1] == '\t')) --t;
        if (static_cast<size_t>(t - p) == kl && _strnicmp(p, key, kl) == 0) return true;
        p = e;
    }
    return false;
}

bool HideTutorial(const char* key) {
    if (!g_cfg.modeBanner) {
        if (g_cfg.hunter && _stricmp(key, "glb_tuto_COOP_2") == 0) return true;
        if (g_cfg.infiltration && _stricmp(key, "glb_tuto_COOP_4") == 0) return true;
    }
    return InList(g_cfg.extraTutorials, key);
}

void TutorialExec(DWORD fn, DWORD keyOff, BYTE* job, void* edx) {
    DWORD character = 0;
    __try {
        MaybeReload();
        char key[128];
        KeyText(job, keyOff, key, sizeof(key));
        if (U32(job, JOB_Character) && key[0]) {
            bool hide = HideTutorial(key);
            Log("Tutorial %s %s", key, hide ? "hidden" : "shown");
            if (hide) {
                character = U32(job, JOB_Character);
                U32(job, JOB_Character) = 0;  // Execute then only completes the job
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    reinterpret_cast<JobExecFn>(fn)(job, edx);
    if (character) U32(job, JOB_Character) = character;
}

void __fastcall Hook_TutorialDurExec(BYTE* job, void* edx) { TutorialExec(FN_TutorialDurExec, 0x3C, job, edx); }
void __fastcall Hook_TutorialExec(BYTE* job, void* edx) { TutorialExec(FN_TutorialExec, 0x54, job, edx); }

// ---------------------------------------------------------------------------------------------
// Handler voice at match start
// ---------------------------------------------------------------------------------------------
using MMFn = void(__fastcall*)(BYTE* mm, void*);

void StartBark(int mode, DWORD fn, BYTE* mm, void* edx) {
    bool hide = false;
    __try {
        MaybeReload();
        hide = !g_cfg.startVoice && (mode == 0 ? g_cfg.hunter : g_cfg.infiltration);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    Log("%s: game-start handler voice (%s) %s", ModeName(mode), mode == 0 ? "HUN_GST" : "INF_GST",
        hide ? "skipped" : "played");
    if (!hide) reinterpret_cast<MMFn>(fn)(mm, edx);
}

void __fastcall Hook_HunterStartBark(BYTE* mm, void* edx) { StartBark(0, FN_HunterGameStartBark, mm, edx); }
void __fastcall Hook_StealthStartBark(BYTE* mm, void* edx) { StartBark(1, FN_StealthGameStartBark, mm, edx); }

// ---------------------------------------------------------------------------------------------
// Voice barks: handler lines, Archer / Kestrel lines, unprompted enemy lines
// ---------------------------------------------------------------------------------------------
struct FStr {
    char* data;
    int num;
    int max;
};
using BarkFn = int(__fastcall*)(BYTE* mgr, void*, BYTE* pawn, FStr key, int a5, int a6, int a7, int a8, int a9);
using BarkFailedFn = void(__fastcall*)(BYTE* pawn, void*, FStr* key, int, int, int);
using FStrFreeFn = void(__fastcall*)(FStr*, void*);
using StrHashFn = int(__cdecl*)(const char*);
using StateFindFn = BYTE*(__fastcall*)(void* map, void*, int* hash);
using GetELIFn = BYTE*(__cdecl*)();

// Every state of the COOP HANDLERS family (Ben Hansen BENH, Maya Valentina MAYV) and Grimsdottir's
// Infiltration lines, collected from the barks.xml of all eight Deniable Ops maps.
const char kHandlerKeys[] =
    "BUK_FFP,BUK_FUP,BUK_HTM,BUK_OML,BUK_SUP,BUK_TUP,BUK_UPF,DET_PST,GEN_ADE,GEN_ATR,GEN_DET,GEN_KDE,GEN_KIN,"
    "GEN_KTR,HUN_ADE,HUN_AKD,HUN_GDE,HUN_GED,HUN_GST,HUN_KDE,HUN_KKD,HUN_PER,LST_EDE,LST_EHI,LST_ELW,LST_EMD,"
    "LST_GED,LST_GST,MOZ_AKD,MOZ_TSA,MOZ_WTR,INF_ADT,INF_GDT,INF_GED,INF_GST,INF_KDT";
const char kSharedWithReed[] = "GEN_ATR,GEN_KTR,MOZ_AKD";  // Tom Reed has states with these names too

constexpr BYTE CLASS_Archer = 0x16;
constexpr BYTE CLASS_Kestrel = 0x17;
constexpr float kNever = 1.0e6f;  // seconds; frequency 0

inline float& F32(BYTE* p, DWORD off) { return *reinterpret_cast<float*>(p + off); }

// Entry "K" matches key K, story variants K_ST-xxx and prefixed variants ST-xxx_K.
bool KeyMatches(const char* list, const char* key) {
    size_t kl = strlen(key);
    for (const char* p = list; *p;) {
        while (*p == ' ' || *p == ',' || *p == '\t') ++p;
        const char* e = p;
        while (*e && *e != ',') ++e;
        const char* t = e;
        while (t > p && (t[-1] == ' ' || t[-1] == '\t')) --t;
        size_t n = static_cast<size_t>(t - p);
        if (n) {
            if (n == kl && _strnicmp(p, key, n) == 0) return true;
            if (kl > n && key[n] == '_' && _strnicmp(key, p, n) == 0) return true;
            if (kl > n && key[kl - n - 1] == '_' && _strnicmp(key + kl - n, p, n) == 0) return true;
        }
        p = e;
    }
    return false;
}

// Timer value for the configured frequency: vanilla / frequency, or "never" at 0.
float Scaled(float vanilla) {
    float f = g_cfg.enemyBarkFrequency;
    return f <= 0.0f ? kNever : vanilla / f;
}

// Vanilla values per map and field, kept across levels. A save or checkpoint holds the level timers as
// this mod wrote them; when one is loaded, a value this mod wrote for that map (any frequency) is not
// taken as a new vanilla value. Map = FName of LevelInfo's top outer.
constexpr DWORD OBJ_Outer = 0x18;
constexpr DWORD OBJ_Name = 0x20;
constexpr float kSuspect = 1.0e5f;  // longer than any vanilla delay: only frequency 0 writes this

struct Known {
    DWORD map, id;
    bool has;
    float vanilla;
    float wrote[6];
    int next;
};
Known g_known[256];
int g_nKnown = 0, g_knownEvict = 0;
DWORD g_map = 0;

DWORD MapId(BYTE* li) {
    __try {
        BYTE* o = *reinterpret_cast<BYTE**>(li + OBJ_Outer);
        for (int i = 0; o && i < 8; ++i) {
            BYTE* up = *reinterpret_cast<BYTE**>(o + OBJ_Outer);
            if (!up) return U32(o, OBJ_Name);
            o = up;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return 0;
}

DWORD Fnv(const char* s) {
    DWORD h = 2166136261u;
    for (; *s; ++s) h = (h ^ static_cast<BYTE>(*s)) * 16777619u;
    return h;
}

Known* FindKnown(DWORD id) {
    for (int i = 0; i < g_nKnown; ++i)
        if (g_known[i].map == g_map && g_known[i].id == id) return &g_known[i];
    Known* k = g_nKnown < static_cast<int>(_countof(g_known)) ? &g_known[g_nKnown++]
                                                                : &g_known[g_knownEvict++ % _countof(g_known)];
    *k = Known{};
    k->map = g_map;
    k->id = id;
    return k;
}

bool Wrote(const Known& k, float v) {
    for (float w : k.wrote)
        if (w != 0.0f && w == v) return true;
    return false;
}

// A float the plugin rescales. The game rewrites these (level load, barks.xml load, save load).
struct ScaledField {
    void* owner = nullptr;
    float vanilla = 0.0f;
    float written = 0.0f;
    bool ok = false;  // vanilla known
};

// Returns true when the vanilla value or the target changed.
bool Rescale(ScaledField& s, BYTE* owner, DWORD off, const char* name) {
    float& v = F32(owner, off);
    Known* k = FindKnown(Fnv(name));
    bool fresh = s.owner != owner || v != s.written;
    if (fresh) {
        s.owner = owner;
        s.ok = true;
        if (k->has && (Wrote(*k, v) || v >= kSuspect)) {
            s.vanilla = k->vanilla;  // written by this mod, brought back by a save
        } else if (v >= kSuspect) {
            s.ok = false;  // a save made at frequency 0, vanilla never seen: left alone
            s.written = v;
            Log("%s: %.0f s from a save, vanilla unknown on this map; left as is", name, v);
            return false;
        } else {
            s.vanilla = v;
            k->has = true;
            k->vanilla = v;
            memset(k->wrote, 0, sizeof(k->wrote));
        }
    }
    if (!s.ok) return false;
    float want = Scaled(s.vanilla);
    if (v != want) v = want;
    if (!Wrote(*k, want)) {
        k->wrote[k->next] = want;
        k->next = (k->next + 1) % static_cast<int>(_countof(k->wrote));
    }
    bool changed = fresh || want != s.written;
    s.written = want;
    return changed;
}

ScaledField g_insultGap, g_voluntaryGap;

void SyncLevelTimers() {
    BYTE* eli = reinterpret_cast<GetELIFn>(FN_GetELI)();
    if (!eli) return;
    bool a = Rescale(g_insultGap, eli, ELI_InsultGap, "ELI insult gap");
    bool b = Rescale(g_voluntaryGap, eli, ELI_VoluntaryGap, "ELI unprompted-line gap");
    if (a || b)
        Log("Level timers: insult gap %.1f -> %.1f s, unprompted-line gap %.1f -> %.1f s", g_insultGap.vanilla,
            g_insultGap.written, g_voluntaryGap.vanilla, g_voluntaryGap.written);
}

struct StateEntry {
    ScaledField f;
    char name[48];
};
StateEntry g_states[128];
int g_numStates = 0;
int g_evict = 0;  // next entry to drop when the table is full

BYTE* FindState(const char* name) {
    int h = reinterpret_cast<StrHashFn>(FN_StrHash)(name);
    return reinterpret_cast<StateFindFn>(FN_StateFind)(reinterpret_cast<void*>(VA_StateMap), nullptr, &h);
}

// Puts back the vanilla delay of entry i (when the state still holds the value written here) and
// removes the entry, so a later rescale starts from the vanilla value again.
void DropState(int i, const char* why) {
    StateEntry& e = g_states[i];
    BYTE* st = FindState(e.name);
    if (st && e.f.ok && st == e.f.owner && F32(st, STATE_Delay) == e.f.written && e.f.written != e.f.vanilla) {
        F32(st, STATE_Delay) = e.f.vanilla;
        Log("Bark %s: delay %.1f -> %.1f s (%s)", e.name, e.f.written, e.f.vanilla, why);
    }
    g_states[i] = g_states[--g_numStates];
}

// A new level (map load, another LevelInfo, or the level's time went back): the table's state pointers
// may be stale. Every entry is put back to vanilla (where the state still holds the value written here)
// and dropped; the next request of each key rescales it again from the value the game has then.
scc::LevelWatch g_stateWatch;

void ForgetStatesOnNewLevel() {
    BYTE* li = reinterpret_cast<GetELIFn>(FN_GetLevelInfo)();
    if (!li) return;
    if (!g_stateWatch.Changed(li, F32(li, LI_TimeSeconds))) return;
    g_map = MapId(li);
    g_insultGap.owner = g_voluntaryGap.owner = nullptr;  // re-read: a same-address ELI may hold new values
    if (!g_numStates) return;
    Log("New level: %d bark delays put back and forgotten", g_numStates);
    for (int i = g_numStates - 1; i >= 0; --i) DropState(i, "new level");
    g_evict = 0;
}

// After a reload: keys taken out of EnemyBarkKeys get their vanilla delay back.
void PruneStates() {
    g_pruneStates = false;
    for (int i = g_numStates - 1; i >= 0; --i)
        if (!KeyMatches(g_cfg.enemyBarkKeys, g_states[i].name)) DropState(i, "no longer in EnemyBarkKeys");
}

void RescaleState(const char* name) {
    BYTE* st = FindState(name);
    if (!st) return;
    StateEntry* e = nullptr;
    for (int i = 0; i < g_numStates; ++i)
        if (g_states[i].f.owner == st) e = &g_states[i];
    if (!e) {
        if (g_numStates == _countof(g_states)) {
            // Full (many maps' story variants): drop an old one, vanilla delay restored.
            DropState(g_evict++ % g_numStates, "table full");
        }
        e = &g_states[g_numStates++];
        *e = StateEntry{};
        strncpy_s(e->name, name, _TRUNCATE);
    }
    if (Rescale(e->f, st, STATE_Delay, e->name)) Log("Bark %s: delay %.1f -> %.1f s", e->name, e->f.vanilla, e->f.written);
}

// After a frequency change: every state already in the table follows it now, not at its next request.
void RescaleTable() {
    for (int i = 0; i < g_numStates; ++i) {
        StateEntry& e = g_states[i];
        BYTE* st = FindState(e.name);
        if (st && Rescale(e.f, st, STATE_Delay, e.name))
            Log("Bark %s: delay %.1f -> %.1f s", e.name, e.f.vanilla, e.f.written);
    }
}

// Applies the bark settings now (after a reload); game thread.
void ApplyBarkSettings() {
    if (!g_barksHooked) return;
    __try {
        ForgetStatesOnNewLevel();
        SyncLevelTimers();
        if (g_pruneStates) PruneStates();
        RescaleTable();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// The request names the base state; story maps also have ST-xxx_ / _ST-xxx variants (mgr+0xB8 holds the prefix).
void RescaleStates(BYTE* mgr, const char* key) {
    RescaleState(key);
    char pre[32];
    KeyText(mgr, MGR_StoryPrefix, pre, sizeof(pre));
    size_t pl = strlen(pre);
    if (!pl) return;
    char name[128];
    snprintf(name, sizeof(name), "%s%s", pre, key);
    RescaleState(name);
    if (pre[pl - 1] == '_') pre[pl - 1] = 0;
    snprintf(name, sizeof(name), "%s_%s", key, pre);
    RescaleState(name);
}

const char* const kMuteWhy[] = {"", "handler line", "Archer/Kestrel line", "enemy unprompted line", "MuteBarks"};

void LogMuted(const char* key, int cls, int why) {
    static char last[96];
    static DWORD lastTick;
    DWORD now = GetTickCount();
    if (!g_cfg.logBarks && strcmp(last, key) == 0 && now - lastTick < 10000) return;
    strncpy_s(last, key, _TRUNCATE);
    lastTick = now;
    Log("Bark %s (class %d) muted: %s", key, cls, kMuteWhy[why]);
}

// What bark manager +0x5C held before the hook: the game's Request, or a hook another mod put there.
BarkFn g_barkNext = reinterpret_cast<BarkFn>(FN_BarkRequest);

int __fastcall Hook_BarkRequest(BYTE* mgr, void* edx, BYTE* pawn, FStr key, int a5, int a6, int a7, int a8, int a9) {
    int mute = 0;  // index into kMuteWhy
    int cls = -1;
    char k[96] = "";
    __try {
        MaybeReload();
        ForgetStatesOnNewLevel();
        SyncLevelTimers();
        if (g_pruneStates) PruneStates();
        if (pawn && key.data && key.num > 0) {
            KeyText(reinterpret_cast<BYTE*>(&key), 0, k, sizeof(k));
            cls = pawn[PAWN_BarkClass];
            bool agent = cls == CLASS_Archer || cls == CLASS_Kestrel;
            bool handler = InList(kHandlerKeys, k) && (agent || !InList(kSharedWithReed, k));
            if (InList(g_cfg.muteBarks, k)) {
                mute = 4;
            } else if (handler) {
                if (!g_cfg.commandVoices) mute = 1;
            } else if (agent) {
                if (!g_cfg.agentVoices && _strnicmp(k, "ONO_", 4) != 0) mute = 2;  // keep pain / effort sounds
            } else if (KeyMatches(g_cfg.enemyBarkKeys, k)) {
                RescaleStates(mgr, k);
                if (g_cfg.enemyBarkFrequency <= 0.0f) mute = 3;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        mute = 0;
    }
    if (mute) {
        // Same as the game's own refusal: tell the pawn the bark failed, free the key, return no entry.
        __try {
            DWORD fn = (*reinterpret_cast<DWORD**>(pawn))[PAWN_VSLOT_BarkFailed / 4];
            reinterpret_cast<BarkFailedFn>(fn)(pawn, nullptr, &key, 0, a9, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        reinterpret_cast<FStrFreeFn>(FN_FStringFree)(&key, nullptr);
        LogMuted(k, cls, mute);
        return 0;
    }
    int r = g_barkNext(mgr, edx, pawn, key, a5, a6, a7, a8, a9);
    if (g_cfg.logBarks && k[0]) Log("Bark %s (class %d) %s", k, cls, r ? "played" : "refused by the game");
    return r;
}

// ---------------------------------------------------------------------------------------------
// Install
// ---------------------------------------------------------------------------------------------
bool PatchSlot(DWORD vt, DWORD slot, DWORD expected, void* repl) {
    if (!vt || !expected) return false;
    scc::PatchLock lock;
    auto p = reinterpret_cast<DWORD*>(vt + slot);
    if (*p != expected) {
        Log("vtable %08lX+%lX holds %08lX, expected %08lX", vt, slot, *p, expected);
        return false;
    }
    DWORD old;
    if (!VirtualProtect(p, 4, PAGE_READWRITE, &old)) return false;
    *p = reinterpret_cast<DWORD>(repl);
    VirtualProtect(p, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 4);
    return true;
}

bool SigsOk(const Sig* sigs, size_t n) {
    bool ok = true;
    for (size_t i = 0; i < n; ++i) {
        if (!CheckBytes(sigs[i].va, sigs[i].Hex())) {
            Log("Signature mismatch at %08lX (%s)", sigs[i].va, sigs[i].what);
            ok = false;
        }
    }
    return ok;
}

DWORD Slot(DWORD vt, DWORD slot) { return vt ? *reinterpret_cast<DWORD*>(vt + slot) : 0; }

// Report panel part.
bool InstallReports() {
    if (!SigsOk(kSigs, sizeof(kSigs) / sizeof(kSigs[0]))) return false;
    if (Slot(VT_FlashHudHunter, SLOT_HudReset) != FN_HudReset || Slot(VT_FlashHudHunter, SLOT_HudGather) != FN_HudGather) {
        Log("FlashHudHunter slots hold %08lX / %08lX, expected %08lX / %08lX", Slot(VT_FlashHudHunter, SLOT_HudReset),
            Slot(VT_FlashHudHunter, SLOT_HudGather), FN_HudReset, FN_HudGather);
        return false;
    }
    return PatchSlot(VT_FlashHudHunter, SLOT_HudReset, FN_HudReset, reinterpret_cast<void*>(&Hook_HudReset)) &&
           PatchSlot(VT_FlashHudHunter, SLOT_HudGather, FN_HudGather, reinterpret_cast<void*>(&Hook_HudGather));
}

// Handler voice part.
bool InstallVoice() {
    if (!SigsOk(kVoiceSigs, sizeof(kVoiceSigs) / sizeof(kVoiceSigs[0]))) return false;
    if (Slot(VT_HunterMM, SLOT_MMGameStartBark) != FN_HunterGameStartBark ||
        Slot(VT_StealthMM, SLOT_MMGameStartBark) != FN_StealthGameStartBark) {
        Log("Match manager +0x57C slots hold %08lX / %08lX", Slot(VT_HunterMM, SLOT_MMGameStartBark),
            Slot(VT_StealthMM, SLOT_MMGameStartBark));
        return false;
    }
    return PatchSlot(VT_HunterMM, SLOT_MMGameStartBark, FN_HunterGameStartBark,
                     reinterpret_cast<void*>(&Hook_HunterStartBark)) &&
           PatchSlot(VT_StealthMM, SLOT_MMGameStartBark, FN_StealthGameStartBark,
                     reinterpret_cast<void*>(&Hook_StealthStartBark));
}

// A function in a loaded module other than the exe (a hook another mod put in a slot).
bool InOtherModule(DWORD fn) {
    HMODULE owner = nullptr;
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCSTR>(fn), &owner) &&
           owner && owner != GetModuleHandleA(nullptr);
}

// Voice bark part. Chains whatever +0x5C holds (the game's Request or another mod's hook), in any load order.
bool InstallBarks() {
    if (!SigsOk(kBarkSigs, sizeof(kBarkSigs) / sizeof(kBarkSigs[0]))) return false;
    scc::PatchLock lock;
    DWORD cur = Slot(VT_BarkManager, SLOT_BarkRequest);
    if (cur == reinterpret_cast<DWORD>(&Hook_BarkRequest)) return true;
    if (cur != FN_BarkRequest && !InOtherModule(cur)) {
        Log("Bark manager +0x5C holds %08lX, expected %08lX", cur, FN_BarkRequest);
        return false;
    }
    g_barkNext = reinterpret_cast<BarkFn>(cur);
    if (!PatchSlot(VT_BarkManager, SLOT_BarkRequest, cur, reinterpret_cast<void*>(&Hook_BarkRequest))) return false;
    if (cur != FN_BarkRequest) Log("Bark manager +0x5C: chained in front of a hook another mod put there (%08lX)", cur);
    return true;
}

// Mode banner / tutorial part.
bool InstallTutorials() {
    if (!SigsOk(kTutorialSigs, sizeof(kTutorialSigs) / sizeof(kTutorialSigs[0]))) return false;
    if (Slot(VT_JobTutorialDur, SLOT_JobExecute) != FN_TutorialDurExec ||
        Slot(VT_JobTutorial, SLOT_JobExecute) != FN_TutorialExec) {
        Log("DisplayTutorial execute slots hold %08lX / %08lX", Slot(VT_JobTutorialDur, SLOT_JobExecute),
            Slot(VT_JobTutorial, SLOT_JobExecute));
        return false;
    }
    return PatchSlot(VT_JobTutorialDur, SLOT_JobExecute, FN_TutorialDurExec,
                     reinterpret_cast<void*>(&Hook_TutorialDurExec)) &&
           PatchSlot(VT_JobTutorial, SLOT_JobExecute, FN_TutorialExec, reinterpret_cast<void*>(&Hook_TutorialExec));
}

}  // namespace

// Re-reads this mod's INI and applies every setting that can change while the game runs.
// Called by Conviction.Sync on the game thread, outside a running co-op match. Returns 1.
// Every hook checks g_cfg when it runs; bark delays and level timers follow the new frequency at once
// (and keys taken out of EnemyBarkKeys get their vanilla delay back).
extern "C" __declspec(dllexport) int __cdecl ConvictionReload() {
    if (!g_ini[0]) return 1;  // not running in Conviction_game.exe
    LoadConfig();
    LogConfig("Settings reloaded (Conviction.Sync)");
    ApplyBarkSettings();
    return 1;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(module);

    if (!IsGameProcess()) return TRUE;

    GetModuleFileNameA(module, g_dir, MAX_PATH);
    if (char* slash = strrchr(g_dir, '\\')) *slash = '\0';
    snprintf(g_ini, sizeof(g_ini), "%s\\ConvictionNoDebrief.ini", g_dir);
    LoadConfig();
    if (g_cfg.log) {
        g_log = OpenLog(g_dir, "ConvictionNoDebrief");
    }
    LogConfig("ConvictionNoDebrief loaded");
    Log("Game build: %s", scc::BuildName(scc::GameBuild()));
    if (scc::GameBuild() == scc::BUILD_UNKNOWN) {
        Log("Not available on this Conviction_game.exe build (%s); disabled", scc::BuildName(scc::GameBuild()));
        return TRUE;
    }
    if (GetModuleHandleA(nullptr) != reinterpret_cast<HMODULE>(0x400000)) {
        Log("Unexpected image base; disabled");
        return TRUE;
    }
    Log(InstallVoice() ? "Start voice hook installed (match manager +0x57C)"
                       : "Start voice hook NOT installed (signature mismatch)");
    Log(InstallTutorials() ? "Mode banner hook installed (DisplayTutorial jobs +0x60)"
                           : "Mode banner hook NOT installed (signature mismatch)");
    Log(InstallReports() ? "Report panel hooks installed (FlashHudHunter Reset +0xC4, Gather +0xD8)"
                         : "Report panel hooks NOT installed (signature mismatch)");
    scc::InstallLevelGen();
    g_barksHooked = InstallBarks();
    Log(g_barksHooked ? "Voice bark hook installed (bark manager +0x5C)"
                      : "Voice bark hook NOT installed (signature mismatch)");
    return TRUE;
}
