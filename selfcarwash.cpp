// SelfCarWash.asi - buy a Portable Pressure Washer at normal shops, keep it in the trunk, wash your own car
// manually anywhere (GTA VI, VODKA / ViceHook).
//
// Features
//   * Buy a Portable Pressure Washer for $1,000 at normal convenience / hardware stores: on foot within
//     StoreRadius of a store counter / till / cashier / 24-7 shop prop while HasPressureWasher == 0. Hold A
//     (INPUT_FRONTEND_ACCEPT) for HoldModeMs with the left stick inside a 0.45 deadzone. Cash is read with the
//     wallet natives (currency_cash inventory item); buying sets HasPressureWasher=1 in SelfCarWash.ini so the
//     washer is kept permanently across restarts. Insufficient funds shows "Insufficient funds ($1,000 required)."
//   * Owned washer: on foot within CarRadius (3.5 m) of your last driven vehicle (not in combat / aiming): hold A
//     to open the trunk (door 5 if the vehicle has doors), spawn the boat-wash pressure-washer wand prop and
//     attach it to the ped's hand (WandModel / WandBone / WandOffset / WandRot in the INI).
//   * Holding the wand: hold Right Trigger (R2) or Left Click to spray when facing / aiming at your vehicle within
//     SprayDistance. The vehicle's dirt level is lowered with SET_VEHICLE_DIRT_LEVEL toward 0.0 at DirtPerSecond
//     percent per second, and a HUD box shows "Cleanliness: XX%" with a progress bar. At 100% it shows SPOTLESS!
//     and a confirmation notification.
//     NOTE: this build's natives.h has no named START_PARTICLE_FX* (water PTFX) native, no play-sound native and
//     no GET_VEHICLE_DIRT_LEVEL, so the spray uses the tracked dirt level + SET_VEHICLE_DIRT_LEVEL, and the
//     "chime" is a visual SPOTLESS flash + notification (no audio native exists).
//   * Press Y / Triangle (or keyboard Y) to put the washer away and close the trunk cleanly. Entering a vehicle or
//     walking far from the vehicle also puts it away and closes the trunk.

#include "natives.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

#include <windows.h>
#include <xinput.h>

namespace {

constexpr Hash kCurrencyCash = 0x7C407083;          // currency_cash inventory item (player wallet cash)
constexpr const wchar_t* kIniSection = L"SelfCarWash";

// ---- shop counter / cashier / 24-7 / liquor / hardware props (from ViceHook's model list) ----
struct StorePropEntry { uint64_t key; const char* name; };
static const StorePropEntry kStoreProps[] = {
#include "store_props.inc"
};

static const char* StorePropName(uint64_t key) {
    for (const auto& e : kStoreProps) if (e.key == key) return e.name;
    return nullptr;
}

// ---- pressure washer wand / prop models (boat-wash style props from the game's model list) ----
struct WasherModelEntry { const char* name; uint64_t key; };
static const WasherModelEntry kWasherModels[] = {
    { "prop_am_ped_pressurewasher_wand_anim_01a", 0x50005B90BC678D81ull },
    { "prop_am_washerwand_01a",                   0x66641DA3C3684000ull },
    { "prop_am_sprayer_pressure_01a_anim",        0x2501B1999BBD7B41ull },
    { "prop_am_ped_pressurewasher_anim_01a",      0x606ED57264FD767Cull },
    { "prop_am_sprayer_pressure_01a",             0xC09953658B7EADB5ull },
};

struct Config {
    int holdMs = 400;
    int requireOwnedVehicle = 1;  // 1 = take the washer from the trunk only of the player's own/registered vehicles
    int sectionDirtMode = 0;      // 0 = dirt level steps down per finished section (+ mud/interior scale down with it); 1 = localized dirt splashes (adds a mud layer over the car, experimental)
    float storeRadius = 3.5f;     // metres from a shop counter / cashier / store prop while on foot
    float carRadius = 3.5f;       // metres from the last driven vehicle to take the washer from the trunk
    float sprayDistance = 8.0f;   // max metres from the car that the spray reaches
    float dirtPerSecond = 12.0f;  // dirt percent removed per second of spraying (100 -> 0)
    uint64_t wandKey = 0x50005B90BC678D81ull;
    // GTA VI skeleton bones are 32-bit joaat tags (NOT GTA V 16-bit ids): SKEL_R_Hand = 0xB35ABA83.
    uint32_t wandBone = 0xB35ABA83u;   // SKEL_R_Hand (original tuned placement; IK moves both hands)
    float wandOffX = 0.120f, wandOffY = 0.000f, wandOffZ = -0.080f;   // LOCKED-IN tuned attach offset (hand bone)
    float wandRotX = 0.0f, wandRotY = -50.0f, wandRotZ = -83.0f;  // LOCKED-IN tuned rotation in degrees; mission bone forces (0,pi,0)
    // GTA VI water spray PTFX: USE_PARTICLE_FX_ASSET(asset) + START_PARTICLE_FX_LOOPED_AT_COORD(effect, ...).
    std::string ptfxAsset = "scr_act_power_washer";            // PTFX effect list (asset) name
    std::string ptfxEffect = "scr_act_power_washer"; // water jet effect name in that list
    float ptfxScale = 1.0f;
    float ptfxEvoValue = 1.0f;     // SET_PARTICLE_FX_LOOPED_EVOLUTION value (1.0 = full jet)
    float ptfxOffX = 0.120f, ptfxOffY = 0.000f, ptfxOffZ = -0.080f;  // water effect bone-local offset: same as the wand/cannon attach offset
    float ptfxRotX = 0.0f, ptfxRotY = 0.0f, ptfxRotZ = 0.0f;
    int ptfxUseWandTip = 1;        // 1 = emit from the wand nozzle point (wand forward * PtfxTipForward + PtfxTipLocalX/Y/Z)
    float ptfxTipForward = 0.65f;  // metres along the wand prop's world forward vector (its barrel direction)
    float ptfxTipX = 0.0f, ptfxTipY = 0.0f, ptfxTipZ = 0.0f;  // extra tip offset in wand local space
    float ptfxYawOffset = 0.0f;    // extra yaw (deg) added to the camera aim rotation (if the jet points sideways)
    float ptfxPitchOffset = 0.0f;  // extra pitch (deg) added to the camera aim rotation
    int aimSimulate = 0;           // 1 = use the game's own aiming state (SET_PLAYER_SIMULATE_AIMING) while LT is held so the arms follow the aim
    int useHoldAnim = 1;           // 1 = play the pressure-washer hold/aim clip while spraying (the clip itself emits the game water!)
    int useOwnPtfx = 0;            // 0 = use the game water baked into the hold anim clip; 1 = our own PTFX (cannon offset)
    int holdAnimUpperBody = 1;     // 1 = upper-body-only flag (16) so the legs can still walk
    int holdAnimMovement = 1;      // 1 = movement-allowed flag (32)
    std::string holdAnimDict = "ambient@scenarios@prop@pressurewasher@wall@male_a@average@base";
    std::string holdAnimClip = "base";
    // ---- aim pose clips + pitch mapping (all tunable in the INI, boat-cleaning minigame dictionary) ----
    // Vertical levels: 0 = idle (middle) | +1 = idle_up | +2 = up | -1 = idle_down | -2 = down.
    // Raw gameplay camera pitch in third person rests around -25..-30 deg (always looking slightly down), so the
    // mapping is relative to AimPitchNeutralDeg: rel = cameraPitch - neutral. |rel| <= step -> idle; step..2*step ->
    // idle_up / idle_down; beyond 2*step -> up / down. Left/right 45 diagonals combine vlevel with the right-stick X.
    std::string aimClipIdle = "aim_idle_jason";
    std::string aimClipIdleUp = "aim_idle_up_0_jason";
    std::string aimClipIdleDown = "aim_idle_down_0_jason";
    std::string aimClipUp = "aim_up_0_jason";
    std::string aimClipDown = "aim_down_0_jason";
    std::string aimClipLeft = "aim_left_90_jason";
    std::string aimClipRight = "aim_right_90_jason";
    std::string aimClipUpLeft = "aim_up_left_45_jason";
    std::string aimClipUpRight = "aim_up_right_45_jason";
    std::string aimClipDownLeft = "aim_down_left_45_jason";
    std::string aimClipDownRight = "aim_down_right_45_jason";
    std::string aimClipIdleUpLeft = "aim_idle_up_left_45_jason";
    std::string aimClipIdleUpRight = "aim_idle_up_right_45_jason";
    std::string aimClipIdleDownLeft = "aim_idle_down_left_45_jason";
    std::string aimClipIdleDownRight = "aim_idle_down_right_45_jason";
    float aimPitchNeutralDeg = -27.0f;  // camera pitch (deg) treated as level / middle aim
    float aimPitchStepDeg = 6.0f;       // pitch width (deg) of each band around neutral: 5 levels fit inside ~28 deg of camera travel
    float aimPitchHysteresisDeg = 2.0f; // extra pitch beyond a band boundary needed to step to the next level
    float aimBlendSec = 0.40f;          // cross-fade time (seconds) when switching aim pose clips
    int aimSwitchCooldownMs = 200;      // minimum time between pose clip switches so blends are not cut off
};
static Config g_cfg;

static std::wstring g_iniPath;
static HMODULE g_module = nullptr;

// persistent state
static bool g_hasWasher = false;   // HasPressureWasher= in the INI
static int g_spentCash = 0;        // SpentCash= tracked spending (wallet cash is read by native, no debit native)

// runtime state
static Entity g_lastVehicle{};
static Entity g_wandObj{};
static Entity g_trunkVeh{};
static bool g_trunkOpen = false;
static Entity g_trunkWasher{};                 // prop_am_ped_... placed behind the trunk
static bool g_carryMachineActive = false;      // whole machine picked up in front of the ped (move/place mode)
static uint64_t g_trunkWasherModel = 0;
static const uint64_t kTrunkWasherModelKey = 0x2F30DF7852041464ull;  // prop_am_pressurewasher_electric_01a (64-bit key from OpenSix)
static bool g_holdingWand = false;
static float g_dirtLevel = 100.0f;  // tracked vehicle dirt level 100 (dirty) -> 0 (clean) (100 - sum of section cleanliness)
// 4 car sections, each worth 25% of the total cleanliness: 0 = front-left, 1 = front-right, 2 = rear-left, 3 = rear-right
static float g_quadClean[4] = { 25.0f, 25.0f, 25.0f, 25.0f };
static int g_sprayQuad = -1;         // section the aim point is on while spraying (-1 not spraying)
static int g_loggedSprayQuad = -1;
static float g_startDirtLevel = 1.0f; // real dirt (0..1) the car had when the wash started (never add dirt above this)
static float g_startMud = 0.0f;       // real mud level (0..1) at wash start, scaled down with the dirt level
static float g_startInteriorDirt = 0.0f; // real interior dirt (0..1) at wash start, scaled down with the dirt level
static int g_lastResetSection = 0;     // last finished-section count that had its mud/decal layer cleared
static bool g_finalCleanDone = false; // final deep-clean level (_RESET_ALL_VEHICLE_DIRT) applied for this wash
static bool g_spotlessAnnounced = false;
static bool g_sprayLogged = false;
static uint64_t g_ptfxHandle = 0;         // active looped water spray PTFX handle: FULL 64-bit handle returned by the start native
static int g_ptfxDebugIdx = -1;              // -1 = use asset/effect from the INI; >= 0 = F5 debug candidate
static int g_ptfxMode = 0;                  // 1 = wand-entity, 2 = hand-bone, 3 = at-coord
static std::string g_activePtfxAsset;        // currently selected PTFX asset (INI value or F5 cycle)
static std::string g_activePtfxEffect;       // currently selected PTFX effect
static uint32_t g_wandBoneTag = 0xB35ABA83u;  // bone tag actually used for the wand hand attachment
static bool g_holdAnimActive = false;         // pressure-washer holding/aiming clip currently playing
static bool g_holdAnimPreview = false;        // F5 preview: keep the candidate clip playing until F5/RT/put-away
static bool g_wandClipActive = false;         // paired *_washer clip currently playing on the wand prop entity
static Hash g_holdAnimWasherHash = 0;
static ULONGLONG g_wandClipStart = 0;
static Entity g_holdAnimPed{};
static Hash g_holdAnimDictHash = 0, g_holdAnimClipHash = 0;
static int g_holdClipIdx = 0;                 // F3 cycles the holding/aim clip candidates
static int g_tipAxisIdx = 4;                  // F4 cycles the 6 wand-local axes; 3/6 (+Y) was the user-tested nearest to the cannon
static int g_wandBoneIndex = 0;               // right-hand bone index actually used for the attach (logged + on HUD)
static uint64_t g_wandModelUsed = 0;           // 64-bit model key of the spawned wand prop (released on put away)
static ULONGLONG g_holdAnimNextCheck = 0;     // next 250 ms is-playing check for the hold animation
static bool g_missionBoneFound = false;       // true = mission bone 0xF9DC9E49 exists on this ped (use pi rotation)
static Vector3 WandRotRad();
static bool g_aimActive = false;
static bool g_simAimingActive = false;        // SET_PLAYER_SIMULATE_AIMING currently ON (game aiming state drives the arms)
static float g_aimPitchOffset = 0.0f;         // B (up) / X (down) aim pitch offset while LT aim is held, degrees
static ULONGLONG g_lastArmAimLog = 0;              // LT / RMB aim
static Vector3 g_lastIkTarget{};
static Vector3 g_lastIkGrip{};
static bool g_lhCal = false;                 // left-hand attach calibrated to reproduce the tuned right-hand wand placement
static bool g_lhCalTried = false;            // calibration attempted once per equip (no per-frame retries)
static bool g_lhWarningShown = false;
static Vector3 g_lhOff{}, g_lhRot{};         // calibrated left-hand-local offset / rotation
static ULONGLONG g_holdStart = 0;
static bool g_waitARelease = false;
static std::string g_status;
static bool g_statusErr = false;
static ULONGLONG g_statusUntil = 0;

// cached store proximity scan
static ULONGLONG g_lastStoreScan = 0;
static bool g_storeNear = false;
static std::string g_storeName;

// ---------------------------------------------------------------- helpers

static std::wstring TrimW(const std::wstring& in) {
    size_t a = 0, b = in.size();
    while (a < b && iswspace(in[a])) ++a;
    while (b > a && iswspace(in[b - 1])) --b;
    return in.substr(a, b - a);
}

static std::string WToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string out((size_t)n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &out[0], n, nullptr, nullptr);
    return out;
}

static Vector3 MakeVec(float x, float y, float z) {
    Vector3 v{};
    v.x = x; v.y = y; v.z = z;
    return v;
}

static float Dist3D(const Vector3& a, const Vector3& b) {
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

static inline Hash Joaat(const char* text) {
    uint32_t h = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
        h += c;
        h += (h << 10);
        h ^= (h >> 6);
    }
    h += (h << 3);
    h ^= (h >> 11);
    h += (h << 15);
    return (Hash)h;
}

static bool GameHasFocus() {
    HWND h = GetForegroundWindow();
    if (!h) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

static bool KeyDown(int vk) {
    if (vk == 0) return false;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static inline uint64_t ModelKey(Entity e) {
    return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, e);  // ENTITY::GET_ENTITY_MODEL (64-bit model key)
}

static bool EntityUsable(Entity e) {
    return e.valid() && ENTITY::DOES_ENTITY_EXIST(e) != FALSE;
}

// Player-owned / registered vehicles. IS_VEHICLE_STOLEN alone is not enough (it flips on the same car), so the
// ownership check also uses the game's "parked and unclaimed" flag: an ambient / not owned car is unclaimed, while a
// car that is yours (registered / kept, taken from your garage) is claimed. Unclaimed cars are refused.
// Natives from the 1.0.2.1 map (no wrappers in this SDK's natives.h):
//   VEHICLE::_GET_IS_VEHICLE_PARKED              0x37092468DD860B52  (vehicle) -> bool
//   VEHICLE::_GET_IS_VEHICLE_PARKED_AND_UNCLAIMED 0x55884961C95B8932 (vehicle) -> bool
static bool IsRegisteredOwnedVehicle(Entity veh) {
    if (!EntityUsable(veh)) return false;
    const bool stolen = VEHICLE::IS_VEHICLE_STOLEN(veh) != FALSE;
    const bool parked = vh::invoke<BOOL>(0x37092468DD860B52ull, veh) != FALSE;
    const bool unclaimed = vh::invoke<BOOL>(0x55884961C95B8932ull, veh) != FALSE;
    return !stolen && !unclaimed;
}

// Real current vehicle dirt (0 = clean .. 1 = fully dirty; the native exists in the 1.0.2.1 table even though it has
// no wrapper in this SDK's natives.h). Starting from the real value stops a clean car from snapping dirty on spray.
static float ReadVehicleDirtLevel(Entity veh) {
    if (!EntityUsable(veh)) return 0.0f;
    const float d = vh::invoke<float>(0x08DEC77710F86AAAull, veh);   // VEHICLE::GET_VEHICLE_DIRT_LEVEL
    if (!std::isfinite(d) || d < 0.0f) return 0.0f;
    return d > 1.0f ? 1.0f : d;
}

static void SetStatus(const char* text, bool err) {
    g_status = text ? text : "";
    g_statusErr = err;
    g_statusUntil = GetTickCount64() + 4000;
}

// ---------------------------------------------------------------- INI

static std::wstring ReadIniStr(const wchar_t* key, const wchar_t* def) {
    wchar_t buf[1024] = {};
    GetPrivateProfileStringW(kIniSection, key, def, buf, 1024, g_iniPath.c_str());
    return TrimW(buf);
}

static std::string ReadIniClip(const wchar_t* key, const char* def) {
    std::string s = WToUtf8(ReadIniStr(key, L""));
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    s = s.substr(a, b - a);
    return s.empty() ? std::string(def) : s;
}

static int ReadIniInt(const wchar_t* key, int def, int lo, int hi) {
    std::wstring v = ReadIniStr(key, L"");
    if (v.empty()) return def;
    wchar_t* end = nullptr;
    long n = wcstol(v.c_str(), &end, 0);
    if (end == v.c_str()) return def;
    if (n < lo) n = lo;
    if (n > hi) n = hi;
    return (int)n;
}

static uint32_t ReadIniU32(const wchar_t* key, uint32_t def) {
    std::wstring v = ReadIniStr(key, L"");
    if (v.empty()) return def;
    wchar_t* end = nullptr;
    unsigned long n = wcstoul(v.c_str(), &end, 0);
    if (end == v.c_str()) return def;
    return (uint32_t)n;
}

static float ReadIniFloat(const wchar_t* key, float def, float lo, float hi) {
    std::wstring v = ReadIniStr(key, L"");
    if (v.empty()) return def;
    wchar_t* end = nullptr;
    double d = wcstod(v.c_str(), &end);
    if (end == v.c_str() || !std::isfinite(d)) return def;
    if (d < lo) d = lo;
    if (d > hi) d = hi;
    return (float)d;
}

static void WriteIniStr(const wchar_t* key, const wchar_t* value) {
    WritePrivateProfileStringW(kIniSection, key, value, g_iniPath.c_str());
}

static void WriteIniInt(const wchar_t* key, int value) {
    wchar_t buf[32] = {};
    swprintf(buf, 32, L"%d", value);
    WritePrivateProfileStringW(kIniSection, key, buf, g_iniPath.c_str());
}

static void WriteIniFloat(const wchar_t* key, float value, int decimals) {
    wchar_t buf[48] = {};
    if (decimals <= 1) swprintf(buf, 48, L"%.1f", value);
    else swprintf(buf, 48, L"%.3f", value);
    WritePrivateProfileStringW(kIniSection, key, buf, g_iniPath.c_str());
}

static bool KeyPressedOnce(int vk) {
    static bool prev[256] = {};
    if (vk < 0 || vk > 255) return false;
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool pressed = down && !prev[vk];
    prev[vk] = down;
    return pressed;
}

static void EnsureIniTemplate() {
    if (GetFileAttributesW(g_iniPath.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_iniPath.c_str(), L"wb") != 0 || !f) return;
    const char* tmpl =
        "; SelfCarWash - Portable Pressure Washer: buy at normal stores, keep in the trunk, wash your car anywhere\r\n"
        "; Edit while the game is closed, or press Insert in game to reload plugins.\r\n"
        ";\r\n"
        "; HasPressureWasher = 1 once bought; kept permanently across restarts (do not set 0 unless you want to reset).\r\n"
        "; SpentCash = tracked cash spending for the purchase (written by the plugin; subtracted from the wallet\r\n"
        ";             reading, because this build's natives.h has no cash-debit native).\r\n"
        "; HoldModeMs = milliseconds A / INPUT_FRONTEND_ACCEPT must be held (default 400).\r\n"
        "; SectionDirtMode = 0 (default): dirt level steps down per finished 25% section (1.0 -> 0.75 -> 0.50 -> 0.25 -> 0)\r\n"
        ";   with mud + interior dirt scaling down with the same remaining dirt fraction. 1 = localized dirt splashes\r\n"
        ";   (experimental; paints localized mud over the dirty sections, can look like a mud layer until all finish).\r\n"
        "; RequireOwnedVehicle = 1 (default): take the pressure washer out of the trunk only of your own registered / owned\r\n"
        ";   vehicles (stolen / random cars are refused with a message). 0 = allow any last driven vehicle.\r\n"
        "; StoreRadius = metres from a store counter / till / cashier / 24-7 shop prop to buy while on foot (default 3.5).\r\n"
        "; CarRadius = metres from your last driven vehicle to take the washer from the trunk (default 3.5).\r\n"
        "; SprayDistance = max metres from the vehicle that the spray reaches (default 8).\r\n"
        "; DirtPerSecond = dirt percent removed per second of spraying (default 12 -> about 8 seconds from dirty to spotless).\r\n"
        "; WandModel = prop model used for the hand-held pressure washer wand (name or 0x key). Built-in models:\r\n"
        ";             prop_am_ped_pressurewasher_wand_anim_01a (default), prop_am_washerwand_01a,\r\n"
        ";             prop_am_sprayer_pressure_01a_anim, prop_am_ped_pressurewasher_anim_01a, prop_am_sprayer_pressure_01a\r\n"
        "; WandBone = GTA VI 32-bit joaat skeleton bone tag the wand attaches to (default 0xA49BBD43 = SKEL_L_Hand, left hand holds/aims).\r\n"
        ";            Other tags: SKEL_R_Hand 0xB35ABA83, SKEL_R_Forearm 0xB409B89D, SKEL_L_Forearm 0x052EA8FA.\r\n"
        ";            Old GTA V 16-bit ids (28422) are ignored and replaced by 0xB35ABA83.\r\n"
        "; WandOffsetX / WandOffsetY / WandOffsetZ = wand attach offset in hand space.\r\n"
        "; WandRotX / WandRotY / WandRotZ = wand attach rotation in hand space (use these to aim the wand forward).\r\n"
        "; --- Water spray PTFX (GTA VI: USE_PARTICLE_FX_ASSET + START_PARTICLE_FX_LOOPED_AT_COORD) ---\r\n"
        "; PtfxAsset = PTFX effect list (asset) name; PtfxEffect = water jet effect name in that list.\r\n"
        ";   Default: scr_car_wash / scr_car_wash_spray_rinse (scale 1.5). The asset is requested with\r\n"
        ";   REQUEST_NAMED_PTFX_ASSET and waited for (HAS_NAMED_PTFX_ASSET_LOADED) before USE_PARTICLE_FX_ASSET,\r\n"
        ";   then the looped effect is attached directly to the wand prop entity (START_PARTICLE_FX_LOOPED_ON_ENTITY).\r\n"
        ";   F5 while the plugin is running cycles a live debug list and shows the active asset/effect on screen:\r\n"
        ";     1. scr_act_power_washer / scr_act_power_washer\r\n"
        ";     2. scr_act_power_washer / sp_tool_pressure_washer\r\n"
        ";     3. scr_car_wash / scr_car_wash_spray_rinse\r\n"
        ";     4. ent_core / ent_anm_tool_pressure_washer\r\n"
        "; PtfxScale = effect scale (default 1.0). PtfxEvolutionValue = looped evolution 0x9077A2AC value (0..1, default 1.0 = full jet).\r\n"
    "; PtfxOffsetX/Y/Z = offset on the wand prop. PtfxRotX/Y/Z = rotation degrees.\r\n"
    "; PtfxUseWandTip=1 emits the jet from the wand's nozzle point = wand prop origin + its barrel axis (auto-detected\r\n"
    ";   plus local nudges PtfxTipX/Y/Z. The jet is aimed at the point 12 m ahead of the gameplay camera; PtfxYawOffset / PtfxPitchOffset\r\n"
    ";   add degrees if the jet needs nudging.\r\n"
    "; HoldAnim=1 plays the game pressure-washer hold clip ONLY while LT+RT are held: that clip itself emits the game's\r\n"
    ";   own water jet from the wand, so releasing LT+RT stops the water. UsePtfx=0 keeps our own extra PTFX off.\r\n"
    ";   HoldAnimDict / HoldAnimClip are retained for compatibility but not used by the camera-aim setup.\r\n"
    ";   The mission tool is equipped while held, and DISABLE_PLAYER_FIRING prevents bullets.\r\n"
    ";   Press F4 (while testing) to cycle the 6 nozzle tip axes (+X,-X,+Y,-Y,+Z,-Z) used by the at-coord fallback.\r\n"
    "; Live wand tuning while the wand is out: Numpad 4/6 = offset X -/+, 8/2 = offset Y +/-, 9/3 = offset Z -/+;\r\n"
    ";   Numpad 1/7 = rot X -/+, 0/. = rot Y -/+, -/+ = rot Z -/+. Offset steps 0.02 m (Shift 0.005, Ctrl 0.05);\r\n"
    ";   rotation steps 1 deg (Shift 0.1 deg fine, Ctrl 5 deg coarse).\r\n"
    ";   Plain Numpad keys now tune the WATER effect (PtfxOffsetX/Y/Z, PtfxRotX/Y/Z; default 0 = bone origin / hand)\r\n"
    ";   live while spraying. Hold ALT with the same keys to tune/re-attach the wand prop instead.\r\n"
    ";   Numpad Enter (or Enter) writes wand + water effect values to the INI and the log.\r\n"
        "; --- Aim pose clips (boat-cleaning minigame dictionary) + vertical pitch mapping ---\r\n"
        ";   The gameplay camera in third person rests around -27 deg (always looking slightly down), so the\r\n"
        ";   vertical aim bands are RELATIVE to AimPitchNeutralDeg: rel = smoothedCamPitch - AimPitchNeutralDeg.\r\n"
        ";   |rel| <= AimPitchStepDeg -> middle (AimClipIdle); rel in +step..+2*step -> AimClipIdleUp;\r\n"
        ";   rel > +2*step -> AimClipUp; rel in -2*step..-step -> AimClipIdleDown; rel < -2*step -> AimClipDown.\r\n"
        ";   Right stick left/right while aiming picks the matching 45-degree diagonal clip; pure left/right in\r\n"
        ";   the middle band uses AimClipLeft / AimClipRight (90 degree clips).\r\n"
        ";   F5 while holding the wand cycles all 19 boat-minigame clips so you can preview/tune them live.\r\n"
        "; AimPitchNeutralDeg = camera pitch (deg) treated as level / middle aim (default -27).\r\n"
        "; AimPitchStepDeg = pitch width (deg) of each band around neutral (default 6; 5 levels fit inside ~28 deg of camera travel).\r\n"
        "; AimPitchHysteresisDeg = extra pitch (deg) beyond a band boundary before stepping to the next level (default 2).\r\n"
        "; AimBlendSec = cross-fade time (seconds) when the pose switches to another clip (default 0.40).\r\n"
        "; AimSwitchCooldownMs = minimum milliseconds between pose clip switches so a blend is never cut off (default 200).\r\n"
        ";   Pose switches play the new clip directly over the old one (no stop/clear) so the arms blend between poses;\r\n"
        ";   the next level is taken one step at a time, so up/down runs through the middle clips in order.\r\n"
        "; AimClipIdle=aim_idle_jason\r\n"
        "; AimClipIdleUp=aim_idle_up_0_jason\r\n"
        "; AimClipIdleDown=aim_idle_down_0_jason\r\n"
        "; AimClipUp=aim_up_0_jason\r\n"
        "; AimClipDown=aim_down_0_jason\r\n"
        "; AimClipLeft=aim_left_90_jason\r\n"
        "; AimClipRight=aim_right_90_jason\r\n"
        "; AimClipUpLeft=aim_up_left_45_jason\r\n"
        "; AimClipUpRight=aim_up_right_45_jason\r\n"
        "; AimClipDownLeft=aim_down_left_45_jason\r\n"
        "; AimClipDownRight=aim_down_right_45_jason\r\n"
        "; AimClipIdleUpLeft=aim_idle_up_left_45_jason\r\n"
        "; AimClipIdleUpRight=aim_idle_up_right_45_jason\r\n"
        "; AimClipIdleDownLeft=aim_idle_down_left_45_jason\r\n"
        "; AimClipIdleDownRight=aim_idle_down_right_45_jason\r\n"
        "\r\n"
        "[SelfCarWash]\r\n"
        "HasPressureWasher=0\r\n"
        "SpentCash=0\r\n"
        "HoldModeMs=400\r\n"
        "RequireOwnedVehicle=1\r\n"
        "SectionDirtMode=0\r\n"
        "StoreRadius=3.5\r\n"
        "CarRadius=3.5\r\n"
        "SprayDistance=8.0\r\n"
        "DirtPerSecond=12.0\r\n"
        "WandModel=prop_am_ped_pressurewasher_wand_anim_01a\r\n"
        "WandBone=0xB35ABA83\r\n"
        "WandOffsetX=0.120\r\n"
        "WandOffsetY=0.000\r\n"
        "WandOffsetZ=-0.080\r\n"
        "WandRotX=0.0\r\n"
        "WandRotY=-50.0\r\n"
        "WandRotZ=-83.0\r\n"
        "PtfxAsset=scr_act_power_washer\r\n"
        "PtfxEffect=scr_act_power_washer\r\n"
        "PtfxScale=1.0\r\n"
    "PtfxEvolutionValue=1.0\r\n"
        "PtfxOffsetX=0.120\r\n"
        "PtfxOffsetY=0.000\r\n"
        "PtfxOffsetZ=-0.080\r\n"
        "PtfxRotX=0.0\r\n"
        "PtfxRotY=0.0\r\n"
        "PtfxRotZ=0.0\r\n"
        "PtfxUseWandTip=1\r\n"
        "PtfxTipForward=0.65\r\n"
        "PtfxTipX=0.0\r\n"
        "PtfxTipY=0.0\r\n"
        "PtfxTipZ=0.0\r\n"
        "PtfxYawOffset=0.0\r\n"
        "PtfxPitchOffset=0.0\r\n"
        "AimSimulate=0\r\n"
        "UsePtfx=0\r\n"
        "HoldAnim=1\r\n"
        "HoldAnimUpperBody=1\r\n"
        "HoldAnimMovement=1\r\n"
        "HoldAnimDict=ambient@scenarios@prop@pressurewasher@wall@male_a@average@base\r\n"
        "HoldAnimClip=base\r\n"
        "AimPitchNeutralDeg=-27.0\r\n"
        "AimPitchStepDeg=6.0\r\n"
        "AimPitchHysteresisDeg=2.0\r\n"
        "AimBlendSec=0.40\r\n"
        "AimSwitchCooldownMs=200\r\n"
        "AimClipIdle=aim_idle_jason\r\n"
        "AimClipIdleUp=aim_idle_up_0_jason\r\n"
        "AimClipIdleDown=aim_idle_down_0_jason\r\n"
        "AimClipUp=aim_up_0_jason\r\n"
        "AimClipDown=aim_down_0_jason\r\n"
        "AimClipLeft=aim_left_90_jason\r\n"
        "AimClipRight=aim_right_90_jason\r\n"
        "AimClipUpLeft=aim_up_left_45_jason\r\n"
        "AimClipUpRight=aim_up_right_45_jason\r\n"
        "AimClipDownLeft=aim_down_left_45_jason\r\n"
        "AimClipDownRight=aim_down_right_45_jason\r\n"
        "AimClipIdleUpLeft=aim_idle_up_left_45_jason\r\n"
        "AimClipIdleUpRight=aim_idle_up_right_45_jason\r\n"
        "AimClipIdleDownLeft=aim_idle_down_left_45_jason\r\n"
        "AimClipIdleDownRight=aim_idle_down_right_45_jason\r\n";
    fwrite(tmpl, 1, std::strlen(tmpl), f);
    fclose(f);
}

static uint64_t ResolveWandModel(const std::string& raw) {
    if (raw.empty()) return kWasherModels[0].key;
    if (raw.size() > 2 && raw[0] == '0' && (raw[1] == 'x' || raw[1] == 'X')) {
        char* end = nullptr;
        unsigned long long v = strtoull(raw.c_str(), &end, 16);
        if (end && *end == 0 && v != 0) return (uint64_t)v;
    }
    std::string low = raw;
    for (auto& c : low) c = (char)tolower((unsigned char)c);
    for (const auto& m : kWasherModels) {
        std::string n = m.name;
        for (auto& c : n) c = (char)tolower((unsigned char)c);
        if (n == low) return m.key;
    }
    return kWasherModels[0].key;
}

static const char* WandModelName(uint64_t key) {
    for (const auto& m : kWasherModels) if (m.key == key) return m.name;
    return "custom";
}

static void LoadConfig() {
    wchar_t modulePath[MAX_PATH] = {};
    if (GetModuleFileNameW(g_module, modulePath, MAX_PATH) == 0) return;
    std::wstring p(modulePath);
    size_t slash = p.find_last_of(L"\\/");
    if (slash != std::wstring::npos) p.resize(slash + 1);
    else p.clear();
    g_iniPath = p + L"SelfCarWash.ini";
    EnsureIniTemplate();

    {
        std::wstring hw = ReadIniStr(L"HasPressureWasher", L"0");
        g_hasWasher = (hw == L"1" || hw == L"true" || hw == L"TRUE" || hw == L"yes" || hw == L"on");
    }
    g_spentCash = ReadIniInt(L"SpentCash", 0, 0, 2000000000);
    g_cfg.holdMs = ReadIniInt(L"HoldModeMs", 400, 100, 3000);
    g_cfg.requireOwnedVehicle = ReadIniInt(L"RequireOwnedVehicle", 1, 0, 1);
    g_cfg.sectionDirtMode = ReadIniInt(L"SectionDirtMode", 0, 0, 1);
    g_cfg.storeRadius = ReadIniFloat(L"StoreRadius", 3.5f, 1.0f, 15.0f);
    g_cfg.carRadius = ReadIniFloat(L"CarRadius", 3.5f, 1.5f, 15.0f);
    g_cfg.sprayDistance = ReadIniFloat(L"SprayDistance", 8.0f, 2.0f, 25.0f);
    g_cfg.dirtPerSecond = ReadIniFloat(L"DirtPerSecond", 12.0f, 1.0f, 200.0f);
    {
        uint32_t wb = ReadIniU32(L"WandBone", 0xB35ABA83u);
        // ignore legacy GTA V 16-bit bone ids and 0 -> GTA VI SKEL_R_Hand 32-bit joaat tag
        if (wb == 0 || wb < 0x10000u) wb = 0xB35ABA83u;
        g_cfg.wandBone = wb;
        g_wandBoneTag = wb;
    }
    {
        std::string s = WToUtf8(ReadIniStr(L"PtfxAsset", L"scr_act_power_washer"));
        size_t a = 0, b = s.size();
        while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
        s = s.substr(a, b - a);
        if (!s.empty()) g_cfg.ptfxAsset = s;
    }
    {
        std::string s = WToUtf8(ReadIniStr(L"PtfxEffect", L"scr_act_power_washer"));
        size_t a = 0, b = s.size();
        while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
        s = s.substr(a, b - a);
        if (!s.empty()) g_cfg.ptfxEffect = s;
    }
    g_cfg.ptfxScale = ReadIniFloat(L"PtfxScale", 1.0f, 0.05f, 5.0f);
    g_cfg.ptfxEvoValue = ReadIniFloat(L"PtfxEvolutionValue", 1.0f, 0.0f, 1.0f);
    g_cfg.ptfxOffX = ReadIniFloat(L"PtfxOffsetX", 0.120f, -3.0f, 3.0f);
    g_cfg.ptfxOffY = ReadIniFloat(L"PtfxOffsetY", 0.000f, -3.0f, 3.0f);
    g_cfg.ptfxOffZ = ReadIniFloat(L"PtfxOffsetZ", -0.080f, -3.0f, 3.0f);
    g_cfg.ptfxRotX = ReadIniFloat(L"PtfxRotX", 0.0f, -360.0f, 360.0f);
    g_cfg.ptfxRotY = ReadIniFloat(L"PtfxRotY", 0.0f, -360.0f, 360.0f);
    g_cfg.ptfxRotZ = ReadIniFloat(L"PtfxRotZ", 0.0f, -360.0f, 360.0f);
    g_cfg.ptfxUseWandTip = ReadIniInt(L"PtfxUseWandTip", 1, 0, 1);
    g_cfg.ptfxTipForward = ReadIniFloat(L"PtfxTipForward", 0.65f, -2.0f, 2.0f);
    g_cfg.ptfxTipX = ReadIniFloat(L"PtfxTipX", 0.0f, -2.0f, 2.0f);
    g_cfg.ptfxTipY = ReadIniFloat(L"PtfxTipY", 0.0f, -2.0f, 2.0f);
    g_cfg.ptfxTipZ = ReadIniFloat(L"PtfxTipZ", 0.0f, -2.0f, 2.0f);
    g_cfg.ptfxYawOffset = ReadIniFloat(L"PtfxYawOffset", 0.0f, -180.0f, 180.0f);
    g_cfg.ptfxPitchOffset = ReadIniFloat(L"PtfxPitchOffset", 0.0f, -90.0f, 90.0f);
    g_cfg.aimSimulate = ReadIniInt(L"AimSimulate", 0, 0, 1);
    g_cfg.useHoldAnim = ReadIniInt(L"HoldAnim", 1, 0, 1);
    g_cfg.useOwnPtfx = ReadIniInt(L"UsePtfx", 0, 0, 1);
    g_cfg.holdAnimUpperBody = ReadIniInt(L"HoldAnimUpperBody", 1, 0, 1);
    g_cfg.holdAnimMovement = ReadIniInt(L"HoldAnimMovement", 1, 0, 1);
    {
        std::string d = WToUtf8(ReadIniStr(L"HoldAnimDict", L""));
        size_t a = 0, b = d.size();
        while (a < b && (d[a] == ' ' || d[a] == '\t')) ++a;
        while (b > a && (d[b - 1] == ' ' || d[b - 1] == '\t')) --b;
        d = d.substr(a, b - a);
        if (!d.empty()) g_cfg.holdAnimDict = d;
        std::string c = WToUtf8(ReadIniStr(L"HoldAnimClip", L""));
        a = 0; b = c.size();
        while (a < b && (c[a] == ' ' || c[a] == '\t')) ++a;
        while (b > a && (c[b - 1] == ' ' || c[b - 1] == '\t')) --b;
        c = c.substr(a, b - a);
        if (!c.empty()) g_cfg.holdAnimClip = c;
    }
    // aim pose clip names + pitch mapping (all optional in the INI; these defaults are the boat-minigame Jason clips)
    g_cfg.aimClipIdle = ReadIniClip(L"AimClipIdle", "aim_idle_jason");
    g_cfg.aimClipIdleUp = ReadIniClip(L"AimClipIdleUp", "aim_idle_up_0_jason");
    g_cfg.aimClipIdleDown = ReadIniClip(L"AimClipIdleDown", "aim_idle_down_0_jason");
    g_cfg.aimClipUp = ReadIniClip(L"AimClipUp", "aim_up_0_jason");
    g_cfg.aimClipDown = ReadIniClip(L"AimClipDown", "aim_down_0_jason");
    g_cfg.aimClipLeft = ReadIniClip(L"AimClipLeft", "aim_left_90_jason");
    g_cfg.aimClipRight = ReadIniClip(L"AimClipRight", "aim_right_90_jason");
    g_cfg.aimClipUpLeft = ReadIniClip(L"AimClipUpLeft", "aim_up_left_45_jason");
    g_cfg.aimClipUpRight = ReadIniClip(L"AimClipUpRight", "aim_up_right_45_jason");
    g_cfg.aimClipDownLeft = ReadIniClip(L"AimClipDownLeft", "aim_down_left_45_jason");
    g_cfg.aimClipDownRight = ReadIniClip(L"AimClipDownRight", "aim_down_right_45_jason");
    g_cfg.aimClipIdleUpLeft = ReadIniClip(L"AimClipIdleUpLeft", "aim_idle_up_left_45_jason");
    g_cfg.aimClipIdleUpRight = ReadIniClip(L"AimClipIdleUpRight", "aim_idle_up_right_45_jason");
    g_cfg.aimClipIdleDownLeft = ReadIniClip(L"AimClipIdleDownLeft", "aim_idle_down_left_45_jason");
    g_cfg.aimClipIdleDownRight = ReadIniClip(L"AimClipIdleDownRight", "aim_idle_down_right_45_jason");
    g_cfg.aimPitchNeutralDeg = ReadIniFloat(L"AimPitchNeutralDeg", -27.0f, -90.0f, 90.0f);
    g_cfg.aimPitchStepDeg = ReadIniFloat(L"AimPitchStepDeg", 6.0f, 1.0f, 45.0f);
    g_cfg.aimPitchHysteresisDeg = ReadIniFloat(L"AimPitchHysteresisDeg", 2.0f, 0.0f, 15.0f);
    g_cfg.aimBlendSec = ReadIniFloat(L"AimBlendSec", 0.40f, 0.05f, 2.0f);
    g_cfg.aimSwitchCooldownMs = ReadIniInt(L"AimSwitchCooldownMs", 200, 0, 2000);
    g_cfg.wandOffX = ReadIniFloat(L"WandOffsetX", 0.120f, -2.0f, 2.0f);
    g_cfg.wandOffY = ReadIniFloat(L"WandOffsetY", 0.000f, -2.0f, 2.0f);
    g_cfg.wandOffZ = ReadIniFloat(L"WandOffsetZ", -0.080f, -2.0f, 2.0f);
    g_cfg.wandRotX = ReadIniFloat(L"WandRotX", 0.0f, -360.0f, 360.0f);
    g_cfg.wandRotY = ReadIniFloat(L"WandRotY", -50.0f, -360.0f, 360.0f);
    g_cfg.wandRotZ = ReadIniFloat(L"WandRotZ", -83.0f, -360.0f, 360.0f);
    {
        std::string wm = (ReadIniStr(L"WandModel", L"prop_am_ped_pressurewasher_wand_anim_01a").empty())
                             ? std::string("prop_am_ped_pressurewasher_wand_anim_01a")
                             : WToUtf8(ReadIniStr(L"WandModel", L"prop_am_ped_pressurewasher_wand_anim_01a"));
        // trim
        size_t a = 0, b = wm.size();
        while (a < b && (wm[a] == ' ' || wm[a] == '\t')) ++a;
        while (b > a && (wm[b - 1] == ' ' || wm[b - 1] == '\t')) --b;
        wm = wm.substr(a, b - a);
        g_cfg.wandKey = ResolveWandModel(wm);
    }

    g_activePtfxAsset = g_cfg.ptfxAsset;
    g_activePtfxEffect = g_cfg.ptfxEffect;
    char line[720];
    std::snprintf(line, sizeof(line),
        "SelfCarWash: loaded v1.2 (HasPressureWasher=%d SpentCash=%d HoldModeMs=%d StoreRadius=%.1f CarRadius=%.1f SprayDistance=%.1f DirtPerSecond=%.1f WandModel=%s(0x%016llX) WandBone=0x%08X PtfxAsset=%s PtfxEffect=%s PtfxScale=%.2f storeProps=%d)",
        g_hasWasher ? 1 : 0, g_spentCash, g_cfg.holdMs, g_cfg.storeRadius, g_cfg.carRadius, g_cfg.sprayDistance,
        g_cfg.dirtPerSecond, WandModelName(g_cfg.wandKey), (unsigned long long)g_cfg.wandKey, (unsigned)g_cfg.wandBone,
        g_cfg.ptfxAsset.c_str(), g_cfg.ptfxEffect.c_str(), g_cfg.ptfxScale,
        (int)(sizeof(kStoreProps) / sizeof(kStoreProps[0])));
    logLine(line);
}

// ---------------------------------------------------------------- wallet

// Wallet cash: the player's inventory count of currency_cash (same natives ViceHook uses for moneyGet).
static int ReadWalletCash(Entity ped) {
    int inv = INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED(ped);
    if (inv != 0) {
        int c = INVENTORY::_INVENTORY_GET_INVENTORY_ITEM_COUNT_WITH_ITEMID(inv, kCurrencyCash, 1);
        if (c >= 0) return c;
    }
    int pedCash = (int)PED::GET_PED_MONEY(ped);  // fallback: ped cash value
    if (pedCash > 0) return pedCash;
    return -1;  // wallet could not be read
}

static void TryBuyWasher(Entity ped) {
    if (g_hasWasher) return;
    const int price = 1000;
    int cash = ReadWalletCash(ped);
    int balance = cash - g_spentCash;
    if (cash >= 0 && balance < price) {
        showNotification("Insufficient funds ($1,000 required).");
        SetStatus("Insufficient funds ($1,000 required).", true);
        char l[260];
        std::snprintf(l, sizeof(l),
            "SelfCarWash: purchase refused: needs $%d, wallet balance $%d (cash read $%d, tracked spent $%d)",
            price, balance < 0 ? 0 : balance, cash, g_spentCash);
        logLine(l);
        return;
    }
    int before = balance;
    g_spentCash += price;
    WriteIniInt(L"SpentCash", g_spentCash);
    g_hasWasher = true;
    WriteIniStr(L"HasPressureWasher", L"1");
    showNotification("Portable Pressure Washer purchased! Hold A at your trunk to take out the washer unit, then hold A again to pick it up.");
    SetStatus("Portable Pressure Washer purchased!", false);
    char l[340];
    if (cash >= 0) {
        std::snprintf(l, sizeof(l),
            "SelfCarWash: bought Portable Pressure Washer for $%d: wallet balance $%d -> $%d (cash read $%d, tracked spent $%d) HasPressureWasher=1 saved",
            price, before, before - price, cash, g_spentCash);
    } else {
        std::snprintf(l, sizeof(l),
            "SelfCarWash: bought Portable Pressure Washer for $%d: wallet could not be read, tracked spent now $%d HasPressureWasher=1 saved",
            price, g_spentCash);
    }
    logLine(l);
}

// ---------------------------------------------------------------- store proximity

// Finds a store counter / till / cashier / 24-7 / liquor / hardware prop within StoreRadius of POS.
static bool FindNearbyStoreProp(const Vector3& pos, float radius, std::string* outName) {
    int set = ITEMSET::CREATE_ITEMSET(FALSE);
    int count = ENTITY::_GET_ENTITIES_NEAR_POINT(pos, radius, set, 3);  // 3 = objects
    if (count > 128) count = 128;
    bool found = false;
    float best = 1e9f;
    const char* bestName = nullptr;
    for (int i = 0; i < count; ++i) {
        int item = ITEMSET::GET_INDEXED_ITEM_IN_ITEMSET(i, set);
        if (item == 0) continue;
        Entity e = MISC::_GET_ENTITY_FROM_ITEM(item);
        if (!EntityUsable(e) || !ENTITY::IS_ENTITY_AN_OBJECT(e)) continue;
        const char* nm = StorePropName(ModelKey(e));
        if (!nm) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(e, TRUE);
        float d = Dist3D(c, pos);
        if (d <= radius && d < best) {
            best = d;
            bestName = nm;
            found = true;
        }
    }
    ITEMSET::DESTROY_ITEMSET(set);
    if (found && outName) *outName = bestName ? bestName : "";
    return found;
}

// ---------------------------------------------------------------- pressure washer wand

static void CloseTrunkIfOpen(const char* why) {
    if (!g_trunkOpen) return;
    g_trunkOpen = false;
    if (EntityUsable(g_trunkVeh)) {
        VEHICLE::SET_VEHICLE_DOOR_SHUT(g_trunkVeh, 5, FALSE);
        char l[220];
        std::snprintf(l, sizeof(l), "SelfCarWash: trunk closed (door 5, %s)", why ? why : "");
        logLine(l);
    }
}

static void DeleteWandObject() {
    Object o = g_wandObj;
    g_wandObj = Object{};
    if (o.valid() && ENTITY::DOES_ENTITY_EXIST(o) != FALSE) {
        logLine("SelfCarWash: cleanup: detaching wand prop");
        ENTITY::DETACH_ENTITY(o, TRUE, TRUE);
        logLine("SelfCarWash: cleanup: deleting wand prop entity");
        Any ptr = reinterpret_cast<Any>(&o);  // DELETE_ENTITY takes a pointer to the entity struct
        ENTITY::DELETE_ENTITY(ptr);
    } else {
        logLine("SelfCarWash: cleanup: no wand prop entity to delete");
    }
    if (g_wandModelUsed != 0) {
        char l[180];
        std::snprintf(l, sizeof(l), "SelfCarWash: cleanup: releasing wand model 0x%016llX", (unsigned long long)g_wandModelUsed);
        logLine(l);
        vh::invoke<void>(0xD742B065B5269106ull, g_wandModelUsed);  // SET_MODEL_AS_NO_LONGER_NEEDED (64-bit VI model key)
        g_wandModelUsed = 0;
    }
}

// ---- GTA VI water spray PTFX -------------------------------------------------------------------------------
// Named natives from the GTA VI NativeDB (HexM): START_PARTICLE_FX_LOOPED_AT_COORD / STOP_PARTICLE_FX_LOOPED /
// SET_PARTICLE_FX_LOOPED_OFFSETS / REMOVE_PARTICLE_FX. See the ID constants in main.h.
constexpr uint64_t kStartPtfxLoopedAtCoordId = 0xAEF262DAD70A4BA1ull;  // START_PARTICLE_FX_LOOPED_AT_COORD
constexpr uint64_t kStopPtfxLoopedId = 0xF774ECC4DD68F0C5ull;          // STOP_PARTICLE_FX_LOOPED(int handle, bool) [table id]
constexpr uint64_t kRemovePtfxId = 0x863676D6BA6A670Aull;               // REMOVE_PARTICLE_FX(int handle, bool) [table id]
constexpr uint64_t kSetPtfxLoopedOffsetsId = 0x36B017C42C5B56A0ull;    // SET_PARTICLE_FX_LOOPED_OFFSETS(handle, pos, rot)
constexpr uint64_t kSetPtfxLoopedEvolutionId = 0x4F05327FC98B0C76ull;  // SET_PARTICLE_FX_LOOPED_EVOLUTION(handle, nameHash, value, bool)
constexpr int kPtfxEvolutionName = (int)0x9077A2AC;                    // evolution the mission drives the power-washer effect with
constexpr uint64_t kStartPtfxLoopedOnEntityId = 0xECCBF9DEA3198DF7ull;      // START_PARTICLE_FX_LOOPED_ON_ENTITY
constexpr uint64_t kStartPtfxLoopedOnEntityBoneId = 0x57CE79C1E5D77DA6ull;  // START_PARTICLE_FX_LOOPED_ON_ENTITY_BONE

static void StopHoldAnim();
static bool PlayHoldAnim(Entity ped, const char* why, bool clearTasksFirst = true);
static void ResetWandAimPitchState();
static bool ApplyWandAttach(Entity ped, Entity obj, int bone, uint32_t boneTag, const char* why);

static void StopSprayPtfx() {
    if (g_ptfxHandle == 0) return;
    const uint64_t h = g_ptfxHandle;
    g_ptfxHandle = 0;
    g_ptfxMode = 0;
    // Evolution 0 first: with value 0 the power-washer loop emits nothing, so the jet disappears even if the handle
    // removal below is ignored for a bone-attached effect. Then STOP_PARTICLE_FX_LOOPED + REMOVE_PARTICLE_FX.
    vh::invoke<void>(kSetPtfxLoopedEvolutionId, h, kPtfxEvolutionName, 0.0f, TRUE);
    vh::invoke<void>(kStopPtfxLoopedId, h, TRUE);
    vh::invoke<void>(kRemovePtfxId, h, TRUE);
    char l[200];
    std::snprintf(l, sizeof(l), "SelfCarWash: water spray PTFX stopped (handle=0x%016llX evolution=0 + STOP + REMOVE)", (unsigned long long)h);
    logLine(l);
}

static Vector3 SprayPtfxRot() {
    return MakeVec(g_cfg.ptfxRotX, g_cfg.ptfxRotY, g_cfg.ptfxRotZ);
}

// Width estimate for layout (the installed ViceHook.dll does not export getTextWidth).
static float MeasureTextW(const char* s, float size) {
    if (!s || !*s) return 0.0f;
    return (float)std::strlen(s) * size * 0.52f;
}

// ---- F5 live debug PTFX cycle (also works before spraying) ---------------------------------------------------
struct PtfxCand { const char* asset; const char* effect; };
static const PtfxCand kPtfxDebugCands[] = {
    { "scr_act_power_washer", "scr_act_power_washer" },      // the mission's own pressure-washer effect
    { "scr_act_power_washer", "sp_tool_pressure_washer" },
    { "scr_car_wash",         "scr_car_wash_spray_rinse" },
    { "ent_core",             "ent_anm_tool_pressure_washer" },
};
static constexpr int kPtfxDebugCount = (int)(sizeof(kPtfxDebugCands) / sizeof(kPtfxDebugCands[0]));

static ULONGLONG g_lastPtfxTry = 0;
static std::string g_ptfxBanner;
static ULONGLONG g_ptfxBannerUntil = 0;

static Vector3 SprayPtfxOff() {
    return MakeVec(g_cfg.ptfxOffX, g_cfg.ptfxOffY, g_cfg.ptfxOffZ);
}

static void RefreshPtfxBanner() {
    g_ptfxBanner = "PTFX debug active";
    g_ptfxBannerUntil = GetTickCount64() + 9000;
}

static void CyclePtfxDebug() {
    g_ptfxDebugIdx = (g_ptfxDebugIdx + 1) % kPtfxDebugCount;
    g_activePtfxAsset = kPtfxDebugCands[g_ptfxDebugIdx].asset;
    g_activePtfxEffect = kPtfxDebugCands[g_ptfxDebugIdx].effect;
    if (g_ptfxHandle != 0) StopSprayPtfx();
    g_lastPtfxTry = 0;  // next spray frame starts the new effect immediately
    RefreshPtfxBanner();
    char l[320];
    std::snprintf(l, sizeof(l), "SelfCarWash: F5 PTFX debug %d/%d -> asset=%s effect=%s (scale=%.2f)",
                  g_ptfxDebugIdx + 1, kPtfxDebugCount, g_activePtfxAsset.c_str(), g_activePtfxEffect.c_str(), g_cfg.ptfxScale);
    logLine(l);
}

// Looped water jet attached directly to the wand prop entity (or the ped hand bone if the prop is missing).
static void LogPtfxMethodResult(const char* tag, const char* method, uint64_t h, bool exists, Hash asset, Hash effect) {
    const Vector3 off = SprayPtfxOff();
    const Vector3 rot = SprayPtfxRot();
    char l[600];
    std::snprintf(l, sizeof(l),
        "SelfCarWash: water spray PTFX start (%s, on=%s) asset=%s(0x%08X) effect=%s(0x%08X) scale=%.2f off=(%.2f, %.2f, %.2f) rot=(%.0f, %.0f, %.0f) handle=0x%016llX exists=%d",
        tag ? tag : "", method, g_activePtfxAsset.c_str(), (unsigned)asset, g_activePtfxEffect.c_str(), (unsigned)effect,
        g_cfg.ptfxScale, off.x, off.y, off.z, rot.x, rot.y, rot.z, (unsigned long long)h, exists ? 1 : 0);
    logLine(l);
}

// ---- holding / aiming animation (played with PLAY_ENTITY_SCRIPTED_ANIM, the way the game's scripts and ViceMenu do) ----
// Settings block layout: 8-byte header, dictionary hash +0, clip hash +4, 1.0 at +12/+16, blend in/out +24/+28,
// duration +32 (-1 = forever), flags at +48 (loop word, 1, 0x8000), -1.0 at +72. The native reads from pointer + 8.
// The loop word carries the classic anim flag bits: loop (1) | upper-body-only (16) | movement-allowed (32) = 49.
// The upper-body/movement bits let only the arms/torso play the hold clip while the legs keep walking, and the ped
// tasks are NOT cleared so walking still works.
struct HoldCand { const char* dict; const char* clip; };


static bool PlayHoldAnim(Entity ped, const char* why, bool clearTasksFirst) {
    if (!EntityUsable(ped)) return false;
    const Hash d = Joaat(g_cfg.holdAnimDict.c_str());
    const Hash c = Joaat(g_cfg.holdAnimClip.c_str());
    STREAMING::REQUEST_ANIM_DICT((int)d);
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 2000 && STREAMING::HAS_ANIM_DICT_LOADED((int)d) == FALSE) WAIT(25);
    const bool loaded = STREAMING::HAS_ANIM_DICT_LOADED((int)d) != FALSE;
    if (!loaded) {
        g_holdAnimActive = false;
        char l[420];
        std::snprintf(l, sizeof(l), "SelfCarWash: hold anim %s FAILED dict=%s(0x%08X) clip=%s(0x%08X) dictLoaded=false waited=%llums (timeout 2000 ms)",
                      why ? why : "start", g_cfg.holdAnimDict.c_str(), (unsigned)d, g_cfg.holdAnimClip.c_str(), (unsigned)c,
                      (unsigned long long)(GetTickCount64() - t0));
        logLine(l);
        return false;
    }
    alignas(16) uint8_t blk[0x100] = {};
    auto put = [&](int at, const void* v, size_t n) { std::memcpy(blk + 8 + at, v, n); };
    const uint32_t ids[2] = { (uint32_t)d, (uint32_t)c };
    const float one = 1.0f, minusOne = -1.0f;
    // ScriptedAnimParams layout (verified): +0x10 start phase, +0x14 playback rate, +0x18 weight, +0x20 blend-in (s),
    // +0x24 blend-out (s), +0x28 duration, +0x38 anim flags (1 loop | 16 upper body | 32 secondary), +0x40 secondary
    // flags, +0x48 IK flags, +0x50 blend-in override (-1 = use blend-in).
    // First pose of an aim session: clear tasks so the hold clip takes over from locomotion/idle, short blend in.
    // Pose SWITCH while aiming (clearTasksFirst=false): do NOT stop the old clip and do NOT CLEAR_PED_TASKS - just
    // start the new clip on top of the old one with a longer cross-fade (AimBlendSec) so the arms glide from the old
    // pose to the new one (stopping + clearing first made the arms drop and pop, which looked like a jump).
    const float blend = clearTasksFirst ? 0.125f : g_cfg.aimBlendSec;
    const int32_t forever = -1;
    // Anim flags stay at the proven value (loop word 1 + secondary flags 1): the upper-body bits from the INI keys
    // were tried earlier and the pose only showed reliably with 1, so they are logged but not applied.
    const uint64_t loopWord = 1ull;
    const uint64_t flags[3] = { loopWord, 1ull, 0x8000ull };
    put(0, ids, sizeof(ids));
    put(12, &one, 4); put(16, &one, 4);
    put(24, &blend, 4); put(28, &blend, 4);
    put(32, &forever, 4);
    put(48, flags, sizeof(flags));
    put(72, &minusOne, 4);
    if (clearTasksFirst) TASK::CLEAR_PED_TASKS(ped, TRUE, FALSE);
    TASK::PLAY_ENTITY_SCRIPTED_ANIM(ped, reinterpret_cast<Any>(blk));
    g_holdAnimPed = ped;
    g_holdAnimDictHash = d;
    g_holdAnimClipHash = c;
    g_holdAnimActive = true;
    // Hold off the IS_ENTITY_PLAYING_ANIM watchdog while the new clip blends in (it reports false during the blend
    // and would otherwise re-apply/restart the pose right in the middle of the transition).
    g_holdAnimNextCheck = GetTickCount64() + 600;
    // Boat-minigame paired prop animation: while the ped plays "<name>_jason", the wand entity plays "<name>_washer"
    // from the same dictionary. The two clips are authored together (same origin/frame count), so the wand sits in
    // the hands and follows the aim pose; the wand must be detached from the hand for its own clip to drive it.
    if (false && g_holdingWand && EntityUsable(g_wandObj)) {  // paired *_washer clip disabled: it dropped the wand to the ground
        const std::string cn = g_cfg.holdAnimClip;
        const size_t pos = cn.rfind("_jason");
        if (pos != std::string::npos) {
            const std::string wn = cn.substr(0, pos) + "_washer";
            const Hash wc = Joaat(wn.c_str());
            alignas(16) uint8_t blk2[0x100] = {};
            std::memcpy(blk2, blk, sizeof(blk));
            const uint32_t ids2[2] = { (uint32_t)d, (uint32_t)wc };
            std::memcpy(blk2 + 8, ids2, sizeof(ids2));
            TASK::STOP_ANIM_TASK(g_wandObj, (int)d, (int)g_holdAnimWasherHash, 1.0f);
            ENTITY::DETACH_ENTITY(g_wandObj, TRUE, TRUE);
            const Vector3 pc = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
            ENTITY::SET_ENTITY_COORDS(g_wandObj, pc, FALSE, FALSE, FALSE, TRUE, 0.0f);
            TASK::PLAY_ENTITY_SCRIPTED_ANIM(g_wandObj, reinterpret_cast<Any>(blk2));
            g_holdAnimWasherHash = wc;
            g_wandClipActive = true;
            g_wandClipStart = GetTickCount64();
            char wl[360];
            std::snprintf(wl, sizeof(wl), "SelfCarWash: wand prop clip %s(0x%08X) started on wand (paired with %s)",
                          wn.c_str(), (unsigned)wc, cn.c_str());
            logLine(wl);
        }
    }
    WAIT(25);
    const bool playing = ENTITY::IS_ENTITY_PLAYING_ANIM(ped, (int)d, (int)c, 3) != FALSE;
    char l[520];
    std::snprintf(l, sizeof(l),
        "SelfCarWash: hold anim %s dict=%s(0x%08X) clip=%s(0x%08X) dictLoaded=true waited=%llums clearTasks=%d blend=%.2f loopWord=0x%llX isPlaying=%d",
        why ? why : "start", g_cfg.holdAnimDict.c_str(), (unsigned)d, g_cfg.holdAnimClip.c_str(), (unsigned)c,
        (unsigned long long)(GetTickCount64() - t0), clearTasksFirst ? 1 : 0, blend,
        (unsigned long long)loopWord, playing ? 1 : 0);
    logLine(l);
    return playing;
}

// F5 while the washer is out: cycle the hold animation candidates (boat pressure-washer clip dictionary)
struct HoldAnimCand { const char* dict; const char* clip; };
// Boat-cleaning minigame dictionary found via OpenSix (story000.rpf): full pressure-washer aim poses for Jason
// (*_jason body clips with aim direction pitch/yaw variants) plus matching *_washer prop clips.
static const char* kBoatDict = "scripted@contact_missions@com_kbos_plndate@ig3_cleaning_boat_minigame";
static const HoldAnimCand kHoldAnimCands[] = {
    { kBoatDict, "aim_idle_jason" },                    // 1  middle / neutral
    { kBoatDict, "aim_idle_up_0_jason" },               // 2  in-between (middle -> up)
    { kBoatDict, "aim_idle_down_0_jason" },             // 3  in-between (middle -> down)
    { kBoatDict, "aim_up_0_jason" },                    // 4
    { kBoatDict, "aim_down_0_jason" },                  // 5
    { kBoatDict, "aim_left_90_jason" },                 // 6
    { kBoatDict, "aim_right_90_jason" },                // 7
    { kBoatDict, "aim_up_left_45_jason" },              // 8
    { kBoatDict, "aim_up_right_45_jason" },             // 9
    { kBoatDict, "aim_down_left_45_jason" },            // 10
    { kBoatDict, "aim_down_right_45_jason" },           // 11
    { kBoatDict, "aim_idle_up_left_45_jason" },         // 12
    { kBoatDict, "aim_idle_up_right_45_jason" },        // 13
    { kBoatDict, "aim_idle_down_left_45_jason" },       // 14
    { kBoatDict, "aim_idle_down_right_45_jason" },      // 15
    { kBoatDict, "relax_idle_jason" },                  // 16
    { kBoatDict, "aim_wash_loop_jason" },               // 17
    { kBoatDict, "start_wash_jason" },                  // 18
    { kBoatDict, "stop_wash_jason" },                   // 19
};
static constexpr int kHoldAnimCandCount = (int)(sizeof(kHoldAnimCands) / sizeof(kHoldAnimCands[0]));
static int g_holdAnimCandIdx = 0;

static void CycleHoldAnimCandidate(Entity ped) {
    g_holdAnimCandIdx = (g_holdAnimCandIdx + 1) % kHoldAnimCandCount;
    g_cfg.holdAnimDict = kHoldAnimCands[g_holdAnimCandIdx].dict;
    g_cfg.holdAnimClip = kHoldAnimCands[g_holdAnimCandIdx].clip;
    if (g_holdAnimActive) StopHoldAnim();
    char l[360];
    std::snprintf(l, sizeof(l), "SelfCarWash: F5 hold-anim candidate %d/%d dict=%s clip=%s",
                  g_holdAnimCandIdx + 1, kHoldAnimCandCount, g_cfg.holdAnimDict.c_str(), g_cfg.holdAnimClip.c_str());
    logLine(l);
    showNotification((std::string("Hold anim ") + std::to_string(g_holdAnimCandIdx + 1) + "/" + std::to_string(kHoldAnimCandCount) + ": " + g_cfg.holdAnimClip).c_str());
    g_holdAnimPreview = true;
    PlayHoldAnim(ped, "F5-cycle");
}

static void StopHoldAnim() {
    if (!g_holdAnimActive && !EntityUsable(g_holdAnimPed)) { g_holdAnimActive = false; return; }
    g_holdAnimActive = false;
    const bool pedOk = EntityUsable(g_holdAnimPed);
    if (pedOk) TASK::STOP_ANIM_TASK(g_holdAnimPed, (int)g_holdAnimDictHash, (int)g_holdAnimClipHash, 1.0f);
    if (g_wandClipActive) {
        if (EntityUsable(g_wandObj)) TASK::STOP_ANIM_TASK(g_wandObj, (int)g_holdAnimDictHash, (int)g_holdAnimWasherHash, 1.0f);
        g_wandClipActive = false;
        g_holdAnimWasherHash = 0;
        const Entity rp = EntityUsable(g_holdAnimPed) ? g_holdAnimPed : PLAYER::PLAYER_PED_ID();
        if (EntityUsable(rp) && EntityUsable(g_wandObj) && g_wandBoneIndex > 0) {
            ApplyWandAttach(rp, g_wandObj, g_wandBoneIndex, g_wandBoneTag, "restore");
            logLine("SelfCarWash: wand prop clip stopped, wand re-attached to hand");
        }
    }
    char l[260];
    std::snprintf(l, sizeof(l), "SelfCarWash: hold anim stopped (STOP_ANIM_TASK dict=0x%08X clip=0x%08X pedFound=%d)",
                  (unsigned)g_holdAnimDictHash, (unsigned)g_holdAnimClipHash, pedOk ? 1 : 0);
    logLine(l);
    g_holdAnimPed = Entity{};
}

// Every 250 ms: log dict/clip + IS_ENTITY_PLAYING_ANIM result; if the clip stopped, re-apply it.
static void MonitorHoldAnim(Entity ped, ULONGLONG now) {
    if (now < g_holdAnimNextCheck) return;
    g_holdAnimNextCheck = now + 250;
    const bool playing = EntityUsable(ped) && g_holdAnimDictHash != 0 &&
                         ENTITY::IS_ENTITY_PLAYING_ANIM(ped, (int)g_holdAnimDictHash, (int)g_holdAnimClipHash, 3) != FALSE;
    char l[320];
    std::snprintf(l, sizeof(l), "SelfCarWash: hold anim check dict=%s clip=%s isPlaying=%d (250ms)",
                  g_cfg.holdAnimDict.c_str(), g_cfg.holdAnimClip.c_str(), playing ? 1 : 0);
    logLine(l);
    if (!playing) {
        logLine("SelfCarWash: hold anim stopped -> re-applying (blend, no clear)");
        PlayHoldAnim(ped, "re-apply", false);
    }
}

// ---- water jet geometry: nozzle tip on the wand + camera aim ----
static bool g_wandTipValid = false;
static Vector3 g_wandTipLocal = MakeVec(0.0f, 0.0f, 0.0f);
static Vector3 g_wandDimsMin = MakeVec(0.0f, 0.0f, 0.0f), g_wandDimsMax = MakeVec(0.0f, 0.0f, 0.0f);
static Hash g_wandModelHash = 0;

static void ResetWandGeometry() {
    g_wandTipValid = false;
    g_wandModelHash = 0;
    g_wandTipLocal = MakeVec(0.0f, 0.0f, 0.0f);
    g_wandDimsMin = MakeVec(0.0f, 0.0f, 0.0f);
    g_wandDimsMax = MakeVec(0.0f, 0.0f, 0.0f);
}

static bool FiniteVec(const Vector3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Nozzle point on the wand. GET_MODEL_DIMENSIONS reads 0 on this build and the attached wand's forward vector is not
// its barrel axis, so the nozzle is derived from the holding pose instead: the right-hand bone plus PtfxTipForward
// metres along the ped's facing (camera yaw) direction. While spraying the ped is turned to the camera yaw, so the
// right hand holds the lance out in front of her and the nozzle sits that far ahead of the grip.
// NOTE: on this VI build GET_GAMEPLAY_CAM_ROT(2) returns RADIANS (verified from the 12:21 aim log: pitch -0.36..+0.58
// and yaw 0.27..2.48 while the camera orbited the ped; in degrees those would be no rotation at all).
static Vector3 HorizontalYawDir() {
    const Vector3 cr = CAM::GET_GAMEPLAY_CAM_ROT(2);
    const float yaw = FiniteVec(cr) ? cr.z : 0.0f;  // already radians
    return MakeVec(-std::sin(yaw), std::cos(yaw), 0.0f);
}

static Vector3 GetHandBonePos(Entity ped, const Vector3& ppos) {
    const int handIdx = PED::GET_PED_BONE_INDEX(ped, (int)g_wandBoneTag);
    const Vector3 hand = PED::GET_PED_BONE_COORDS(ped, handIdx, MakeVec(0.0f, 0.0f, 0.0f));
    if (Dist3D(hand, ppos) < 3.0f && (hand.x != 0.0f || hand.y != 0.0f || hand.z != 0.0f)) return hand;
    return MakeVec(0.0f, 0.0f, 0.0f);
}

// The nozzle on the wand is the far end of one of the prop's six local axes (grip origin at the hand). Which local
// axis that is depends on how the prop model is authored, so it is selectable live with F4 (+X,-X,+Y,-Y,+Z,-Z) and
// the water start point is GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(wand, axis * PtfxTipForward) - it follows the
// hand animation exactly because the game transforms the wand-local point.
static const Vector3 kTipAxes[6] = {
    { 1, 0, 0, 0 }, { -1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, -1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, -1, 0 },
};
static const char* const kTipAxisNames[6] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };

static void CycleTipAxis() {
    g_tipAxisIdx = (g_tipAxisIdx + 1) % 6;
    char l[240];
    std::snprintf(l, sizeof(l), "SelfCarWash: F4 nozzle tip axis %d/6 -> %s * PtfxTipForward (%.2f m from wand origin)",
                  g_tipAxisIdx + 1, kTipAxisNames[g_tipAxisIdx], g_cfg.ptfxTipForward);
    logLine(l);
    showNotification((std::string("SelfCarWash: nozzle axis ") + std::to_string(g_tipAxisIdx + 1) + "/6 = " + kTipAxisNames[g_tipAxisIdx]).c_str());
}

static Vector3 ComputeWandTipWorld(Entity ped, Entity wand, const Vector3& ppos) {
    const Vector3 yawDir = HorizontalYawDir();
    const float fwd = g_cfg.ptfxUseWandTip ? g_cfg.ptfxTipForward : 0.0f;
    if (EntityUsable(wand)) {
        const Vector3 wc = ENTITY::GET_ENTITY_COORDS(wand, TRUE);
        if (FiniteVec(wc) && Dist3D(wc, ppos) < 6.0f) {
            const Vector3 a = kTipAxes[g_tipAxisIdx];
            const Vector3 local = MakeVec(a.x * fwd + g_cfg.ptfxTipX, a.y * fwd + g_cfg.ptfxTipY, a.z * fwd + g_cfg.ptfxTipZ);
            const Vector3 tip = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(wand, local);
            if (FiniteVec(tip) && Dist3D(tip, wc) < 4.0f) return tip;
        }
    }
    if (!EntityUsable(ped)) return ppos;
    return MakeVec(ppos.x + yawDir.x * (fwd + 0.35f) + g_cfg.ptfxTipX,
                   ppos.y + yawDir.y * (fwd + 0.35f) + g_cfg.ptfxTipY,
                   ppos.z + 0.35f + g_cfg.ptfxTipZ);
}

static Vector3 ComputeCameraForward() {
    const Vector3 cr = CAM::GET_GAMEPLAY_CAM_ROT(2);
    float rx = cr.x;                                     // radians on this build
    if (!(rx == rx)) rx = 0.0f;                          // NaN guard
    if (rx < -0.6981317f) rx = -0.6981317f;              // -40 deg: don't fire straight into the ground from top-down
    if (rx > 0.4363323f) rx = 0.4363323f;                // +25 deg
    const float rz = cr.z;
    return MakeVec(-std::sin(rz) * std::cos(rx), std::cos(rz) * std::cos(rx), std::sin(rx));
}

// Direction from the nozzle tip to the point 12 m ahead of the gameplay camera (what the player is looking at).
static Vector3 ComputeAimDirFrom(const Vector3& from) {
    const Vector3 f = ComputeCameraForward();
    const Vector3 cam = CAM::GET_GAMEPLAY_CAM_COORD();
    if (FiniteVec(f) && FiniteVec(cam)) {
        const float tx = (cam.x + f.x * 12.0f) - from.x;
        const float ty = (cam.y + f.y * 12.0f) - from.y;
        const float tz = (cam.z + f.z * 12.0f) - from.z;
        const float len = std::sqrt(tx * tx + ty * ty + tz * tz);
        if (len > 0.05f) return MakeVec(tx / len, ty / len, tz / len);
    }
    return f;
}

// Section hit by the camera aim ray on an oriented box around the car: 0 front-left, 1 front-right, 2 rear-left,
// 3 rear-right, -1 if the ray does not hit the car. Local axes: forward (vehicle fwd), right = (fwd.y, -fwd.x), up.
static int AimSectionOnVehicle(Entity veh, const Vector3& camPos, const Vector3& camDir) {
    if (!EntityUsable(veh) || !FiniteVec(camPos) || !FiniteVec(camDir)) return -1;
    const Vector3 vc = ENTITY::GET_ENTITY_COORDS(veh, TRUE);
    if (!FiniteVec(vc)) return -1;
    Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(veh);
    const float fl = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y);
    if (fl > 0.001f && FiniteVec(fwd)) { fwd.x /= fl; fwd.y /= fl; } else { fwd = MakeVec(0.0f, 1.0f, 0.0f); }
    const Vector3 right = MakeVec(fwd.y, -fwd.x, 0.0f);
    const Vector3 center = MakeVec(vc.x, vc.y, vc.z + 0.65f);
    const float ox = camPos.x - center.x, oy = camPos.y - center.y, oz = camPos.z - center.z;
    const float o[3] = { ox * right.x + oy * right.y, ox * fwd.x + oy * fwd.y, oz };
    const float d[3] = { camDir.x * right.x + camDir.y * right.y, camDir.x * fwd.x + camDir.y * fwd.y, camDir.z };
    const float h[3] = { 0.95f, 2.25f, 0.85f };   // half width, half length, half height of the car box
    float tmin = -1e9f, tmax = 1e9f;
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(d[i]) < 1e-6f) {
            if (o[i] < -h[i] || o[i] > h[i]) return -1;
        } else {
            float t1 = (-h[i] - o[i]) / d[i], t2 = (h[i] - o[i]) / d[i];
            if (t1 > t2) { const float tt = t1; t1 = t2; t2 = tt; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return -1;
        }
    }
    float t = tmin > 0.05f ? tmin : tmax;
    if (t <= 0.05f) return -1;
    const float lx = o[0] + d[0] * t;   // right offset (positive = vehicle right)
    const float lf = o[1] + d[1] * t;   // forward offset (positive = front)
    const bool front = lf >= 0.0f;
    const bool rightSide = lx >= 0.0f;
    return (front ? 0 : 2) + (rightSide ? 1 : 0);
}

// Point on the wash vehicle that the gameplay camera is pointing at: the point on the camera look ray closest to the
// vehicle centre (same target the water is aimed at). Fallback (no vehicle): 10 m along the camera ray. Used to pick
// which of the 4 car sections (front/rear x left/right) the spray cleans.
static Vector3 ComputeCameraForwardRaw() {
    const Vector3 cr = CAM::GET_GAMEPLAY_CAM_ROT(2);
    float rx = cr.x;
    if (!(rx == rx)) rx = 0.0f;
    const float rz = cr.z;
    return MakeVec(-std::sin(rz) * std::cos(rx), std::cos(rz) * std::cos(rx), std::sin(rx));
}

static Vector3 ComputeAimTargetPoint() {
    const Vector3 f = ComputeCameraForward();
    const Vector3 cam = CAM::GET_GAMEPLAY_CAM_COORD();
    if (!FiniteVec(f) || !FiniteVec(cam)) return MakeVec(0.0f, 0.0f, 0.0f);
    const Vector3 fallback = MakeVec(cam.x + f.x * 10.0f, cam.y + f.y * 10.0f, cam.z + f.z * 10.0f);
    Entity veh = EntityUsable(g_trunkVeh) ? g_trunkVeh : (EntityUsable(g_lastVehicle) ? g_lastVehicle : Entity{});
    if (!EntityUsable(veh)) return fallback;
    const Vector3 vc = ENTITY::GET_ENTITY_COORDS(veh, TRUE);
    if (!FiniteVec(vc)) return fallback;
    const Vector3 center = MakeVec(vc.x, vc.y, vc.z + 0.70f);
    const float ocx = center.x - cam.x, ocy = center.y - cam.y, ocz = center.z - cam.z;
    const float tca = ocx * f.x + ocy * f.y + ocz * f.z;
    if (tca <= 0.3f) return fallback;
    float t = tca;
    if (t < 1.0f) t = 1.0f;
    if (t > 20.0f) t = 20.0f;
    return MakeVec(cam.x + f.x * t, cam.y + f.y * t, cam.z + f.z * t);
}

// Euler rotation for the at-coord effect so its jet points along world direction d. The looped power-washer effect
// sprays along its local +X axis (rot 0,0,0 with the camera facing +Y sprayed world +X = screen right), so for
// R = Rz(z)*Ry(y)*Rx(x) on (1,0,0) we need y = -asin(d.z), z = atan2(d.y, d.x), x = 0.
static Vector3 AimDirToPtfxRot(const Vector3& d) {
    float dz = d.z;
    if (dz > 1.0f) dz = 1.0f;
    if (dz < -1.0f) dz = -1.0f;
    const float elev = std::asin(dz) * 57.2957795f + g_cfg.ptfxPitchOffset;
    const float yaw = std::atan2(d.y, d.x) * 57.2957795f + g_cfg.ptfxYawOffset;
    return MakeVec(0.0f, -elev, yaw);
}

static void LogWandGeomDiag(Entity ped, Entity wand, const Vector3& sprayPos, const Vector3& aimRot) {
    static ULONGLONG last = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - last < 3000) return;
    last = now;
    const Vector3 ppos = EntityUsable(ped) ? ENTITY::GET_ENTITY_COORDS(ped, TRUE) : MakeVec(0, 0, 0);
    const Vector3 wc = EntityUsable(wand) ? ENTITY::GET_ENTITY_COORDS(wand, TRUE) : MakeVec(0, 0, 0);
    const Vector3 cr = CAM::GET_GAMEPLAY_CAM_ROT(2);
    const Vector3 cc = CAM::GET_GAMEPLAY_CAM_COORD();
    const Vector3 aim = ComputeAimDirFrom(sprayPos);
    char l[640];
    std::snprintf(l, sizeof(l),
        "SelfCarWash: wand geom diag pedPos=(%.2f, %.2f, %.2f) wandPos=(%.2f, %.2f, %.2f) tipAxis=%s tipFwd=%.2f tipLocal=(%.2f, %.2f, %.2f) sprayPos=(%.2f, %.2f, %.2f) camPos=(%.2f, %.2f, %.2f) camRot=(%.0f, %.0f, %.0f) aimDir=(%.2f, %.2f, %.2f) ptfxRot=(%.0f, %.0f, %.0f) clip=%s mode=%d",
        ppos.x, ppos.y, ppos.z, wc.x, wc.y, wc.z, kTipAxisNames[g_tipAxisIdx], g_cfg.ptfxTipForward,
        g_cfg.ptfxTipX, g_cfg.ptfxTipY, g_cfg.ptfxTipZ,
        sprayPos.x, sprayPos.y, sprayPos.z, cc.x, cc.y, cc.z,
        cr.x, cr.y, cr.z, aim.x, aim.y, aim.z, aimRot.x, aimRot.y, aimRot.z, g_cfg.holdAnimClip.c_str(), g_ptfxMode);
    logLine(l);
}

// The native table has SIX unnamed looped-start natives with the same three signatures (A and B variants):
//   at-coord:    int(hash), vector3 pos, vector3 rot, float scale, bool, bool, bool, bool, int
//   on-entity:   int(hash), entity, vector3 off, vector3 rot, float scale, bool, bool, bool, bool, int
//   on-bone:     int(hash), entity, int bone, vector3 off, vector3 rot, float scale, bool, bool, bool, bool, int
// The working ones for the mission effect are the B ids; at-coord-B is used so the jet can be placed at the wand
// nozzle and aimed in world space every frame.
struct StartVariant { uint64_t id; int kind; const char* method; };  // kind 1 = at-coord, 2 = on entity, 3 = on bone
static const StartVariant kStartVariants[] = {
    { 0x5841BD5608DDAE5Full, 2, "wand-entity-B" },     // attach directly to the wand prop (offset = barrel axis * 0.65)
    { 0x98DF1D7AC33CD18Cull, 1, "at-coord-B" },       // world position at the nozzle tip, moved/aimed each frame
    { 0x4F8D9BFB6F7973B3ull, 3, "hand-bone-B" },       // attach to the ped's hand bone (fallback)
    { 0xAEF262DAD70A4BA1ull, 1, "at-coord-A" },
    { 0xECCBF9DEA3198DF7ull, 2, "wand-entity-A" },
    { 0x57CE79C1E5D77DA6ull, 3, "hand-bone-A" },
};
static constexpr int kStartVariantCount = (int)(sizeof(kStartVariants) / sizeof(kStartVariants[0]));

static uint64_t StartSprayOnWand(Entity ped, Entity wand, const char* tag) {
    const Hash asset = Joaat(g_activePtfxAsset.c_str());
    const Hash effect = Joaat(g_activePtfxEffect.c_str());
    bool loaded = STREAMING::HAS_NAMED_PTFX_ASSET_LOADED((int)asset) != FALSE;
    if (!loaded) {
        const ULONGLONG reqStart = GetTickCount64();
        STREAMING::REQUEST_NAMED_PTFX_ASSET((int)asset);
        for (int i = 0; i < 200 && STREAMING::HAS_NAMED_PTFX_ASSET_LOADED((int)asset) == FALSE; ++i) WAIT(10);
        loaded = STREAMING::HAS_NAMED_PTFX_ASSET_LOADED((int)asset) != FALSE;
        char al[340];
        std::snprintf(al, sizeof(al), "SelfCarWash: PTFX asset request (%s) asset=%s(0x%08X) loaded=%d waited=%llums",
                      tag ? tag : "", g_activePtfxAsset.c_str(), (unsigned)asset, loaded ? 1 : 0,
                      (unsigned long long)(GetTickCount64() - reqStart));
        logLine(al);
        if (!loaded) return 0;
    }
    const Vector3 off = SprayPtfxOff();
    const Vector3 rot = SprayPtfxRot();
    Vector3 sprayPos = off;
    Vector3 aimRot = rot;
    if (EntityUsable(ped)) {
        const Vector3 ppos = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
        sprayPos = ComputeWandTipWorld(ped, wand, ppos);
        aimRot = AimDirToPtfxRot(ComputeAimDirFrom(sprayPos));
    }
    // Mission-exact water call captured from the mission trace (17:18:47): START_PARTICLE_FX_LOOPED_ON_ENTITY_BONE
    // variant 0x4F8D9BFB6F7973B3 on the ped, on the same bone as the wand prop (g_wandBoneIndex), offset (0,0,0),
    // rotation (0, pi, 0), scale 1.0. The jet is part of the held prop so it follows the hold/aim animation.
    if (false && EntityUsable(ped) && g_wandBoneIndex > 0 && nativeExists(0x4F8D9BFB6F7973B3ull)) { // disabled: emitted from the ped hand bone, water came out of the hand
        GRAPHICS::USE_PARTICLE_FX_ASSET((int)asset);
        // Exact 14 cells captured from the mission: effect, ped, bone 13, offset (0,0,0), rot (0,pi,0), scale 1.0,
        // bools 0,0,0,1, int 0 -> handle (e.g. 0x70D / 0x26408).
        // Water effect has its own live-tunable bone-local offset and extra rotation.
        const Vector3 fxOff = MakeVec(g_cfg.ptfxOffX, g_cfg.ptfxOffY, g_cfg.ptfxOffZ);
        const Vector3 wr = WandRotRad();
        const float d2r = 0.01745329252f;
        const Vector3 fxRot = MakeVec(wr.x + g_cfg.ptfxRotX * d2r, wr.y + g_cfg.ptfxRotY * d2r, wr.z + g_cfg.ptfxRotZ * d2r);
        const uint64_t h = vh::invoke<uint64_t>(0x4F8D9BFB6F7973B3ull, effect, ped, g_wandBoneIndex,
                                                fxOff, fxRot, 1.0f,
                                                FALSE, FALSE, FALSE, TRUE, 0);
        bool ex = false;
        if (h != 0) { WAIT(10); ex = vh::invoke<BOOL>(0x9E1770D5622A500Aull, h) != FALSE; }
        LogPtfxMethodResult(tag, "mission-bone-B", h, ex, asset, effect);
        if (h != 0 && ex) {
            g_ptfxMode = 2;
            LogWandGeomDiag(ped, wand, sprayPos, aimRot);
            return h;
        }
    }
    // Nozzle bone auto-detection on the wand prop: scan its skeleton bones and take the one furthest along the
    // barrel direction (wand-local -Y, the axis found closest to the cannon). Water is then started on that bone
    // with zero offset so the jet comes out of the cannon itself.
    if (EntityUsable(wand) && nativeExists(0x4F8D9BFB6F7973B3ull)) {
        int bestBone = -1;
        float bestY = 0.0f;
        for (int bi = 1; bi < 96; ++bi) {
            const Vector3 bp = ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE(wand, bi);
            if (!FiniteVec(bp) || (bp.x == 0.0f && bp.y == 0.0f && bp.z == 0.0f)) continue;
            const Vector3 bl = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(wand, bp);
            const float bd = std::sqrt(bl.x * bl.x + bl.y * bl.y + bl.z * bl.z);
            if (bd < 0.15f || bd > 3.0f) continue;
            if (bl.y < bestY) { bestY = bl.y; bestBone = bi; }
        }
        if (bestBone > 0) {
            GRAPHICS::USE_PARTICLE_FX_ASSET((int)asset);
            const Vector3 zero = MakeVec(0.0f, 0.0f, 0.0f);
            const Vector3 brot = MakeVec(0.0f, 3.14159265f, 0.0f);
            const uint64_t h = vh::invoke<uint64_t>(0x4F8D9BFB6F7973B3ull, effect, wand, bestBone, zero, brot, 1.0f, FALSE, FALSE, FALSE, TRUE, 0);
            bool ex = false;
            if (h != 0) { WAIT(10); ex = vh::invoke<BOOL>(0x9E1770D5622A500Aull, h) != FALSE; }
            char nl[260];
            std::snprintf(nl, sizeof(nl), "SelfCarWash: wand nozzle bone=%d (localY=%.3f) handle=0x%016llX exists=%d", bestBone, bestY, (unsigned long long)h, ex ? 1 : 0);
            logLine(nl);
            if (h != 0 && ex) {
                g_ptfxMode = 0;  // bone-attached on the wand: stays at the nozzle, no per-frame offset updates
                LogPtfxMethodResult(tag, "wand-bone-nozzle", h, ex, asset, effect);
                return h;
            }
        }
    }
    for (int i = 0; i < kStartVariantCount; ++i) {
        const StartVariant& v = kStartVariants[i];
        if (!nativeExists(v.id)) continue;
        uint64_t h = 0;
        GRAPHICS::USE_PARTICLE_FX_ASSET((int)asset);
        if (v.kind == 1) {
            if (!EntityUsable(ped)) continue;
            h = vh::invoke<uint64_t>(v.id, effect, sprayPos, aimRot, g_cfg.ptfxScale, FALSE, FALSE, FALSE, (Any)0, 0);
        } else if (v.kind == 2) {
            if (!EntityUsable(wand)) continue;
            h = vh::invoke<uint64_t>(v.id, effect, wand, off, rot, g_cfg.ptfxScale, FALSE, FALSE, FALSE, (Any)0, 0);
        } else {
            if (!EntityUsable(ped)) continue;
            const int boneIdx = PED::GET_PED_BONE_INDEX(ped, (int)g_wandBoneTag);
            h = vh::invoke<uint64_t>(v.id, effect, ped, boneIdx, off, rot, g_cfg.ptfxScale, FALSE, FALSE, FALSE, (Any)0, 0);
        }
        bool ex = false;
        if (h != 0) { WAIT(10); ex = vh::invoke<BOOL>(0x9E1770D5622A500Aull, h) != FALSE; }
        LogPtfxMethodResult(tag, v.method, h, ex, asset, effect);
        if (h != 0 && ex) {
            g_ptfxMode = (v.kind == 1) ? 3 : (v.kind == 2 ? 1 : 2);
            LogWandGeomDiag(ped, wand, sprayPos, aimRot);
            return h;
        }
    }
    return 0;
}

// Starts the looped water jet at the wand nozzle if it is not running (throttled to one attempt every 500 ms).
// In at-coord mode the running effect is moved to the nozzle tip and aimed like the camera every frame.
static void EnsureSprayPtfx(Entity ped, Entity wand, const char* tag) {
    if (!g_cfg.useOwnPtfx) return;  // default: the hold anim clip itself provides the game's water jet; no extra script PTFX
    if (g_ptfxHandle != 0 && vh::invoke<BOOL>(0x9E1770D5622A500Aull, g_ptfxHandle) != FALSE) {
        // The mission drives the power-washer effect with SET_PARTICLE_FX_LOOPED_EVOLUTION(handle, 0x9077A2AC, value, true)
        // every frame; with value 0 the loop exists but emits nothing visible, so keep it at 1.0 here.
        vh::invoke<void>(kSetPtfxLoopedEvolutionId, g_ptfxHandle, kPtfxEvolutionName, g_cfg.ptfxEvoValue, TRUE);
        if (g_ptfxMode == 3 && EntityUsable(ped)) {
            const Vector3 ppos = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
            const Vector3 sprayPos = ComputeWandTipWorld(ped, wand, ppos);
            const Vector3 aimRot = AimDirToPtfxRot(ComputeAimDirFrom(sprayPos));
            vh::invoke<void>(kSetPtfxLoopedOffsetsId, g_ptfxHandle, sprayPos, aimRot);
            // (no heading force here: the stance heading is applied only while standing still, walking stays free)
            LogWandGeomDiag(ped, wand, sprayPos, aimRot);
        }
        return;
    }
    g_ptfxHandle = 0;
    g_ptfxMode = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - g_lastPtfxTry < 500) return;
    g_lastPtfxTry = now;
    g_ptfxHandle = StartSprayOnWand(ped, wand, tag);
}

// On-screen label for the active PTFX during the 9 s after each F5 press.
static void DrawPtfxBanner() {
    if (g_ptfxBanner.empty()) return;
    const ULONGLONG now = GetTickCount64();
    if (now >= g_ptfxBannerUntil) { g_ptfxBanner.clear(); return; }
    const bool running = g_ptfxHandle != 0 && vh::invoke<BOOL>(0x9E1770D5622A500Aull, g_ptfxHandle) != FALSE;
    char b[320] = {};
    if (g_ptfxDebugIdx >= 0) {
        std::snprintf(b, sizeof(b), "PTFX %d/%d: %s / %s  [%s]", g_ptfxDebugIdx + 1, kPtfxDebugCount,
                      g_activePtfxAsset.c_str(), g_activePtfxEffect.c_str(), running ? "RUNNING" : "no handle");
    } else {
        std::snprintf(b, sizeof(b), "PTFX INI: %s / %s  [%s]", g_activePtfxAsset.c_str(), g_activePtfxEffect.c_str(),
                      running ? "RUNNING" : "no handle");
    }
    const float size = 0.022f;
    float w = MeasureTextW(b, size);
    if (!(w > 0.0f) || w > 1.15f) w = 0.62f;
    const float y = 0.028f;
    drawRect(0.5f - w * 0.5f - 0.012f, y - 0.006f, w + 0.024f, 0.046f, 0x0C1118E8u);
    drawText(b, 0.5f, y, size, 0xFFFFFFFFu, 1);
}

// ---- wand attachment + live tuning (right-hand bone) ----
static Vector3 WandRotRad() {
    Vector3 r;
    if (g_missionBoneFound) r = MakeVec(0.0f, 3.14159265f, 0.0f);
    else {
        const float d2r = 0.01745329252f;
        r = MakeVec(g_cfg.wandRotX * d2r, g_cfg.wandRotY * d2r, g_cfg.wandRotZ * d2r);
    }
    return r;
}

// Attaches the wand prop to the ped's right-hand bone (g_wandBoneIndex, SKEL_R_Hand). VI native signature:
// (entity, entity2, boneIndex, offset vec3, rot vec3, p5, p6=softRotation/softPinning, p7=collision, p8=fixedRotation,
//  p9=rotationOrder). We pass soft rotation = true, collision = false, fixed rotation = true, rotation order 2.
static bool ApplyWandAttach(Entity ped, Entity obj, int bone, uint32_t boneTag, const char* why) {
    if (!EntityUsable(ped) || !EntityUsable(obj) || bone <= 0) return false;
    const Vector3 off = MakeVec(g_cfg.wandOffX, g_cfg.wandOffY, g_cfg.wandOffZ);
    // GTA VI takes the rotation vector in radians: mission bone -> (0, pi, 0); hand-bone fallback -> INI degrees.
    const Vector3 rot = WandRotRad();
    // Flags (FALSE,FALSE,FALSE,TRUE,2) are the only combination observed to stay attached on this build; calling
    // SET_ENTITY_COLLISION / SET_ENTITY_HAS_GRAVITY after the attach made IS_ENTITY_ATTACHED false on the next frame.
    ENTITY::ATTACH_ENTITY_TO_ENTITY(obj, ped, bone, off, rot, FALSE, FALSE, FALSE, TRUE, 2);
    const bool attached = ENTITY::IS_ENTITY_ATTACHED(obj) != FALSE;
    if (!why || std::strcmp(why, "aim") != 0) {
        char l[480];
        std::snprintf(l, sizeof(l),
            "SelfCarWash: wand attach (%s) boneIndex=%d boneTag=0x%08X missionBone=%d off=(%.3f, %.3f, %.3f) rotDeg=(%.1f, %.1f, %.1f) rotRad=(%.4f, %.4f, %.4f) flags=(0,0,0,1,2) attached=%d",
            why ? why : "", bone, (unsigned)boneTag, g_missionBoneFound ? 1 : 0, off.x, off.y, off.z,
            g_cfg.wandRotX, g_cfg.wandRotY, g_cfg.wandRotZ, rot.x, rot.y, rot.z, attached ? 1 : 0);
        logLine(l);
    }
    return attached;
}

static void AttachWandRaw(Entity ped, int bone, const Vector3& off, const Vector3& rot) {
    ENTITY::ATTACH_ENTITY_TO_ENTITY(g_wandObj, ped, bone, off, rot, FALSE, FALSE, FALSE, TRUE, 2);
}

static void ReattachWand(Entity ped) {
    if (!EntityUsable(g_wandObj) || g_wandBoneIndex <= 0) return;
    if (g_lhCal) AttachWandRaw(ped, g_wandBoneIndex, g_lhOff, g_lhRot);
    else ApplyWandAttach(ped, g_wandObj, g_wandBoneIndex, g_wandBoneTag, "tune");
}

static void SaveWandTuning() {
    WriteIniFloat(L"WandOffsetX", g_cfg.wandOffX, 3);
    WriteIniFloat(L"WandOffsetY", g_cfg.wandOffY, 3);
    WriteIniFloat(L"WandOffsetZ", g_cfg.wandOffZ, 3);
    WriteIniFloat(L"WandRotX", g_cfg.wandRotX, 1);
    WriteIniFloat(L"WandRotY", g_cfg.wandRotY, 1);
    WriteIniFloat(L"WandRotZ", g_cfg.wandRotZ, 1);
    WriteIniFloat(L"PtfxOffsetX", g_cfg.ptfxOffX, 3);
    WriteIniFloat(L"PtfxOffsetY", g_cfg.ptfxOffY, 3);
    WriteIniFloat(L"PtfxOffsetZ", g_cfg.ptfxOffZ, 3);
    WriteIniFloat(L"PtfxRotX", g_cfg.ptfxRotX, 1);
    WriteIniFloat(L"PtfxRotY", g_cfg.ptfxRotY, 1);
    WriteIniFloat(L"PtfxRotZ", g_cfg.ptfxRotZ, 1);
    char l[620];
    std::snprintf(l, sizeof(l),
        "SelfCarWash: tuning SAVED to SelfCarWash.ini: WandOffset=(%.3f, %.3f, %.3f) WandRot=(%.1f, %.1f, %.1f) PtfxOffset=(%.3f, %.3f, %.3f) PtfxRot=(%.1f, %.1f, %.1f) (boneIndex=%d boneTag=0x%08X)",
        g_cfg.wandOffX, g_cfg.wandOffY, g_cfg.wandOffZ, g_cfg.wandRotX, g_cfg.wandRotY, g_cfg.wandRotZ,
        g_cfg.ptfxOffX, g_cfg.ptfxOffY, g_cfg.ptfxOffZ, g_cfg.ptfxRotX, g_cfg.ptfxRotY, g_cfg.ptfxRotZ,
        g_wandBoneIndex, (unsigned)g_wandBoneTag);
    logLine(l);
    showNotification("SelfCarWash: wand offset/rotation saved to INI");
}

// Numpad tuning while the wand is out: 4/6 offX -/+ | 8/2 offY +/- | 9/3 offZ -/+ | 1/7 rotX -/+ | 0/. rotY -/+ | -/+ rotZ -/+
// Normal steps 0.02 m and 5 deg; hold Shift for 0.005 m and 1 deg. Every change re-attaches the prop.
static void ProcessWandTuningKeys(Entity ped, bool focus) {
    if (!focus) return;
    const bool shift = KeyDown(VK_SHIFT);
    const bool ctrl = false;
    // Back to the 17:40 build's steps that the user was nearly happy with: 0.02 m / 5 deg normal, Shift = 0.005 m / 1 deg.
    const float so = shift ? 0.005f : 0.02f;
    const float sr = shift ? 1.0f : 5.0f;
    const bool alt = KeyDown(VK_MENU);  // plain Numpad = WATER effect live; Alt + Numpad = wand prop (locked/rarely needed)
    bool changed = false;
    char what[64] = {};
    auto adjOff = [&](float& v, float d, const char* nm, const char* sign) {
        v += d; if (v < -2.0f) v = -2.0f; if (v > 2.0f) v = 2.0f;
        changed = true; std::snprintf(what, sizeof(what), "offset %s %s", nm, sign);
    };
    auto adjRot = [&](float& v, float d, const char* nm, const char* sign) {
        v += d; if (v < -360.0f) v += 360.0f; if (v > 360.0f) v -= 360.0f;
        changed = true; std::snprintf(what, sizeof(what), "rotation %s %s", nm, sign);
    };
    float& ox = alt ? g_cfg.wandOffX : g_cfg.ptfxOffX;
    float& oy = alt ? g_cfg.wandOffY : g_cfg.ptfxOffY;
    float& oz = alt ? g_cfg.wandOffZ : g_cfg.ptfxOffZ;
    float& rx = alt ? g_cfg.wandRotX : g_cfg.ptfxRotX;
    float& ry = alt ? g_cfg.wandRotY : g_cfg.ptfxRotY;
    float& rz = alt ? g_cfg.wandRotZ : g_cfg.ptfxRotZ;
    if (KeyPressedOnce(VK_NUMPAD4)) adjOff(ox, -so, "X", "-");
    if (KeyPressedOnce(VK_NUMPAD6)) adjOff(ox, +so, "X", "+");
    if (KeyPressedOnce(VK_NUMPAD8)) adjOff(oy, +so, "Y", "+");
    if (KeyPressedOnce(VK_NUMPAD2)) adjOff(oy, -so, "Y", "-");
    if (KeyPressedOnce(VK_NUMPAD9)) adjOff(oz, -so, "Z", "-");
    if (KeyPressedOnce(VK_NUMPAD3)) adjOff(oz, +so, "Z", "+");
    if (KeyPressedOnce(VK_NUMPAD7)) adjRot(rx, +sr, "X", "+");
    if (KeyPressedOnce(VK_NUMPAD1)) adjRot(rx, -sr, "X", "-");
    if (KeyPressedOnce(VK_NUMPAD0)) adjRot(ry, -sr, "Y", "-");
    if (KeyPressedOnce(VK_DECIMAL)) adjRot(ry, +sr, "Y", "+");
    if (KeyPressedOnce(VK_SUBTRACT)) adjRot(rz, -sr, "Z", "-");
    if (KeyPressedOnce(VK_ADD)) adjRot(rz, +sr, "Z", "+");
    if (changed) {
        char l[460];
        if (!alt) {
            std::snprintf(l, sizeof(l),
                "SelfCarWash: WATER FX tune %s (step %.3f m / %.2f deg, shift=%d) -> PtfxOffset=(%.3f, %.3f, %.3f) PtfxRot=(%.2f, %.2f, %.2f) [live]",
                what, so, sr, shift ? 1 : 0, g_cfg.ptfxOffX, g_cfg.ptfxOffY, g_cfg.ptfxOffZ, g_cfg.ptfxRotX, g_cfg.ptfxRotY, g_cfg.ptfxRotZ);
            logLine(l);
            // Live while spraying: restart the loop with the new water offset/rotation immediately (no need to release RT).
            if (g_ptfxHandle != 0) {
                StopSprayPtfx();
                g_lastPtfxTry = 0;
            }
        } else {
            std::snprintf(l, sizeof(l),
                "SelfCarWash: wand tune %s (step %.3f m / %.2f deg, shift=%d) -> off=(%.3f, %.3f, %.3f) rot=(%.2f, %.2f, %.2f)",
                what, so, sr, shift ? 1 : 0, g_cfg.wandOffX, g_cfg.wandOffY, g_cfg.wandOffZ, g_cfg.wandRotX, g_cfg.wandRotY, g_cfg.wandRotZ);
            logLine(l);
            ReattachWand(ped);
        }
    }
    if (KeyPressedOnce(VK_RETURN)) SaveWandTuning();
}

// Experimental: the mission starts this anim scene while aiming (TASK_ENTER_ANIM_SCENE, hash and settings block copied
// from the mission trace). Played only while LT aim is held; stopped on release and put-away.
static const uint64_t kAimSceneHash = 0xF7663458A2DC4AFAull;
static bool g_sceneActive = false;
static ULONGLONG g_lastSceneLog = 0;

static void PlayAimScene(Entity ped, ULONGLONG now) {
    if (!EntityUsable(ped)) return;
    if (g_sceneActive) {
        if (now - g_lastSceneLog > 1000) {
            g_lastSceneLog = now;
            const BOOL playing = vh::invoke<BOOL>(0x44F20B4EC549384Full, kAimSceneHash, ped, 0x1F, 0, 0);
            char l[220];
            std::snprintf(l, sizeof(l), "SelfCarWash: aim scene hash=0x%016llX isPlaying=%d", (unsigned long long)kAimSceneHash, playing ? 1 : 0);
            logLine(l);
        }
        return;
    }
    alignas(16) uint32_t blk[24] = { 0xA2DC4AFAu, 0xF7663458u, 0x6B2907DEu, 0x1F1u, 0x2913C629u, 0x3FC00000u, 1u, 0u, 0x4E20u, 0xBF800000u, 0xBF800000u, 0xBF800000u };
    vh::invoke<void>(0xF9BD99BB3DCD64FDull, kAimSceneHash, ped, reinterpret_cast<Any>(blk));
    g_sceneActive = true;
    g_lastSceneLog = now;
    char l[220];
    std::snprintf(l, sizeof(l), "SelfCarWash: aim scene started hash=0x%016llX (TASK_ENTER_ANIM_SCENE, mission settings block)", (unsigned long long)kAimSceneHash);
    logLine(l);
}

static void StopAimScene(Entity ped) {
    if (!g_sceneActive) return;
    g_sceneActive = false;
    if (EntityUsable(ped)) TASK::CLEAR_PED_TASKS(ped, TRUE, FALSE);
    logLine("SelfCarWash: aim scene stopped (CLEAR_PED_TASKS)");
}

// Same weapon state the mission uses while washing: equip the washer's weapon hash 0x5595784F and hide its model
// (_HIDE_PED_WEAPONS), so only the wand shows and the game's own weapon aim pose drives the arms. Firing stays disabled.
static const uint32_t kMissionWasherWeapon = 0x5595784Fu;
static uint32_t g_prevWeaponHash = 0;

static void EquipMissionWeapon(Entity ped) {
    if (!EntityUsable(ped)) return;
    alignas(16) uint32_t cur = 0;
    if (WEAPON::GET_CURRENT_PED_WEAPON(ped, reinterpret_cast<Any>(&cur), 0, TRUE) != FALSE) g_prevWeaponHash = cur;
    WEAPON::SET_CURRENT_PED_WEAPON(ped, kMissionWasherWeapon, TRUE, 0, FALSE, FALSE, 4);
    WEAPON::_HIDE_PED_WEAPONS(ped, 2, TRUE);
    char l[220];
    std::snprintf(l, sizeof(l), "SelfCarWash: mission weapon 0x%08X equipped with weapon model hidden (previous weapon 0x%08X)", (unsigned)kMissionWasherWeapon, (unsigned)g_prevWeaponHash);
    logLine(l);
}

static void RestoreMissionWeapon(Entity ped) {
    if (!EntityUsable(ped)) return;
    WEAPON::_HIDE_PED_WEAPONS(ped, 2, FALSE);
    if (g_prevWeaponHash != 0) WEAPON::SET_CURRENT_PED_WEAPON(ped, g_prevWeaponHash, TRUE, 0, FALSE, FALSE, 4);
    char l[200];
    std::snprintf(l, sizeof(l), "SelfCarWash: mission weapon removed, previous weapon 0x%08X restored", (unsigned)g_prevWeaponHash);
    logLine(l);
    g_prevWeaponHash = 0;
}

static void PutAwayWand(const char* reason) {
    StopSprayPtfx();
    StopHoldAnim();
    g_holdAnimPreview = false;
    if (g_simAimingActive) {
        PLAYER::SET_PLAYER_SIMULATE_AIMING(PLAYER::GET_PLAYER_INDEX(), FALSE);
        g_simAimingActive = false;
        logLine("SelfCarWash: simulate aiming OFF (put away)");
    }
    PED::SET_PED_CAN_ARM_IK(PLAYER::PLAYER_PED_ID(), FALSE);
    StopAimScene(PLAYER::PLAYER_PED_ID());
    RestoreMissionWeapon(PLAYER::PLAYER_PED_ID());
    g_aimPitchOffset = 0.0f;
    PLAYER::DISABLE_PLAYER_FIRING(0, FALSE);
    g_aimActive = false;
    if (!g_holdingWand && !g_wandObj.valid() && !g_trunkOpen) return;
    g_holdingWand = false;
    DeleteWandObject();
    if (g_holdAnimDictHash != 0) {
        char dl[260];
        std::snprintf(dl, sizeof(dl), "SelfCarWash: cleanup: releasing anim dict %s(0x%08X)",
                      g_cfg.holdAnimDict.c_str(), (unsigned)g_holdAnimDictHash);
        logLine(dl);
        STREAMING::REMOVE_ANIM_DICT((int)g_holdAnimDictHash);
    }
    // Put the ground washer unit back too: remove it when the wand is put away and release its model.
    if (EntityUsable(g_trunkWasher)) {
        Object o = g_trunkWasher;
        g_trunkWasher = Object{};
        Any ptr = reinterpret_cast<Any>(&o);
        ENTITY::DELETE_ENTITY(ptr);
        if (g_trunkWasherModel != 0) { vh::invoke<void>(0xD742B065B5269106ull, g_trunkWasherModel); g_trunkWasherModel = 0; }
        logLine("SelfCarWash: ground washer unit removed (put back with the wand)");
    }
    // Put the ground washer unit back too: remove it when the wand is put away and release its model.
    if (EntityUsable(g_trunkWasher)) {
        Object o = g_trunkWasher;
        g_trunkWasher = Object{};
        Any ptr = reinterpret_cast<Any>(&o);
        ENTITY::DELETE_ENTITY(ptr);
        if (g_trunkWasherModel != 0) { vh::invoke<void>(0xD742B065B5269106ull, g_trunkWasherModel); g_trunkWasherModel = 0; }
        logLine("SelfCarWash: ground washer unit removed (put back with the wand)");
    }
    CloseTrunkIfOpen(reason ? reason : "put away");
    g_trunkVeh = Entity{};
    {
        char l[260];
        std::snprintf(l, sizeof(l), "SelfCarWash: pressure washer put away (%s), trunk closed", reason ? reason : "put away");
        logLine(l);
    }
    showNotification("SelfCarWash: Pressure Washer put away, trunk closed.");
    SetStatus("Pressure Washer put away - trunk closed", false);
}

// Opens the trunk (if available), spawns the wand prop and attaches it to the ped's hand.
static void GiveWandToPed(Entity ped, Entity trunkVeh) {
    if (!EntityUsable(ped)) return;
    if (!EntityUsable(trunkVeh)) {
        showNotification("SelfCarWash: no vehicle nearby for the trunk");
        return;
    }
    // Trunk = door index 5; only vehicles that have doors can open one.
    const int doors = VEHICLE::GET_NUMBER_OF_VEHICLE_DOORS(trunkVeh);
    if (doors >= 2) {
        VEHICLE::SET_VEHICLE_DOOR_OPEN(trunkVeh, 5, FALSE, TRUE);
        g_trunkOpen = true;
        g_trunkVeh = trunkVeh;
        char l[200];
        std::snprintf(l, sizeof(l), "SelfCarWash: trunk opened (door 5, vehicle doors=%d)", doors);
        logLine(l);
    } else {
        logLine("SelfCarWash: trunk not available on this vehicle (<2 doors); taking the washer without opening a trunk");
        SetStatus("This vehicle has no trunk door to open", false);
    }

    // Spawn wand prop: configured WandModel first, then built-in fallbacks if spawning fails.
    const Vector3 ppos = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
    uint64_t keys[5] = { g_cfg.wandKey, 0x50005B90BC678D81ull, 0x66641DA3C3684000ull, 0x2501B1999BBD7B41ull, 0x606ED57264FD767Cull };
    Object obj{};
    uint64_t usedKey = 0;
    for (int i = 0; i < 5; ++i) {
        if (i > 0 && keys[i] == g_cfg.wandKey) continue;
        const uint64_t fullKey = keys[i];
        const Hash mh32 = (Hash)(uint32_t)fullKey;
        // GTA VI model keys are 64-bit: call REQUEST_MODEL / HAS_MODEL_LOADED / IS_MODEL_VALID with the full 64-bit key.
        const bool modelValid = vh::invoke<BOOL>(0xF848F103C6D37271ull, fullKey) != FALSE;      // IS_MODEL_VALID
        const bool inCd = vh::invoke<BOOL>(0x8E930071290C4928ull, fullKey) != FALSE;            // IS_MODEL_IN_CDIMAGE
        vh::invoke<void>(0x9DB903CF05D701C5ull, fullKey, (BOOL)TRUE);                            // REQUEST_MODEL
        const ULONGLONG mt0 = GetTickCount64();
        while (GetTickCount64() - mt0 < 1500 && vh::invoke<BOOL>(0x622A2E49ED7C4747ull, fullKey) == FALSE) WAIT(10);
        const bool modelLoaded = vh::invoke<BOOL>(0x622A2E49ED7C4747ull, fullKey) != FALSE;     // HAS_MODEL_LOADED
        Object tmp{};
        const bool spawned = spawnObject(fullKey, ppos, &tmp) != FALSE && tmp.valid() && ENTITY::DOES_ENTITY_EXIST(tmp) != FALSE;
        char sl[540];
        std::snprintf(sl, sizeof(sl),
            "SelfCarWash: spawn wand model=%s (0x%016llX hash32=0x%08X) valid=%d inCdimage=%d modelLoaded=%d spawned=%d entity=(0x%016llX,0x%016llX) waited=%llums",
            WandModelName(fullKey), (unsigned long long)fullKey, (unsigned)mh32, modelValid ? 1 : 0, inCd ? 1 : 0,
            modelLoaded ? 1 : 0, spawned ? 1 : 0, (unsigned long long)tmp.a, (unsigned long long)tmp.b,
            (unsigned long long)(GetTickCount64() - mt0));
        logLine(sl);
        if (spawned) {
            obj = tmp;
            usedKey = keys[i];
            g_wandModelUsed = ModelKey(obj);
            if (g_wandModelUsed == 0) g_wandModelUsed = fullKey;
            // Prop setup exactly like the mission's call order: collision off BEFORE the attach, nothing else (no freeze,
            // no gravity call, no dynamic toggle - those made the prop fall off the hand on the next frame).
            ENTITY::SET_ENTITY_COLLISION(obj, FALSE, FALSE, FALSE);
            char pl[320];
            std::snprintf(pl, sizeof(pl),
                "SelfCarWash: wand prop setup: collisionDisabled=%d (set before attach; no freeze/gravity calls) model=%s (0x%016llX) entity=(0x%016llX,0x%016llX)",
                ENTITY::GET_ENTITY_COLLISION_DISABLED(obj) != FALSE ? 1 : 0, WandModelName(usedKey),
                (unsigned long long)g_wandModelUsed, (unsigned long long)obj.a, (unsigned long long)obj.b);
            logLine(pl);
            break;
        }
        vh::invoke<void>(0xD742B065B5269106ull, fullKey);  // SET_MODEL_AS_NO_LONGER_NEEDED
    }
    if (!obj.valid()) {
        logLine("SelfCarWash: ERROR could not spawn any pressure washer wand prop; putting washer away");
        showNotification("SelfCarWash: could not create the pressure washer prop");
        SetStatus("Could not create the pressure washer prop", true);
        CloseTrunkIfOpen("wand spawn failed");
        g_trunkVeh = Entity{};
        return;
    }

    // GTA VI skeleton bones are 32-bit joaat tags (NOT GTA V 16-bit ids): SKEL_R_Hand = 0xB35ABA83.
    // Try the configured tag first, then the other hand / forearm tags, until the game returns a valid index.
    // The mission obtains its wand bone with GET_ENTITY_BONE_INDEX_BY_NAME(ped, 0xF9DC9E49) -> index 13, and attaches
    // both the prop and the water effect to that bone. Try that exact lookup first; fall back to the hand tags.
    int bone = 0;
    uint32_t usedBoneTag = 0;
    {
        const uint32_t kMissionBoneHash = 0xF9DC9E49u;
        int idx = ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME(ped, (int)kMissionBoneHash);
        char bl[300];
        std::snprintf(bl, sizeof(bl), "SelfCarWash: wand bone candidate mission nameHash=0x%08X -> index=%d (GET_ENTITY_BONE_INDEX_BY_NAME)", (unsigned)kMissionBoneHash, idx);
        logLine(bl);
        int idx2 = PED::GET_PED_BONE_INDEX(ped, (int)kMissionBoneHash);
        std::snprintf(bl, sizeof(bl), "SelfCarWash: wand bone candidate mission hash=0x%08X -> index=%d (GET_PED_BONE_INDEX)", (unsigned)kMissionBoneHash, idx2);
        logLine(bl);
        if (idx > 0) { bone = idx; usedBoneTag = kMissionBoneHash; g_missionBoneFound = true; }
        else if (idx2 > 0) { bone = idx2; usedBoneTag = kMissionBoneHash; g_missionBoneFound = true; }
    }
    if (bone <= 0) {
        const uint32_t boneCandidates[5] = { g_cfg.wandBone, 0xB35ABA83u, 0xA49BBD43u, 0xB409B89Du, 0x052EA8FAu };
        for (int i = 0; i < 5; ++i) {
            if (i > 0 && boneCandidates[i] == g_cfg.wandBone) continue;
            const int idx = PED::GET_PED_BONE_INDEX(ped, (int)boneCandidates[i]);
            char bl[200];
            std::snprintf(bl, sizeof(bl), "SelfCarWash: wand bone candidate tag=0x%08X -> index=%d", (unsigned)boneCandidates[i], idx);
            logLine(bl);
            if (idx > 0) { bone = idx; usedBoneTag = boneCandidates[i]; g_missionBoneFound = false; break; }
        }
    }
    if (bone <= 0) {
        logLine("SelfCarWash: ERROR no valid hand bone index (all bone tags returned 0); deleting wand prop instead of attaching at root");
        Object o = obj;
        Any ptr = reinterpret_cast<Any>(&o);
        ENTITY::DELETE_ENTITY(ptr);
        showNotification("SelfCarWash: could not find the hand bone for the pressure washer");
        SetStatus("Could not attach the pressure washer to the hand", true);
        CloseTrunkIfOpen("hand bone missing");
        g_trunkVeh = Entity{};
        return;
    }
    g_wandBoneTag = usedBoneTag;
    g_wandBoneIndex = bone;
    {
        char bl2[240];
        std::snprintf(bl2, sizeof(bl2), "SelfCarWash: wand right-hand bone = index %d (tag 0x%08X, SKEL_R_Hand)", bone, (unsigned)usedBoneTag);
        logLine(bl2);
    }
    g_wandObj = obj;  // set before ApplyWandAttach so helpers see it
    const bool attachOk = ApplyWandAttach(ped, obj, bone, usedBoneTag, "equip");
    if (!attachOk) {
        char l[280];
        std::snprintf(l, sizeof(l), "SelfCarWash: ERROR failed to attach wand prop 0x%016llX to bone %d (tag 0x%08X); aborting", (unsigned long long)usedKey, bone, (unsigned)usedBoneTag);
        logLine(l);
        g_wandObj = Object{};
        Object o = obj;
        Any ptr = reinterpret_cast<Any>(&o);
        ENTITY::DELETE_ENTITY(ptr);
        if (g_wandModelUsed != 0) { vh::invoke<void>(0xD742B065B5269106ull, g_wandModelUsed); g_wandModelUsed = 0; }
        showNotification("SelfCarWash: could not attach the pressure washer to your hand");
        SetStatus("Could not attach the pressure washer", true);
        CloseTrunkIfOpen("attach failed");
        g_trunkVeh = Entity{};
        return;
    }

    ResetWandGeometry();
    ResetWandAimPitchState();
    g_holdingWand = true;
    g_trunkVeh = trunkVeh;
    PED::SET_PED_CAN_ARM_IK(ped, TRUE);
    EquipMissionWeapon(ped);
    g_aimPitchOffset = 0.0f;
    {
        // Start from the car's CURRENT dirt level (was forced to 100%, which made a clean car snap dirty on the
        // first spray). GET_VEHICLE_DIRT_LEVEL is 0 clean .. 1 dirty; the tracked percent follows it.
        const float curDirt = ReadVehicleDirtLevel(trunkVeh);
        g_dirtLevel = curDirt * 100.0f;
        const float initClean = (100.0f - g_dirtLevel) * 0.25f;   // split the car's current cleanliness over 4 sections
        for (int q = 0; q < 4; ++q) g_quadClean[q] = initClean;
        g_sprayQuad = -1;
        g_loggedSprayQuad = -1;
        g_startDirtLevel = curDirt;
        g_startMud = vh::invoke<float>(0x0A701377E82B5CF3ull, trunkVeh);            // VEHICLE::_GET_MUD_LEVEL
        if (!std::isfinite(g_startMud) || g_startMud < 0.0f) g_startMud = 0.0f;
        if (g_startMud > 1.0f) g_startMud = 1.0f;
        g_startInteriorDirt = vh::invoke<float>(0x5F025CB9FDEB6D7Dull, trunkVeh);   // VEHICLE::_GET_INTERIOR_DIRT_LEVEL
        if (!std::isfinite(g_startInteriorDirt) || g_startInteriorDirt < 0.0f) g_startInteriorDirt = 0.0f;
        if (g_startInteriorDirt > 1.0f) g_startInteriorDirt = 1.0f;
        g_finalCleanDone = false;
        g_lastResetSection = 0;
        g_spotlessAnnounced = g_dirtLevel <= 0.05f;
        g_sprayLogged = false;
        char l[420];
        std::snprintf(l, sizeof(l),
            "SelfCarWash: wand equipped prop=%s (0x%016llX) bone=%d boneTag=0x%08X trunkVeh=0x%016llX trunkOpen=%d; ready to wash (currentDirt=%.3f -> %.0f%%)",
            WandModelName(usedKey), (unsigned long long)usedKey, bone, (unsigned)usedBoneTag, (unsigned long long)trunkVeh.a, g_trunkOpen ? 1 : 0,
            curDirt, g_dirtLevel);
        logLine(l);
    }
    showNotification("SelfCarWash: Pressure Washer ready - hold LT / RMB to aim, RT / Left Click to spray. Y / Triangle puts it away.");
    SetStatus("Hold LT / RMB: Aim     RT / LMB: Spray     Y / Triangle: Put away", false);
}

// ---- two-step trunk flow: (1) hold A -> washer machine prop (prop_am_pressurewasher_electric_01a) comes out behind the trunk, (2) hold A -> pick it up ----

static void SpawnTrunkWasher(Entity ped, Entity veh) {
    if (!EntityUsable(ped) || !EntityUsable(veh)) return;
    if (g_cfg.requireOwnedVehicle && !IsRegisteredOwnedVehicle(veh)) {
        char dl[260];
        std::snprintf(dl, sizeof(dl), "SelfCarWash: washer take-out denied: vehicle 0x%016llX is not a registered / owned car (IS_VEHICLE_STOLEN=1)",
                      (unsigned long long)veh.a);
        logLine(dl);
        showNotification("SelfCarWash: only your own registered vehicles can hold the pressure washer.");
        SetStatus("Only your own registered vehicle can store the pressure washer", true);
        return;
    }
    if (EntityUsable(g_trunkWasher)) return;   // already out
    // open the trunk (door 5) if the vehicle has doors
    const int doors = VEHICLE::GET_NUMBER_OF_VEHICLE_DOORS(veh);
    if (doors >= 2) {
        VEHICLE::SET_VEHICLE_DOOR_OPEN(veh, 5, FALSE, TRUE);
        g_trunkOpen = true;
        g_trunkVeh = veh;
        logLine("SelfCarWash: trunk opened (door 5) for the washer unit");
    }
    const uint64_t key = kTrunkWasherModelKey;
    vh::invoke<void>(0x9DB903CF05D701C5ull, key, (BOOL)TRUE);  // REQUEST_MODEL
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 1500 && vh::invoke<BOOL>(0x622A2E49ED7C4747ull, key) == FALSE) WAIT(10);
    // place it just behind the trunk: vehicle position - forward * 2.4 m, a bit above the ground
    const Vector3 vpos = ENTITY::GET_ENTITY_COORDS(veh, TRUE);
    Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(veh);
    if (!FiniteVec(fwd) || (fwd.x == 0.0f && fwd.y == 0.0f && fwd.z == 0.0f)) fwd = MakeVec(0.0f, 1.0f, 0.0f);
    // Ground height under the spot behind the car (raycast native), so the unit sits on the ground for any car size
    // instead of floating for taller vehicles. Fallback: vehicle z - 0.45.
    const float tx = vpos.x - fwd.x * 3.4f, ty = vpos.y - fwd.y * 3.4f;
    float groundZ = vpos.z - 0.45f;
    {
        float gz = 0.0f; Vector3 gn = MakeVec(0.0f, 0.0f, 0.0f);
        if (vh::invoke<BOOL>(0x9CE61954D5D63565ull, MakeVec(tx, ty, vpos.z + 2.0f), (Any)&gz, (Any)&gn) != FALSE && std::isfinite(gz) && std::fabs(gz - vpos.z) < 5.0f)
            groundZ = gz + 0.02f;
    }
    const Vector3 pos = MakeVec(tx, ty, groundZ);   // well behind the rear bumper, on the actual ground
    Object obj{};
    const bool spawned = spawnObject(key, pos, &obj) != FALSE && obj.valid() && ENTITY::DOES_ENTITY_EXIST(obj) != FALSE;
    char l[360];
    std::snprintf(l, sizeof(l), "SelfCarWash: trunk washer spawn model=prop_am_pressurewasher_electric_01a (0x%016llX) spawned=%d pos=(%.2f, %.2f, %.2f)",
                  (unsigned long long)key, spawned ? 1 : 0, pos.x, pos.y, pos.z);
    logLine(l);
    if (!spawned) {
        showNotification("SelfCarWash: could not take the pressure washer out of the trunk");
        return;
    }
    ENTITY::SET_ENTITY_HEADING(obj, ENTITY::GET_ENTITY_HEADING(veh));
    ENTITY::SET_ENTITY_COLLISION(obj, TRUE, TRUE, TRUE);
    ENTITY::SET_ENTITY_DYNAMIC(obj, TRUE);
    ENTITY::SET_ENTITY_HAS_GRAVITY(obj, TRUE);
    g_trunkWasher = obj;
    g_trunkWasherModel = key;
    CloseTrunkIfOpen("washer unit taken out");
    showNotification("SelfCarWash: Pressure Washer taken out - hold A again to pick it up");
    SetStatus("Hold A near the washer to pick it up", false);
}

// Pickup-from-machine animation: while taking the sprayer from the electric machine, play the boat-minigame
// `player_pickup_front_jason` on the player and the matching `player_pickup_front_washer` on the ground machine,
// then give the held wand when the clip is done.
static bool g_pickupWalkActive = false;      // walking to the machine before the pickup animation
static ULONGLONG g_pickupWalkStart = 0;
static bool g_pickupAnimActive = false;
static ULONGLONG g_pickupAnimStart = 0;
static const char* kPickupPedClip = "player_pickup_front_jason";
static const char* kPickupWasherClip = "player_pickup_front_washer";

static bool StartPickupAnim(Entity ped) {
    if (!EntityUsable(ped)) return false;
    const Hash d = Joaat(kBoatDict);
    STREAMING::REQUEST_ANIM_DICT((int)d);
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 2000 && STREAMING::HAS_ANIM_DICT_LOADED((int)d) == FALSE) WAIT(25);
    if (STREAMING::HAS_ANIM_DICT_LOADED((int)d) == FALSE) {
        logLine("SelfCarWash: pickup anim dict not loaded, giving wand directly");
        return false;
    }
    auto makeBlock = [&](uint32_t clipHash, uint8_t* blk) {
        std::memset(blk, 0, 0x100);
        auto put = [&](int at, const void* v, size_t n) { std::memcpy(blk + 8 + at, v, n); };
        const uint32_t ids[2] = { (uint32_t)d, clipHash };
        const float one = 1.0f, blend = 0.125f, minusOne = -1.0f;
        const int32_t forever = -1;
        const uint64_t flags[3] = { 1ull, 1ull, 0x8000ull };
        put(0, ids, sizeof(ids));
        put(12, &one, 4); put(16, &one, 4);
        put(24, &blend, 4); put(28, &blend, 4);
        put(32, &forever, 4);
        put(48, flags, sizeof(flags));
        put(72, &minusOne, 4);
    };
    alignas(16) uint8_t blk[0x100];
    const uint32_t cPed = (uint32_t)Joaat(kPickupPedClip);
    makeBlock(cPed, blk);
    TASK::CLEAR_PED_TASKS(ped, TRUE, FALSE);
    TASK::PLAY_ENTITY_SCRIPTED_ANIM(ped, reinterpret_cast<Any>(blk));
    if (EntityUsable(g_trunkWasher)) {
        alignas(16) uint8_t blkW[0x100];
        makeBlock((uint32_t)Joaat(kPickupWasherClip), blkW);
        TASK::PLAY_ENTITY_SCRIPTED_ANIM(g_trunkWasher, reinterpret_cast<Any>(blkW));
    }
    g_pickupAnimActive = true;
    g_pickupAnimStart = GetTickCount64();
    char l[360];
    std::snprintf(l, sizeof(l), "SelfCarWash: pickup anim START pedClip=%s(0x%08X) washerClip=%s(0x%08X) dict=%s",
                  kPickupPedClip, (unsigned)cPed, kPickupWasherClip, (unsigned)Joaat(kPickupWasherClip), kBoatDict);
    logLine(l);
    return true;
}

// Step 2: swap the ground electric machine (which has the sprayer) for prop_am_ped_pressurewasher_anim_01a (same
// machine without the sprayer) at the exact grab moment, same position/heading, so it looks seamless.
static const uint64_t kGroundMachineNoGunKey = 0x606ED57264FD767Cull;   // prop_am_ped_pressurewasher_anim_01a

static void SwapGroundMachineNoGun() {
    if (!EntityUsable(g_trunkWasher)) return;
    const uint64_t newKey = kGroundMachineNoGunKey;
    const uint64_t oldKey = g_trunkWasherModel ? g_trunkWasherModel : kTrunkWasherModelKey;
    const Vector3 pos = ENTITY::GET_ENTITY_COORDS(g_trunkWasher, TRUE);
    const float hdg = ENTITY::GET_ENTITY_HEADING(g_trunkWasher);
    vh::invoke<void>(0x9DB903CF05D701C5ull, newKey, (BOOL)TRUE);   // REQUEST_MODEL
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 1500 && vh::invoke<BOOL>(0x622A2E49ED7C4747ull, newKey) == FALSE) WAIT(10);
    Object nw{};
    const bool spawned = spawnObject(newKey, pos, &nw) != FALSE && nw.valid() && ENTITY::DOES_ENTITY_EXIST(nw) != FALSE;
    if (spawned) {
        ENTITY::SET_ENTITY_HEADING(nw, hdg);
        ENTITY::SET_ENTITY_COLLISION(nw, TRUE, TRUE, TRUE);
        ENTITY::SET_ENTITY_DYNAMIC(nw, TRUE);
        ENTITY::SET_ENTITY_HAS_GRAVITY(nw, TRUE);
        Object old = g_trunkWasher;
        g_trunkWasher = nw;
        g_trunkWasherModel = newKey;
        Any ptr = reinterpret_cast<Any>(&old);
        ENTITY::DELETE_ENTITY(ptr);
        if (oldKey != 0 && oldKey != newKey) vh::invoke<void>(0xD742B065B5269106ull, oldKey);
        logLine("SelfCarWash: ground machine swapped to prop_am_ped_pressurewasher_anim_01a (without sprayer) at grab moment");
    } else {
        vh::invoke<void>(0xD742B065B5269106ull, newKey);
        logLine("SelfCarWash: ground machine swap FAILED (could not spawn prop_am_ped_pressurewasher_anim_01a), keeping electric machine");
    }
}

static void PickupTrunkWasher(Entity ped) {
    if (!EntityUsable(ped) || !EntityUsable(g_trunkWasher)) return;
    // Step 1: walk to the machine first. Target = 0.9 m from the machine on the player's side, on the ground.
    const Vector3 mp = ENTITY::GET_ENTITY_COORDS(g_trunkWasher, TRUE);
    const Vector3 pp = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
    float dx = pp.x - mp.x, dy = pp.y - mp.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len > 0.01f) { dx /= len; dy /= len; } else { dx = 1.0f; dy = 0.0f; }
    const Vector3 target = MakeVec(mp.x + dx * 0.9f, mp.y + dy * 0.9f, mp.z);
    TASK::TASK_GO_TO_COORD_ANY_MEANS(ped, target, 1.0f, Entity{}, FALSE, 0, 0.0f);
    g_pickupWalkActive = true;
    g_pickupWalkStart = GetTickCount64();
    char l[300];
    std::snprintf(l, sizeof(l), "SelfCarWash: pickup walk to machine target=(%.2f, %.2f, %.2f) dist=%.2f m", target.x, target.y, target.z, len);
    logLine(l);
}

// Carry & place the whole ground machine in front of the character (keyboard G / controller D-pad Down).
static void CarryStartMachine(Entity ped) {
    if (!EntityUsable(ped) || !EntityUsable(g_trunkWasher)) return;
    ENTITY::SET_ENTITY_COLLISION(g_trunkWasher, FALSE, FALSE, FALSE);
    ENTITY::SET_ENTITY_DYNAMIC(g_trunkWasher, FALSE);
    ENTITY::SET_ENTITY_HAS_GRAVITY(g_trunkWasher, FALSE);
    // attach to the ped root: in front of him (y +0.55), a bit above the ground (z +0.35)
    const Vector3 off = MakeVec(0.0f, 0.55f, 0.35f);
    const Vector3 rot = MakeVec(0.0f, 0.0f, 0.0f);
    ENTITY::ATTACH_ENTITY_TO_ENTITY(g_trunkWasher, ped, 0, off, rot, FALSE, FALSE, FALSE, TRUE, 0);
    g_carryMachineActive = true;
    logLine("SelfCarWash: machine picked up to move (attached in front of the ped) - press G / D-pad Down again to place");
    showNotification("SelfCarWash: Carrying the machine - press G / D-pad Down to place it");
    SetStatus("Carrying machine: G / D-pad Down = place", false);
}

static void PlaceCarriedMachine(Entity ped) {
    if (!EntityUsable(ped) || !EntityUsable(g_trunkWasher)) { g_carryMachineActive = false; return; }
    const Vector3 pp = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
    const Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(ped);
    Vector3 f = FiniteVec(fwd) ? fwd : MakeVec(0.0f, 1.0f, 0.0f);
    const float fl = std::sqrt(f.x * f.x + f.y * f.y);
    if (fl > 0.001f) { f.x /= fl; f.y /= fl; f.z = 0.0f; } else { f = MakeVec(0.0f, 1.0f, 0.0f); }
    const float tx = pp.x + f.x * 0.9f, ty = pp.y + f.y * 0.9f;
    float groundZ = pp.z - 0.45f;
    {
        float gz = 0.0f; Vector3 gn = MakeVec(0.0f, 0.0f, 0.0f);
        if (vh::invoke<BOOL>(0x9CE61954D5D63565ull, MakeVec(tx, ty, pp.z + 2.0f), (Any)&gz, (Any)&gn) != FALSE && std::isfinite(gz) && std::fabs(gz - pp.z) < 5.0f)
            groundZ = gz + 0.02f;
    }
    ENTITY::DETACH_ENTITY(g_trunkWasher, TRUE, TRUE);
    ENTITY::SET_ENTITY_COORDS(g_trunkWasher, MakeVec(tx, ty, groundZ), FALSE, FALSE, FALSE, TRUE, 0.0f);
    ENTITY::SET_ENTITY_HEADING(g_trunkWasher, ENTITY::GET_ENTITY_HEADING(ped));
    ENTITY::SET_ENTITY_COLLISION(g_trunkWasher, TRUE, TRUE, TRUE);
    ENTITY::SET_ENTITY_DYNAMIC(g_trunkWasher, TRUE);
    ENTITY::SET_ENTITY_HAS_GRAVITY(g_trunkWasher, TRUE);
    g_carryMachineActive = false;
    char l[240];
    std::snprintf(l, sizeof(l), "SelfCarWash: machine placed at (%.2f, %.2f, %.2f)", tx, ty, groundZ);
    logLine(l);
    showNotification("SelfCarWash: Machine placed");
    SetStatus("Machine placed - hold A near it to take the pressure washer", false);
}

// Simple screen-space cable/hose between the ground machine and the held wand (overlay line with a little sag).
static void DrawCableOverlay(Entity machine, Entity wand) {
    if (!EntityUsable(machine) || !EntityUsable(wand)) return;
    const Vector3 a = ENTITY::GET_ENTITY_COORDS(machine, TRUE);
    const Vector3 b = ENTITY::GET_ENTITY_COORDS(wand, TRUE);
    const Vector3 p0 = MakeVec(a.x, a.y, a.z + 0.55f);   // top of the machine where the hose comes out
    const Vector3 p1 = MakeVec(b.x, b.y, b.z);
    float prevX = 0.0f, prevY = 0.0f;
    bool havePrev = false;
    const int N = 14;
    for (int i = 0; i <= N; ++i) {
        const float t = (float)i / (float)N;
        float x = p0.x + (p1.x - p0.x) * t;
        float y = p0.y + (p1.y - p0.y) * t;
        float z = p0.z + (p1.z - p0.z) * t - 0.35f * std::sin(3.14159265f * t) * (1.0f - 0.4f * t);
        float sx = 0.0f, sy = 0.0f;
        if (vh::invoke<BOOL>(0x3374F13934AF2850ull, MakeVec(x, y, z), (Any)&sx, (Any)&sy) == FALSE) { havePrev = false; continue; }
        if (!(sx >= -0.1f && sx <= 1.1f && sy >= -0.1f && sy <= 1.1f)) { havePrev = false; continue; }
        if (havePrev) drawLine(prevX, prevY, sx, sy, 0.0045f, 0x0E1216FFu);
        prevX = sx; prevY = sy; havePrev = true;
    }
}

// ---------------------------------------------------------------- HUD drawing

// GTA VI-style interaction prompt: bottom-right dark pill, circular "A" badge with a clockwise white radial progress
// ring, label text. Uses ViceHook drawPoly/drawRect/drawText/drawLine (no ImGui in this plugin).
static ULONGLONG g_promptPulseUntil = 0;
static const float kPromptAspect = 16.0f / 9.0f;   // width/height of the window (for circular shapes in x/y units)

static void DrawFilledCircle(float cx, float cy, float rY, uint32_t col) {
    const float rX = rY / kPromptAspect;
    float pts[64 * 2];
    const int n = 32;
    for (int i = 0; i < n; ++i) {
        const float a = 6.2831853f * (float)i / (float)n;
        pts[i * 2] = cx + std::cos(a) * rX;
        pts[i * 2 + 1] = cy + std::sin(a) * rY;
    }
    drawPoly(pts, n, col);
}

static void DrawRingArc(float cx, float cy, float rY, float t0, float t1, float thicknessY, uint32_t col) {
    const float rX = rY / kPromptAspect;
    const float step = 6.2831853f / 48.0f;
    float px = cx + std::cos(t0) * rX, py = cy + std::sin(t0) * rY;
    for (float a = t0 + step; a <= t1 + 0.0001f; a += step) {
        const float x = cx + std::cos(a) * rX, y = cy + std::sin(a) * rY;
        drawLine(px, py, x, y, thicknessY, col);
        px = x; py = y;
    }
    const float x = cx + std::cos(t1) * rX, y = cy + std::sin(t1) * rY;
    drawLine(px, py, x, y, thicknessY, col);
}

// Outlined text like the game's native prompt style: black outline (8-direction offset copies) + white glyphs,
// bold condensed Bahnschrift (ViceHook font 2). size/align as drawText.
static void DrawOutlinedText(const char* txt, float x, float y, float size, uint32_t fill, int align, int font) {
    const float ox = 0.0014f, oy = 0.0022f;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (dx || dy) drawTextFont(txt, x + dx * ox, y + dy * oy, size, 0x000000F0u, align, font);
    drawTextFont(txt, x, y, size, fill, align, font);
}

// GTA VI native-style hold prompt, small at the right bottom: white circular badge with black outline + black
// key glyph (E on keyboard / A on controller), bold condensed white ALL-CAPS label with a black outline, no pill
// background. Hold progress draws as a white arc on the badge's black outline ring (clockwise from the top).
static void DrawVIHoldPrompt(const char* label, float progress, bool pulse, char badge = 'A') {
    if (progress < 0.0f) progress = 0.0f;
    if (progress > 1.0f) progress = 1.0f;
    const float cy = 0.935f;                         // small, right bottom
    const float rightX = 0.985f;
    const float textSize = 0.021f;
    char up[160] = {};
    size_t n = 0;
    for (; label && label[n] && n + 1 < sizeof(up); ++n) up[n] = (char)toupper((unsigned char)label[n]);
    up[n] = 0;
    float textW = MeasureTextW(up, textSize) * (textSize > 0.0f ? 1.0f : 1.0f);
    if (!(textW > 0.0f)) textW = 0.16f;
    if (textW > 0.55f) textW = 0.55f;
    const float badgeR = 0.019f * (pulse ? 1.12f : 1.0f);
    const float badgeRX = badgeR / kPromptAspect;
    const float gap = 0.011f;
    const float totalW = badgeRX * 2.0f + gap + textW;
    const float x0 = rightX - totalW;
    const float bx = x0 + badgeRX;

    // badge: black outline disc, white disc, black key letter
    DrawFilledCircle(bx, cy, badgeR + 0.0030f, 0x000000FFu);
    DrawFilledCircle(bx, cy, badgeR, 0xFFFFFFFFu);
    // progress arc on the outline ring (white, clockwise from the top)
    if (progress > 0.001f) DrawRingArc(bx, cy, badgeR + 0.0030f, -1.5707963f, -1.5707963f + 6.2831853f * progress, 0.0038f, 0xFFFFFFFFu);
    const char badgeTxt[2] = { badge, 0 };
    drawTextFont(badgeTxt, bx, cy - badgeR * 0.72f, badgeR * 1.65f, 0x000000FFu, 1, 2);

    // label: white outlined bold condensed caps, vertically centered on the badge
    DrawOutlinedText(up, x0 + badgeRX * 2.0f + gap, cy - textSize * 0.62f, textSize, 0xFFFFFFFFu, 0, 2);
}

static void DrawPrompt(const char* text, float progress, const char* sub) {
    const float size = 0.026f;
    float w = MeasureTextW(text, size);
    if (!(w > 0.0f) || w > 0.98f) w = 0.44f;
    const float padX = 0.020f;
    const float boxW = w + padX * 2.0f;
    const float x = 0.5f - boxW * 0.5f;
    const float y = 0.845f;
    drawRect(x, y, boxW, 0.064f, 0x0C1118E0u);
    drawRect(x, y, 0.004f, 0.064f, 0x4DB8FFF0u);
    drawText(text, 0.5f, y + 0.014f, size, 0xFFFFFFFFu, 1);
    if (progress > 0.0f) {
        if (progress > 1.0f) progress = 1.0f;
        drawRect(x + 0.010f, y + 0.050f, (boxW - 0.020f) * progress, 0.006f, 0x4DB8FFF0u);
    }
    if (sub && *sub) drawText(sub, 0.5f, y - 0.026f, 0.018f, 0xD8E2EEFFu, 1);
}

static void DrawStatus() {
    // Green instructional status lines removed (they told the player which buttons to press while holding).
    // Only error statuses (red) are still shown.
    if (g_status.empty() || !g_statusErr || GetTickCount64() >= g_statusUntil) return;
    const float size = 0.022f;
    float w = MeasureTextW(g_status.c_str(), size);
    if (!(w > 0.0f) || w > 0.95f) w = 0.55f;
    const uint32_t col = g_statusErr ? 0xFF8A7AFFu : 0x7CE08CFFu;
    drawText(g_status.c_str(), 0.5f, 0.800f, size, col, 1);
}

static void DrawCleanlinessHud(float cleanliness, bool spraying, bool spotless) {
    // Modern top-right glass card: title, status pill, big percentage, segmented progress bar with bright tip.
    const float x = 0.700f, y = 0.032f, w = 0.275f, h = 0.118f;
    const uint32_t accent = spotless ? 0x6EE7A0FFu : (spraying ? 0x4DB8FFFFu : 0x7C8FA6FFu);
    drawRect(x, y, w, h, 0x0B0F15D9u);                                  // glass body
    drawRect(x + 0.010f, y, w - 0.020f, 0.003f, 0x141B25D9u);          // top highlight
    drawRect(x, y, 0.004f, h, accent);                                  // accent edge
    drawRect(x + 0.004f, y + 0.010f, 0.0008f, h - 0.020f, 0xFFFFFF18u); // subtle inner line
    drawText("VEHICLE CLEANLINESS", x + 0.016f, y + 0.012f, 0.013f, 0x9FB3C8FFu, 0);
    const char* st = spotless ? "SPOTLESS" : (spraying ? "SPRAYING" : "READY");
    const uint32_t stc = spotless ? 0x6EE7A0FFu : (spraying ? 0x4DB8FFFFu : 0xB8C4D4FFu);
    const float pillW = 0.062f, pillH = 0.022f;
    const float px = x + w - 0.014f - pillW, py = y + 0.010f;
    drawRect(px, py, pillW, pillH, 0xFFFFFF12u);
    drawText(st, px + pillW * 0.5f, py + 0.003f, 0.013f, stc, 1);
    char t[32] = {};
    std::snprintf(t, sizeof(t), "%.0f%%", cleanliness);
    drawText(t, x + 0.016f, y + 0.036f, 0.046f, 0xFFFFFFFFu, 0);
    char sub[72] = {};
    if (spotless) std::snprintf(sub, sizeof(sub), "Your vehicle is spotless");
    else if (spraying && g_sprayQuad >= 0) {
        static const char* kSec[4] = { "front-left", "front-right", "rear-left", "rear-right" };
        std::snprintf(sub, sizeof(sub), "Washing %s  (%d%%)", kSec[g_sprayQuad], (int)(g_quadClean[g_sprayQuad] * 4.0f));
    } else std::snprintf(sub, sizeof(sub), "Hold LT + RT to wash each section");
    drawText(sub, x + 0.016f, y + 0.090f, 0.014f, 0x8FA3B8FFu, 0);
    // 2x2 section grid (front-left / front-right top row, rear-left / rear-right bottom row), each fill = 0..25%
    {
        const float cw = 0.020f, ch = 0.016f, cg = 0.004f;
        const float gx = x + w - 0.016f - (cw * 2.0f + cg), gy = y + 0.036f;
        for (int q = 0; q < 4; ++q) {
            const float qx = gx + (q % 2) * (cw + cg), qy = gy + (q / 2) * (ch + cg);
            float f = g_quadClean[q] / 25.0f; if (f < 0.0f) f = 0.0f; if (f > 1.0f) f = 1.0f;
            if (spraying && q == g_sprayQuad) drawRect(qx - 0.002f, qy - 0.002f, cw + 0.004f, ch + 0.004f, 0xFFFFFFFFu);
            drawRect(qx, qy, cw, ch, 0x1B2532FFu);
            if (f > 0.0f) drawRect(qx, qy, cw * f, ch, accent);
            if (q % 2 == 1) drawRect(qx - cg * 0.5f, qy, 0.0008f, ch, 0x00000066u);
        }
    }
    float p = cleanliness * 0.01f;
    if (p < 0.0f) p = 0.0f;
    if (p > 1.0f) p = 1.0f;
    const float bx = x + 0.016f, by = y + h - 0.022f, bw = w - 0.032f, bh = 0.010f;
    drawRect(bx, by, bw, bh, 0x1B2532FFu);
    if (p > 0.0f) drawRect(bx, by, bw * p, bh, accent);
    if (p > 0.0f && p < 1.0f) drawRect(bx + bw * p - 0.0015f, by - 0.002f, 0.003f, bh + 0.004f, 0xFFFFFFFFu);
    drawRect(bx + bw * 0.25f, by, 0.0008f, bh, 0x00000055u);
    drawRect(bx + bw * 0.50f, by, 0.0008f, bh, 0x00000055u);
    drawRect(bx + bw * 0.75f, by, 0.0008f, bh, 0x00000055u);
}

// World position of a ped skeleton bone by its 32-bit joaat tag (works where GET_PED_BONE_COORDS returned the ped origin).
static Vector3 BoneWorld(Entity ped, uint32_t tag) {
    if (!EntityUsable(ped) || tag == 0) return MakeVec(0.0f, 0.0f, 0.0f);
    const int idx = PED::GET_PED_BONE_INDEX(ped, (int)tag);
    if (idx <= 0) return MakeVec(0.0f, 0.0f, 0.0f);
    const Vector3 p = ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE(ped, idx);
    return FiniteVec(p) ? p : MakeVec(0.0f, 0.0f, 0.0f);
}

// Arm IK toward the camera ray plus the B/X pitch offset, 5 m ahead. Right arm (ikIndex 3) aims at the camera point;
// left arm (ikIndex 2) is pulled onto the wand's front grip so both hands stay on the washer when the wand tilts.
// GTA VI SET_IK_TARGET(ped, ikIndex, targetEntity, boneIndex, targetPos, ikFlags, blendTime, rotationOrder):
// rotationOrder 0 (the earlier -1 was invalid and the call had no visible effect).
static void ApplyArmAim(Entity ped) {
    if (!EntityUsable(ped)) return;
    const Vector3 cr = CAM::GET_GAMEPLAY_CAM_ROT(2);
    const Vector3 cc = CAM::GET_GAMEPLAY_CAM_COORD();
    if (!FiniteVec(cr) || !FiniteVec(cc)) return;
    // GET_GAMEPLAY_CAM_ROT(2) is in radians on this build; the B/X offset is kept in degrees.
    const float pitch = cr.x + g_aimPitchOffset * 0.01745329252f, yaw = cr.z;
    const Vector3 dir = MakeVec(-std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch));
    const Vector3 target = MakeVec(cc.x + dir.x * 5.0f, cc.y + dir.y * 5.0f, cc.z + dir.z * 5.0f);
    g_lastIkTarget = target;
    // Left hand grip: a point 0.32 m along the CAMERA aim direction from the wand, not along the wand's own forward
    // vector. The wand forward vector changes every tilt reattach, which made the left-arm IK target jump around and
    // the hand flail up/down; the camera direction is smooth. The result is also low-pass filtered for extra stability.
    static Vector3 smoothedGrip{};
    static bool haveSmoothedGrip = false;
    Vector3 gripRaw = target;
    if (EntityUsable(g_wandObj)) {
        const Vector3 wc = ENTITY::GET_ENTITY_COORDS(g_wandObj, TRUE);
        if (FiniteVec(wc)) gripRaw = MakeVec(wc.x + dir.x * 0.32f, wc.y + dir.y * 0.32f, wc.z + dir.z * 0.32f);
    }
    if (!haveSmoothedGrip || Dist3D(gripRaw, smoothedGrip) > 1.5f) { smoothedGrip = gripRaw; haveSmoothedGrip = true; }
    else {
        smoothedGrip.x += (gripRaw.x - smoothedGrip.x) * 0.35f;
        smoothedGrip.y += (gripRaw.y - smoothedGrip.y) * 0.35f;
        smoothedGrip.z += (gripRaw.z - smoothedGrip.z) * 0.35f;
    }
    const Vector3 grip = smoothedGrip;
    g_lastIkGrip = grip;
    vh::invoke<void>(0x903113263CD8863Eull, ped, 3, Entity{}, 0, target, 0, 100, 0);
    vh::invoke<void>(0x903113263CD8863Eull, ped, 2, Entity{}, 0, grip, 0, 100, 0);
    const ULONGLONG now = GetTickCount64();
    if (now - g_lastArmAimLog > 1000) {
        g_lastArmAimLog = now;
        char l[360];
        std::snprintf(l, sizeof(l),
            "SelfCarWash: arm aim camPitch=%.1f offset=%+.1f deg rTarget=(%.2f, %.2f, %.2f) lGrip=(%.2f, %.2f, %.2f)",
            cr.x, g_aimPitchOffset, target.x, target.y, target.z, grip.x, grip.y, grip.z);
        logLine(l);
    }
}

// ---------------------------------------------------------------- holding the wand

// Simple aim/spray log: one line every 250 ms while LT / RMB aim or spray is held, plus a summary line when aim stops.
// Shows what the pad sends (sticks/triggers/buttons), what the gameplay camera does, and where the hand, wand and IK
// target actually are - enough to tell whether the right stick moves the camera and whether the hand follows it.
static void LogAimSample(Entity ped, const VhPad& pad, bool havePad, bool ltAim, bool spraying, ULONGLONG now) {
    static ULONGLONG lastLog = 0;
    static bool wasAiming = false;
    static Vector3 camRotStart{}, camPosStart{};
    static ULONGLONG aimStart = 0;
    const Vector3 crRaw = CAM::GET_GAMEPLAY_CAM_ROT(2);
    const Vector3 cr = MakeVec(crRaw.x * 57.2957795f, crRaw.y * 57.2957795f, crRaw.z * 57.2957795f);  // rad -> deg for the log
    const Vector3 cc = CAM::GET_GAMEPLAY_CAM_COORD();
    if ((ltAim || spraying) && !wasAiming) {
        wasAiming = true;
        aimStart = now;
        lastLog = 0;
        camRotStart = cr;
        camPosStart = cc;
        char l[360];
        std::snprintf(l, sizeof(l),
            "SelfCarWash: AIM begin pad=%d LT=%d RT=%d R=(%d,%d) L=(%d,%d) btn=0x%04X camRot=(%.2f, %.2f, %.2f) camPos=(%.2f, %.2f, %.2f) freeAim=%d",
            havePad ? 1 : 0, havePad ? (int)pad.leftTrigger : 0, havePad ? (int)pad.rightTrigger : 0,
            havePad ? (int)pad.thumbRX : 0, havePad ? (int)pad.thumbRY : 0,
            havePad ? (int)pad.thumbLX : 0, havePad ? (int)pad.thumbLY : 0,
            havePad ? (unsigned)pad.buttons : 0u, cr.x, cr.y, cr.z, cc.x, cc.y, cc.z,
            PLAYER::IS_PLAYER_FREE_AIMING(0) != FALSE ? 1 : 0);
        logLine(l);
    }
    if (!(ltAim || spraying)) {
        if (wasAiming) {
            wasAiming = false;
            char l[360];
            std::snprintf(l, sizeof(l),
                "SelfCarWash: AIM end held=%llums camRotStart=(%.2f, %.2f, %.2f) camRotEnd=(%.2f, %.2f, %.2f) delta=(%+.2f, %+.2f, %+.2f) camPosDelta=(%+.2f, %+.2f, %+.2f)",
                (unsigned long long)(now - aimStart), camRotStart.x, camRotStart.y, camRotStart.z, cr.x, cr.y, cr.z,
                cr.x - camRotStart.x, cr.y - camRotStart.y, cr.z - camRotStart.z,
                cc.x - camPosStart.x, cc.y - camPosStart.y, cc.z - camPosStart.z);
            logLine(l);
        }
        return;
    }
    if (now - lastLog < 250) return;
    lastLog = now;
    const Vector3 ppos = EntityUsable(ped) ? ENTITY::GET_ENTITY_COORDS(ped, TRUE) : MakeVec(0, 0, 0);
    // GET_PED_BONE_COORDS only returned the ped origin on this build; read the real hand bones instead.
    const Vector3 handL = EntityUsable(ped) ? BoneWorld(ped, 0xA49BBD43u) : MakeVec(0, 0, 0);  // SKEL_L_Hand
    const Vector3 handR = EntityUsable(ped) ? BoneWorld(ped, g_wandBoneTag) : MakeVec(0, 0, 0);
    const Vector3 wc = EntityUsable(g_wandObj) ? ENTITY::GET_ENTITY_COORDS(g_wandObj, TRUE) : MakeVec(0, 0, 0);
    const float hdg = EntityUsable(ped) ? ENTITY::GET_ENTITY_HEADING(ped) * 57.2957795f : 0.0f;  // raw is radians on this build
    char l[640];
    std::snprintf(l, sizeof(l),
        "SelfCarWash: AIM pad=%d LT=%d RT=%d R=(%d,%d) L=(%d,%d) btn=0x%04X spray=%d camRot=(%.2f, %.2f, %.2f) camPos=(%.2f, %.2f, %.2f) pitchOff=%+.1f pedHdg=%.1f rHand=(%.2f, %.2f, %.2f) lHand=(%.2f, %.2f, %.2f) wand=(%.2f, %.2f, %.2f) ikR=(%.2f, %.2f, %.2f) ikL=(%.2f, %.2f, %.2f) freeAim=%d",
        havePad ? 1 : 0, havePad ? (int)pad.leftTrigger : 0, havePad ? (int)pad.rightTrigger : 0,
        havePad ? (int)pad.thumbRX : 0, havePad ? (int)pad.thumbRY : 0,
        havePad ? (int)pad.thumbLX : 0, havePad ? (int)pad.thumbLY : 0,
        havePad ? (unsigned)pad.buttons : 0u, spraying ? 1 : 0,
        cr.x, cr.y, cr.z, cc.x, cc.y, cc.z, g_aimPitchOffset, hdg,
        handR.x, handR.y, handR.z, handL.x, handL.y, handL.z,
        wc.x, wc.y, wc.z, g_lastIkTarget.x, g_lastIkTarget.y, g_lastIkTarget.z, g_lastIkGrip.x, g_lastIkGrip.y, g_lastIkGrip.z,
        PLAYER::IS_PLAYER_FREE_AIMING(0) != FALSE ? 1 : 0);
    logLine(l);
}

// ---- wand up/down aim: tilt the wand prop with the camera pitch ----
// Left/right aim works by turning the ped to the camera yaw (SET_ENTITY_HEADING, radians). Vertical aim cannot use the
// hold clip (fixed pose) or SET_IK_TARGET (no visible effect), so the wand's attach rotation is tilted by the camera
// pitch. The attach rotation is in hand-bone space, so the first time aim is held we probe the three Euler components
// (attach rotation order 2) and pick the one that moves the wand tip vertically; its sign is chosen so a positive
// camera pitch (looking up) raises the tip. One component is then offset by the camera pitch each frame.
static bool g_wandPitchCal = false;
static int g_wandPitchAxis = -1;
static float g_wandPitchSign = 1.0f;
static float g_wandPitchApplied = 0.0f;
static ULONGLONG g_lastWandPitchLog = 0;

static void ResetWandAimPitchState() {
    g_wandPitchCal = false;
    g_wandPitchAxis = -1;
    g_wandPitchSign = 1.0f;
    g_wandPitchApplied = 0.0f;
    g_lhCal = false;
    g_lhCalTried = false;
    g_lhWarningShown = false;
}

static float WandTipZ(Entity wand) {
    const Vector3 wc = ENTITY::GET_ENTITY_COORDS(wand, TRUE);
    const Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(wand);
    if (!FiniteVec(wc) || !FiniteVec(f)) return 0.0f;
    return wc.z + f.z * g_cfg.ptfxTipForward;
}

// Solve 3x3 M*x = b (Gaussian elimination, partial pivot).
static bool Solve3(float M[3][3], const Vector3& b, Vector3& x) {
    float a[3][4] = {
        { M[0][0], M[0][1], M[0][2], b.x },
        { M[1][0], M[1][1], M[1][2], b.y },
        { M[2][0], M[2][1], M[2][2], b.z },
    };
    for (int i = 0; i < 3; ++i) {
        int piv = i;
        for (int r = i + 1; r < 3; ++r) if (std::fabs(a[r][i]) > std::fabs(a[piv][i])) piv = r;
        if (std::fabs(a[piv][i]) < 1e-6f) return false;
        if (piv != i) for (int c = 0; c < 4; ++c) { float t = a[i][c]; a[i][c] = a[piv][c]; a[piv][c] = t; }
        const float d = a[i][i];
        for (int c = i; c < 4; ++c) a[i][c] /= d;
        for (int r = 0; r < 3; ++r) {
            if (r == i) continue;
            const float f = a[r][i];
            for (int c = i; c < 4; ++c) a[r][c] -= f * a[i][c];
        }
    }
    x = MakeVec(a[0][3], a[1][3], a[2][3]);
    return FiniteVec(x);
}

// Left hand is the aiming hand (WandBone=0xA49BBD43). To keep the exact tuned look of the right-hand build, the wand is
// first attached to the RIGHT hand with the INI offset/rotation and its world position + forward vector are recorded as
// the target. It is then attached to the LEFT hand and the left-hand-local offset (linear solve from three probes) and
// rotation (Gauss-Newton on the forward vector) are solved so the wand sits in the same place. From then on every aim
// rotation pivots around the left hand.
static Vector3 EulerTargetPos(Entity wand) { return ENTITY::GET_ENTITY_COORDS(wand, TRUE); }
static Vector3 EulerRead(Entity wand) { return ENTITY::GET_ENTITY_ROTATION(wand, 2); }
static float WrapAngle(float a, float period) {
    while (a > period * 0.5f) a -= period;
    while (a < -period * 0.5f) a += period;
    return a;
}

static bool CalibrateLeftHandAttach(Entity ped) {
    const int leftIdx = g_wandBoneIndex;
    const int rightIdx = PED::GET_PED_BONE_INDEX(ped, (int)0xB35ABA83u);
    if (leftIdx <= 0 || rightIdx <= 0) return false;
    const Vector3 iniOff = MakeVec(g_cfg.wandOffX, g_cfg.wandOffY, g_cfg.wandOffZ);
    const Vector3 base = WandRotRad();
    // 1) target = the tuned right-hand placement (position + world rotation read back from the game)
    AttachWandRaw(ped, rightIdx, iniOff, base);
    WAIT(25);
    const Vector3 tp = EulerTargetPos(g_wandObj);
    const Vector3 te = EulerRead(g_wandObj);
    if (!FiniteVec(tp) || !FiniteVec(te)) return false;
    const float rotPeriod = (std::fabs(te.x) > 7.0f || std::fabs(te.y) > 7.0f || std::fabs(te.z) > 7.0f) ? 360.0f : 6.2831853f;
    const float rotTol = rotPeriod > 100.0f ? 0.4f : 0.008f;
    // 2) switch to the left hand and solve the local offset by finite differences (linear -> converges in 1-2 steps)
    Vector3 off = iniOff, rot = base;
    AttachWandRaw(ped, leftIdx, off, rot);
    WAIT(25);
    float posErr0 = 0.0f, posErr = 1e9f;
    for (int it = 0; it < 6; ++it) {
        const Vector3 p0 = EulerTargetPos(g_wandObj);
        const Vector3 d = MakeVec(tp.x - p0.x, tp.y - p0.y, tp.z - p0.z);
        posErr = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (it == 0) posErr0 = posErr;
        if (posErr < 0.004f) break;
        float M[3][3] = {};
        for (int ax = 0; ax < 3; ++ax) {
            Vector3 o = off;
            if (ax == 0) o.x += 0.10f; else if (ax == 1) o.y += 0.10f; else o.z += 0.10f;
            AttachWandRaw(ped, leftIdx, o, rot);
            WAIT(20);
            const Vector3 p1 = EulerTargetPos(g_wandObj);
            M[0][ax] = (p1.x - p0.x) / 0.10f; M[1][ax] = (p1.y - p0.y) / 0.10f; M[2][ax] = (p1.z - p0.z) / 0.10f;
        }
        Vector3 step{};
        if (!Solve3(M, d, step)) break;
        const float sl = std::sqrt(step.x * step.x + step.y * step.y + step.z * step.z);
        if (sl > 0.5f) { const float k = 0.5f / sl; step.x *= k; step.y *= k; step.z *= k; }
        off.x += step.x; off.y += step.y; off.z += step.z;
        AttachWandRaw(ped, leftIdx, off, rot);
        WAIT(20);
    }
    // 3) solve the local rotation so the wand's WORLD euler matches the right-hand target (full 3-axis match)
    float rotErr0 = 0.0f, rotErr = 1e9f;
    for (int it = 0; it < 14; ++it) {
        const Vector3 e0 = EulerRead(g_wandObj);
        const Vector3 e = MakeVec(WrapAngle(te.x - e0.x, rotPeriod), WrapAngle(te.y - e0.y, rotPeriod), WrapAngle(te.z - e0.z, rotPeriod));
        rotErr = std::sqrt(e.x * e.x + e.y * e.y + e.z * e.z);
        if (it == 0) rotErr0 = rotErr;
        if (rotErr < rotTol) break;
        float M[3][3] = {};
        for (int ax = 0; ax < 3; ++ax) {
            Vector3 r = rot;
            if (ax == 0) r.x += 0.05f; else if (ax == 1) r.y += 0.05f; else r.z += 0.05f;
            AttachWandRaw(ped, leftIdx, off, r);
            WAIT(20);
            const Vector3 e1 = EulerRead(g_wandObj);
            M[0][ax] = WrapAngle(e1.x - e0.x, rotPeriod) / 0.05f;
            M[1][ax] = WrapAngle(e1.y - e0.y, rotPeriod) / 0.05f;
            M[2][ax] = WrapAngle(e1.z - e0.z, rotPeriod) / 0.05f;
        }
        Vector3 dr{};
        if (!Solve3(M, e, dr)) break;
        const float dl = std::sqrt(dr.x * dr.x + dr.y * dr.y + dr.z * dr.z);
        if (dl > 0.45f) { const float k = 0.45f / dl; dr.x *= k; dr.y *= k; dr.z *= k; }
        rot.x += dr.x; rot.y += dr.y; rot.z += dr.z;
        AttachWandRaw(ped, leftIdx, off, rot);
        WAIT(20);
    }
    const Vector3 fp = EulerTargetPos(g_wandObj);
    const Vector3 fe = EulerRead(g_wandObj);
    posErr = Dist3D(fp, tp);
    const float verr = std::sqrt(WrapAngle(te.x - fe.x, rotPeriod) * WrapAngle(te.x - fe.x, rotPeriod) +
                                 WrapAngle(te.y - fe.y, rotPeriod) * WrapAngle(te.y - fe.y, rotPeriod) +
                                 WrapAngle(te.z - fe.z, rotPeriod) * WrapAngle(te.z - fe.z, rotPeriod));
    const bool ok = posErr < 0.02f && verr < rotTol * 3.0f;
    char l[640];
    std::snprintf(l, sizeof(l),
        "SelfCarWash: LEFT-hand attach calibration %s: targetPos=(%.3f, %.3f, %.3f) targetRot=(%.3f, %.3f, %.3f) posErr %.3f -> %.3f m rotErr %.3f -> %.3f (tol %.3f period %.1f) off=(%.3f, %.3f, %.3f) rot=(%.3f, %.3f, %.3f)",
        ok ? "OK" : "FAILED", tp.x, tp.y, tp.z, te.x, te.y, te.z, posErr0, posErr, rotErr0, verr, rotTol, rotPeriod,
        off.x, off.y, off.z, rot.x, rot.y, rot.z);
    logLine(l);
    if (ok) { g_lhOff = off; g_lhRot = rot; g_lhCal = true; }
    else {
        // keep the original right-hand placement if the left-hand solve did not converge
        AttachWandRaw(ped, rightIdx, iniOff, base);
        WAIT(15);
        g_lhCal = false;
        g_wandBoneIndex = rightIdx;           // full fallback: aim pivots on the right hand again
        g_wandBoneTag = 0xB35ABA83u;
    }
    return ok;
}

static void ApplyWandAimPitch(Entity ped, ULONGLONG now) {
    if (!EntityUsable(ped) || !EntityUsable(g_wandObj) || g_wandBoneIndex <= 0) return;
    const Vector3 iniOff = MakeVec(g_cfg.wandOffX, g_cfg.wandOffY, g_cfg.wandOffZ);
    if (!g_lhCal && !g_lhCalTried && g_wandBoneTag == 0xA49BBD43u) {
        g_lhCalTried = true;
        if (!CalibrateLeftHandAttach(ped) && !g_lhWarningShown) {
            g_lhWarningShown = true;
            SetStatus("Left-hand aim calibration failed - using original right-hand placement", true);
        }
    }
    const Vector3 base = g_lhCal ? g_lhRot : WandRotRad();
    const Vector3 off = g_lhCal ? g_lhOff : iniOff;
    if (!g_wandPitchCal) {
        AttachWandRaw(ped, g_wandBoneIndex, off, base);
        WAIT(15);
        const float z0 = WandTipZ(g_wandObj);
        int bestAxis = -1;
        float bestDz = 0.0f;
        for (int ax = 0; ax < 3; ++ax) {
            Vector3 r = base;
            if (ax == 0) r.x += 0.20f; else if (ax == 1) r.y += 0.20f; else r.z += 0.20f;
            AttachWandRaw(ped, g_wandBoneIndex, off, r);
            WAIT(15);
            const float dz = WandTipZ(g_wandObj) - z0;
            if (std::fabs(dz) > std::fabs(bestDz)) { bestDz = dz; bestAxis = ax; }
        }
        AttachWandRaw(ped, g_wandBoneIndex, off, base);
        WAIT(10);
        g_wandPitchAxis = bestAxis;
        g_wandPitchSign = (bestDz > 0.0f) ? 1.0f : -1.0f;
        g_wandPitchCal = bestAxis >= 0 && std::fabs(bestDz) > 0.0005f;
        g_wandPitchApplied = 0.0f;
        char l[320];
        std::snprintf(l, sizeof(l),
            "SelfCarWash: wand pitch calibration axis=%s sign=%+.0f dzPerProbe=%.4f m (0.20 rad on each Euler component) calibrated=%d bone=%d",
            bestAxis == 0 ? "X" : (bestAxis == 1 ? "Y" : (bestAxis == 2 ? "Z" : "none")), g_wandPitchSign, bestDz, g_wandPitchCal ? 1 : 0, g_wandBoneIndex);
        logLine(l);
    }
    if (!g_wandPitchCal) return;
    const Vector3 cr = CAM::GET_GAMEPLAY_CAM_ROT(2);  // radians
    if (!FiniteVec(cr)) return;
    float delta = cr.x + g_aimPitchOffset * 0.01745329252f;  // camera pitch, positive = up
    if (delta > 1.05f) delta = 1.05f;
    if (delta < -1.05f) delta = -1.05f;
    if (std::fabs(delta - g_wandPitchApplied) < 0.012f) return;
    g_wandPitchApplied = delta;
    Vector3 r = base;
    const float v = g_wandPitchSign * delta;
    if (g_wandPitchAxis == 0) r.x += v; else if (g_wandPitchAxis == 1) r.y += v; else r.z += v;
    AttachWandRaw(ped, g_wandBoneIndex, off, r);
    if (now - g_lastWandPitchLog > 750) {
        g_lastWandPitchLog = now;
        char l[320];
        std::snprintf(l, sizeof(l),
            "SelfCarWash: wand pitch tilt axis=%s camPitch=%+.1f deg offset=%+.1f deg applied=%+.1f deg local=(%.3f, %.3f, %.3f)",
            g_wandPitchAxis == 0 ? "X" : (g_wandPitchAxis == 1 ? "Y" : "Z"), cr.x * 57.2957795f, g_aimPitchOffset,
            delta * 57.2957795f, r.x, r.y, r.z);
        logLine(l);
    }
}

static void ResetWandAimPitch(Entity ped) {
    if (!g_wandPitchCal || std::fabs(g_wandPitchApplied) < 0.012f) { g_wandPitchApplied = 0.0f; return; }
    g_wandPitchApplied = 0.0f;
    if (!EntityUsable(ped) || !EntityUsable(g_wandObj) || g_wandBoneIndex <= 0) return;
    if (g_lhCal) AttachWandRaw(ped, g_wandBoneIndex, g_lhOff, g_lhRot);
    else {
        const Vector3 off = MakeVec(g_cfg.wandOffX, g_cfg.wandOffY, g_cfg.wandOffZ);
        AttachWandRaw(ped, g_wandBoneIndex, off, WandRotRad());
    }
}

static void UpdateHoldingWand(Entity ped, const VhPad& pad, bool havePad, bool focus, bool inVehicle, ULONGLONG now) {
    static ULONGLONG lastTick = 0;
    float dt = lastTick ? (float)(now - lastTick) / 1000.0f : 0.0f;
    lastTick = now;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.1f) dt = 0.1f;

    if (inVehicle) { PutAwayWand("entered vehicle"); return; }
    if (!EntityUsable(ped)) { PutAwayWand("ped gone"); return; }
    if (!EntityUsable(g_wandObj)) { PutAwayWand("wand prop missing"); return; }

    // Watchdog: if the prop ever falls off the hand (detached), log and re-attach it to the right-hand bone immediately.
    if (!g_wandClipActive && ENTITY::IS_ENTITY_ATTACHED(g_wandObj) == FALSE) {
        static ULONGLONG lastDetachedLog = 0;
        const ULONGLONG dn = GetTickCount64();
        if (dn - lastDetachedLog > 1000) {
            lastDetachedLog = dn;
            logLine("SelfCarWash: wand prop detached unexpectedly -> re-attaching to right-hand bone");
        }
        ReattachWand(ped);
    }

    // Y / Triangle puts the washer away and closes the trunk cleanly.
    {
        static bool prevPut = false;
        const bool put = (havePad && (pad.buttons & XINPUT_GAMEPAD_Y) != 0) || (focus && KeyDown('Y'));
        if (put && !prevPut) {
            prevPut = put;
            PutAwayWand("Y / Triangle pressed");
            return;
        }
        prevPut = put;
    }

    Entity washVeh = EntityUsable(g_trunkVeh) ? g_trunkVeh : g_lastVehicle;
    if (!EntityUsable(washVeh)) { PutAwayWand("wash vehicle gone"); return; }

    const Vector3 ppos = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
    const Vector3 vpos = ENTITY::GET_ENTITY_COORDS(washVeh, TRUE);
    const float dist = Dist3D(ppos, vpos);
    if (dist > 30.0f) { PutAwayWand("walked away from vehicle"); return; }

    // Live Numpad tuning of the wand attach (offset / rotation), Enter saves to the INI.
    ProcessWandTuningKeys(ped, focus);

    // LT (controller) or Right Mouse Button = aim: enables the game's own aiming state + crosshair.
    // RT (controller) or Left Click = spray. The jet itself is aimed along the gameplay camera / crosshair direction.
    const bool ltAim = (havePad && pad.leftTrigger > 60) || (focus && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
    const bool rtSpray = (havePad && pad.rightTrigger > 60) || (focus && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
    // Block RT / LMB from firing the real weapon (or punching) while the washer is out: RT is only our spray button.
    // Only DISABLE_PLAYER_FIRING is used: the DISABLE_CONTROL_ACTION ids were locking the look up/down input on this
    // build (control ids differ), which made the aim pitch stuck in the middle.
    PLAYER::DISABLE_PLAYER_FIRING(0, TRUE);
    // Do NOT use SET_PLAYER_SIMULATE_AIMING: on this build it locks the camera pitch at the middle until released.
    // LT just marks aim mode; the normal gameplay camera (right stick / mouse) looks up and down freely and we draw a
    // centre crosshair while LT is held.
    if (ltAim != g_aimActive) {
        g_aimActive = ltAim;
        logLine(ltAim ? "SelfCarWash: aim ON (LT / RMB) - crosshair shown, camera free"
                      : "SelfCarWash: aim OFF (LT / RMB)");
    }
    // AimSimulate=1: while LT is held let the game's own aiming state pose the arms for the equipped (hidden) washer
    // weapon, instead of the fixed hold clip + IK + manual wand tilt. The camera stays free (we do not use forced aim).
    const int playerIdx = PLAYER::GET_PLAYER_INDEX();
    if (g_cfg.aimSimulate) {
        if (ltAim && !g_simAimingActive) {
            PLAYER::SET_PLAYER_SIMULATE_AIMING(playerIdx, TRUE);
            g_simAimingActive = true;
            char l[200];
            std::snprintf(l, sizeof(l), "SelfCarWash: simulate aiming ON player=%d (game aim pose drives the arms while LT is held)", playerIdx);
            logLine(l);
        } else if (!ltAim && g_simAimingActive) {
            PLAYER::SET_PLAYER_SIMULATE_AIMING(playerIdx, FALSE);
            g_simAimingActive = false;
            char l[160];
            std::snprintf(l, sizeof(l), "SelfCarWash: simulate aiming OFF player=%d", playerIdx);
            logLine(l);
        }
    }

    bool spraying = false;
    if (ltAim && rtSpray && dist <= g_cfg.sprayDistance) spraying = true;

    // Walking freedom: the "face the camera" stance heading is applied ONLY while standing still. While the left
    // stick / WASD actually moves, the ped turns and walks normally in any direction (left/back included) instead
    // of being pinned facing the camera.
    const bool movingByPad = havePad && (std::abs((int)pad.thumbLX) > 8000 || std::abs((int)pad.thumbLY) > 8000);
    const bool movingByKey = focus && (KeyDown('W') || KeyDown('A') || KeyDown('S') || KeyDown('D'));
    const bool playerMoving = movingByPad || movingByKey;

    // B = aim up, X = aim down (while LT aim or spray is held). Their normal game jobs are not blocked by this build.
    if (ltAim || spraying) {
        if (havePad) {
            if ((pad.buttons & XINPUT_GAMEPAD_B) != 0) g_aimPitchOffset += 40.0f * dt;
            if ((pad.buttons & XINPUT_GAMEPAD_X) != 0) g_aimPitchOffset -= 40.0f * dt;
            if (g_aimPitchOffset > 45.0f) g_aimPitchOffset = 45.0f;
            if (g_aimPitchOffset < -45.0f) g_aimPitchOffset = -45.0f;
        }
        // Weapon-aim style: while LT / RMB is held the character turns to face the camera yaw every frame, so the
        // camera always stays behind the character (over-the-shoulder aim view) and the centre crosshair is the aim.
        if (!playerMoving && EntityUsable(ped)) {
            const Vector3 crH = CAM::GET_GAMEPLAY_CAM_ROT(2);
            if (FiniteVec(crH)) ENTITY::SET_ENTITY_HEADING(ped, crH.z);
        }
        if (g_simAimingActive) {
            // Game aiming state owns the arm pose: no IK, no manual wand tilt (the wand stays in the right hand bone).
            ResetWandAimPitch(ped);
        } else {
            // Boat-minigame aim pose clips own the arm/wand pose; no manual wand tilt. Heading = left/right aim.
            ResetWandAimPitch(ped);
        }
    } else {
        ResetWandAimPitch(ped);
    }
    LogAimSample(ped, pad, havePad, ltAim, spraying, now);

    // ---- incremental aim-movement combining (step 2 of 12) -------------------------------------------------------
    // Step 1: aim_idle_jason. Step 2 (relax_idle_jason) removed per request; now adding aim_up_0_jason:
    // camera pitch above +15 deg -> aim_up_0_jason, otherwise aim_idle_jason. More clips added one by one.
    if (g_cfg.useHoldAnim && !g_simAimingActive) {
        static float smoothPitch = 0.0f;
        static bool wasAimHold = false;
        static ULONGLONG lastPoseSwitch = 0;
        if (ltAim || spraying) {
            g_holdAnimPreview = false;
            const Vector3 crA = CAM::GET_GAMEPLAY_CAM_ROT(2);
            const float pitchDeg = FiniteVec(crA) ? crA.x * 57.2957795f + g_aimPitchOffset : 0.0f;
            float yawDeg = 0.0f;
            if (FiniteVec(crA) && EntityUsable(ped) && !playerMoving) {
                float dy = crA.z - ENTITY::GET_ENTITY_HEADING(ped);
                while (dy > 3.14159265f) dy -= 6.2831853f;
                while (dy < -3.14159265f) dy += 6.2831853f;
                yawDeg = dy * 57.2957795f;   // camera aim yaw relative to the body
            }
            // Combined horizontal + vertical selection. The gameplay camera in third person always looks slightly
            // down (measured about -56..-6 deg on this build, resting around -27), so absolute pitch thresholds at
            // +24/+44 made the up poses unreachable and left the neutral stick in idle_down instead of the middle.
            // The bands are therefore RELATIVE to AimPitchNeutralDeg: rel = smoothedCamPitch - neutral.
            //   rel <= -2*step -> down (aim_down_0)        | rel in -2*step..-step -> idle_down
            //   |rel| <= step  -> middle (aim_idle)        | rel in step..2*step  -> idle_up
            //   rel >= +2*step -> up (aim_up_0)
            // The right-stick X (or camera yaw relative to the body) picks the matching 45-degree diagonal clips;
            // pure left/right (vlevel 0) uses the 90-degree clips.
            const int stickX = havePad ? (int)pad.thumbRX : 0;
            const float step = g_cfg.aimPitchStepDeg > 0.5f ? g_cfg.aimPitchStepDeg : 6.0f;
            const float hyst = g_cfg.aimPitchHysteresisDeg;
            // vlevel / hdir persist for the whole aim hold: they only move ONE level at a time and only when rel clears
            // the boundary by the hysteresis gap, so the pose never flickers on a limit and steps run down/up in order.
            static int vlevel = 0;
            static int hdir = 0;
            if (!wasAimHold) {
                wasAimHold = true;
                smoothPitch = pitchDeg;
                hdir = 0;
                const float rel0 = pitchDeg - g_cfg.aimPitchNeutralDeg;
                vlevel = rel0 > 2.0f * step ? 2 : (rel0 > step ? 1 : (rel0 < -2.0f * step ? -2 : (rel0 < -step ? -1 : 0)));
            }
            smoothPitch += (pitchDeg - smoothPitch) * 0.12f;
            const float rel = smoothPitch - g_cfg.aimPitchNeutralDeg;
            const float upB[5] = { -2.0f * step, -step, step, 2.0f * step, 1e9f };    // boundary above level -2..+2
            const float downB[5] = { -1e9f, -2.0f * step, -step, step, 2.0f * step }; // boundary below level -2..+2
            const int vi = vlevel + 2;
            if (vlevel < 2 && rel > upB[vi] + hyst) vlevel += 1;
            else if (vlevel > -2 && rel < downB[vi] - hyst) vlevel -= 1;
            // horizontal hint with its own hysteresis: enter at |stickX| > 11000 / |yaw| > 28 deg, release below 6000 / 14 deg
            const bool strongR = yawDeg > 28.0f || stickX > 11000;
            const bool strongL = yawDeg < -28.0f || stickX < -11000;
            if (strongR) hdir = 1;
            else if (strongL) hdir = -1;
            else if (hdir > 0 && yawDeg < 14.0f && stickX < 6000) hdir = 0;
            else if (hdir < 0 && yawDeg > -14.0f && stickX > -6000) hdir = 0;
            const std::string* clipP = &g_cfg.aimClipIdle;
            if (vlevel == 2) clipP = hdir < 0 ? &g_cfg.aimClipUpLeft : (hdir > 0 ? &g_cfg.aimClipUpRight : &g_cfg.aimClipUp);
            else if (vlevel == 1) clipP = hdir < 0 ? &g_cfg.aimClipIdleUpLeft : (hdir > 0 ? &g_cfg.aimClipIdleUpRight : &g_cfg.aimClipIdleUp);
            else if (vlevel == -1) clipP = hdir < 0 ? &g_cfg.aimClipIdleDownLeft : (hdir > 0 ? &g_cfg.aimClipIdleDownRight : &g_cfg.aimClipIdleDown);
            else if (vlevel == -2) clipP = hdir < 0 ? &g_cfg.aimClipDownLeft : (hdir > 0 ? &g_cfg.aimClipDownRight : &g_cfg.aimClipDown);
            else if (hdir < 0) clipP = &g_cfg.aimClipLeft;
            else if (hdir > 0) clipP = &g_cfg.aimClipRight;
            const std::string& clip = *clipP;
            const bool needSwitch = !g_holdAnimActive || g_cfg.holdAnimClip != clip || g_cfg.holdAnimDict != kBoatDict;
            // Cooldown between pose switches: the engine needs the cross-fade time to play out; if the stick crosses
            // two boundaries quickly, wait for the cooldown so the next clip does not interrupt the blend midway.
            // The target is kept in vlevel/hdir and applied as soon as the cooldown expires (one level per switch).
            const bool cooldownDone = !g_holdAnimActive || (now - lastPoseSwitch >= (ULONGLONG)g_cfg.aimSwitchCooldownMs);
            if (needSwitch && cooldownDone) {
                // First pose: clear ped tasks so the hold clip takes over. Switching pose while already aiming: do NOT
                // stop the old clip and do NOT clear tasks - PLAY_ENTITY_SCRIPTED_ANIM the new clip directly over the
                // old one so the engine blends between the two poses.
                const bool switchOverOld = g_holdAnimActive && g_cfg.holdAnimDict == kBoatDict;
                g_cfg.holdAnimDict = kBoatDict;
                g_cfg.holdAnimClip = clip;
                lastPoseSwitch = now;
                {
                    char kl[420];
                    std::snprintf(kl, sizeof(kl),
                        "SelfCarWash: aim clip -> %s (vlevel=%+d hdir=%+d %s blend=%.2fs camPitch=%.1f rel=%+.1f neutral=%.1f step=%.1f hyst=%.1f smoothPitch=%.1f stickX=%d)",
                        clip.c_str(), vlevel, hdir, switchOverOld ? "blend-over-old" : "first-pose",
                        switchOverOld ? g_cfg.aimBlendSec : 0.125f,
                        pitchDeg, rel, g_cfg.aimPitchNeutralDeg, step, hyst, smoothPitch, stickX);
                    logLine(kl);
                }
                PlayHoldAnim(ped, switchOverOld ? "aim-blend" : "aim-pose", !switchOverOld);
            } else if (!needSwitch) {
                MonitorHoldAnim(ped, now);
            }
        } else {
            wasAimHold = false;
            if (g_holdAnimActive) {
                if (g_holdAnimPreview) MonitorHoldAnim(ped, now);
                else StopHoldAnim();
            }
        }
    }

    if (spraying) {
        if (!g_sprayLogged) {
            g_sprayLogged = true;
            char l[240];
            std::snprintf(l, sizeof(l), "SelfCarWash: spraying vehicle 0x%016llX (dirt %.0f%% -> 0%% at %.1f%%/s)",
                          (unsigned long long)washVeh.a, g_dirtLevel, g_cfg.dirtPerSecond);
            logLine(l);
        }
        EnsureSprayPtfx(ped, g_wandObj, "spray");
        // ---- 4-section cleaning: FRONT-LEFT (0), FRONT-RIGHT (1), REAR-LEFT (2), REAR-RIGHT (3). Only the section
        // under the aim point cleans; each section holds 25% of the total cleanliness. Aim at each one to reach 100%.
        {
            const Vector3 vc = ENTITY::GET_ENTITY_COORDS(washVeh, TRUE);
            Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(washVeh);
            const float fl = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y);
            if (fl > 0.001f && FiniteVec(fwd)) { fwd.x /= fl; fwd.y /= fl; } else { fwd = MakeVec(0.0f, 1.0f, 0.0f); }
            const Vector3 ap = ComputeAimTargetPoint();
            {
                const Vector3 camP = CAM::GET_GAMEPLAY_CAM_COORD();
                const Vector3 camD = ComputeCameraForwardRaw();
                int hitQ = AimSectionOnVehicle(washVeh, camP, camD);
                if (hitQ < 0) {
                    const float rx = ap.x - vc.x, ry = ap.y - vc.y;
                    const bool front = (rx * fwd.x + ry * fwd.y) >= 0.0f;
                    const bool right = (rx * fwd.y - ry * fwd.x) >= 0.0f;
                    hitQ = (front ? 0 : 2) + (right ? 1 : 0);
                }
                g_sprayQuad = hitQ;
            }
            static const char* kSectionNames[4] = { "front-left", "front-right", "rear-left", "rear-right" };
            if (g_sprayQuad != g_loggedSprayQuad) {
                g_loggedSprayQuad = g_sprayQuad;
                char ql[220];
                std::snprintf(ql, sizeof(ql), "SelfCarWash: washing section %s (%d%%/%d%%) aim=%.0f,%.0f veh=%.0f,%.0f totalClean=%.0f%%",
                              kSectionNames[g_sprayQuad], (int)(g_quadClean[g_sprayQuad] * 4.0f), (int)(g_quadClean[g_sprayQuad] * 4.0f),
                              ap.x, ap.y, vc.x, vc.y, g_quadClean[0] + g_quadClean[1] + g_quadClean[2] + g_quadClean[3]);
                logLine(ql);
            }
            g_quadClean[g_sprayQuad] += g_cfg.dirtPerSecond * dt;
            if (g_quadClean[g_sprayQuad] > 25.0f) g_quadClean[g_sprayQuad] = 25.0f;
            float totalClean = 0.0f;
            for (int q = 0; q < 4; ++q) totalClean += g_quadClean[q];
            g_dirtLevel = 100.0f - totalClean;
            if (g_dirtLevel < 0.0f) g_dirtLevel = 0.0f;
        }
        // Staged dirt: one visual step per finished section (0 sections closed -> 1.0, 1 -> 0.75, 2 -> 0.50,
        // 3 -> 0.25, all 4 -> 0.0 + decal wash + final deep clean). Never add dirt above the start level.
        {
            int doneSections = 0;
            for (int q = 0; q < 4; ++q) if (g_quadClean[q] >= 24.95f) ++doneSections;
            float stageLevel = 1.0f - 0.25f * (float)doneSections;
            if (g_startDirtLevel > 0.0f && stageLevel > g_startDirtLevel) stageLevel = g_startDirtLevel;
            // Mud / interior dirt are separate channels on the car: scale them down with the same overall remaining
            // dirt fraction as the wash progresses (they used to stay full until the final deep clean, which made
            // muddy cars look dirty through every level).
            {
                float remain = g_dirtLevel * 0.01f;
                if (remain < 0.0f) remain = 0.0f;
                if (remain > 1.0f) remain = 1.0f;
                if (g_startMud > 0.0001f) vh::invoke<void>(0x9B34CD75B2EA1B68ull, washVeh, g_startMud * remain);
                if (g_startInteriorDirt > 0.0001f) vh::invoke<void>(0x5575CDEB38C8B5A0ull, washVeh, g_startInteriorDirt * remain);
            }
            if (g_cfg.sectionDirtMode == 1) {
                // EXPERIMENTAL visual per-section dirt: global dirt 0, then localized dirt splashes painted on the
                // sections that are not finished yet (re-painted when a section completes).
                static int lastPaintedDone = -1;
                static ULONGLONG lastPaint = 0;
                const ULONGLONG pnow = GetTickCount64();
                if (doneSections != lastPaintedDone || pnow - lastPaint > 1500) {
                    lastPaintedDone = doneSections;
                    lastPaint = pnow;
                    vh::invoke<void>(0x64F3F1110638A77Eull, washVeh);   // clear all dirt/mud/localized channels
                    VEHICLE::SET_VEHICLE_DIRT_LEVEL(washVeh, 0.0f);
                    const Vector3 vc = ENTITY::GET_ENTITY_COORDS(washVeh, TRUE);
                    Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(washVeh);
                    const float fl = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y);
                    if (fl > 0.001f && FiniteVec(fwd)) { fwd.x /= fl; fwd.y /= fl; } else fwd = MakeVec(0, 1, 0);
                    const float rgtx = fwd.y, rgty = -fwd.x;
                    for (int q = 0; q < 4; ++q) {
                        if (g_quadClean[q] >= 24.95f) continue;
                        float amt = (25.0f - g_quadClean[q]) / 25.0f;
                        if (amt < 0.2f) amt = 0.2f;
                        const float fOff[2] = { (q < 2) ? 0.60f : -0.60f, (q < 2) ? 1.70f : -1.70f };
                        const float rOff[2] = { (q % 2 == 1) ? 0.25f : -0.25f, (q % 2 == 1) ? 0.75f : -0.75f };
                        const float zOff[2] = { 0.35f, 0.80f };
                        for (int a = 0; a < 2; ++a) for (int b = 0; b < 2; ++b) for (int c = 0; c < 2; ++c) {
                            const Vector3 sp = MakeVec(vc.x + fwd.x * fOff[a] + rgtx * rOff[b], vc.y + fwd.y * fOff[a] + rgty * rOff[b], vc.z + zOff[c]);
                            vh::invoke<void>(0xB9B374CC2F030170ull, washVeh, sp, amt, TRUE);   // _TRIGGER_LOCALIZED_DIRT_AT_COORD
                        }
                    }
                }
            } else {
                // Mud / localized dirt / decals only went away at the very end before. Now, EVERY time a 25% section
                // finishes, reset the mud + interior + decal layers (full dirt reset) and re-apply the current dirt
                // level over the remaining dirtiness, so mud disappears step by step with the levels.
                if (doneSections > g_lastResetSection) {
                    g_lastResetSection = doneSections;
                    char rl[220];
                    std::snprintf(rl, sizeof(rl), "SelfCarWash: section finished (%d/4) -> clearing mud/decal layer, re-applying dirt level %.2f",
                                  doneSections, stageLevel);
                    logLine(rl);
                    if (doneSections < 4) {
                        vh::invoke<void>(0x64F3F1110638A77Eull, washVeh);   // VEHICLE::_RESET_ALL_VEHICLE_DIRT (mud + interior + localized dirt + decals)
                        vh::invoke<void>(0x9B34CD75B2EA1B68ull, washVeh, 0.0f);
                        vh::invoke<void>(0x5575CDEB38C8B5A0ull, washVeh, 0.0f);
                        VEHICLE::SET_VEHICLE_DIRT_LEVEL(washVeh, stageLevel);
                        GRAPHICS::WASH_DECALS_FROM_VEHICLE(washVeh, 100.0f);
                        const Vector3 wc = ENTITY::GET_ENTITY_COORDS(washVeh, FALSE);
                        GRAPHICS::WASH_DECALS_IN_RANGE(wc, 6.0f, 1.0f);
                    } else {
                        VEHICLE::SET_VEHICLE_DIRT_LEVEL(washVeh, 0.0f);
                    }
                } else {
                    VEHICLE::SET_VEHICLE_DIRT_LEVEL(washVeh, stageLevel);
                }
            }
            if (doneSections >= 4) {
                GRAPHICS::WASH_DECALS_FROM_VEHICLE(washVeh, 100.0f);
                const Vector3 vc = ENTITY::GET_ENTITY_COORDS(washVeh, FALSE);
                GRAPHICS::WASH_DECALS_IN_RANGE(vc, 6.0f, 1.0f);  // wash wheel/tyre decals too
                // FINAL DEEP-CLEAN LEVEL: zero every dirt channel the staged dirt level alone leaves behind (exterior,
                // interior, mud, localized dirt / baked decal channels) once when the wash reaches 100%.
                if (!g_finalCleanDone) {
                    g_finalCleanDone = true;
                    vh::invoke<void>(0x64F3F1110638A77Eull, washVeh);   // VEHICLE::_RESET_ALL_VEHICLE_DIRT
                    VEHICLE::SET_VEHICLE_DIRT_LEVEL(washVeh, 0.0f);
                    // Vans / trucks also carry separate mud, interior dirt and stuck dirt decals; clear them explicitly too
                    vh::invoke<void>(0x9B34CD75B2EA1B68ull, washVeh, 0.0f);   // VEHICLE::_SET_MUD_LEVEL_FOR_VEHICLE
                    vh::invoke<void>(0x5575CDEB38C8B5A0ull, washVeh, 0.0f);   // VEHICLE::_SET_INTERIOR_DIRT_LEVEL
                    GRAPHICS::REMOVE_DECALS_FROM_VEHICLE(washVeh);
                    GRAPHICS::REMOVE_DECALS_IN_RANGE(vc, 6.0f);
                    logLine("SelfCarWash: final deep-clean level: _RESET_ALL_VEHICLE_DIRT + dirt 0 + mud 0 + interior dirt 0 + decals removed -> 100% clean");
                }
            }
        }
        if (g_dirtLevel <= 0.05f && !g_spotlessAnnounced) {
            g_spotlessAnnounced = true;
            logLine("SelfCarWash: vehicle is 100% clean (spotless) - spotless chime/notification shown");
            showNotification("SelfCarWash: Spotless! Your vehicle is 100% clean.");
            SetStatus("SPOTLESS! 100% clean", false);
            g_statusUntil = now + 5000;
        }
    } else {
        g_sprayQuad = -1;
        g_loggedSprayQuad = -1;
        if (g_ptfxHandle != 0) StopSprayPtfx();
    }

    if (g_holdingWand && EntityUsable(g_trunkWasher)) DrawCableOverlay(g_trunkWasher, g_wandObj);
    const float cleanliness = 100.0f - g_dirtLevel;
    DrawCleanlinessHud(cleanliness, spraying, g_dirtLevel <= 0.05f);
    if (ltAim) {
        // simple centre crosshair (white with dark outline) while aim (LT / RMB) is held
        const float cx = 0.5f, cy = 0.5f;
        drawRect(cx - 0.013f, cy - 0.0026f, 0.026f, 0.0052f, 0x000000C0u);
        drawRect(cx - 0.0026f, cy - 0.013f, 0.0052f, 0.026f, 0x000000C0u);
        drawRect(cx - 0.011f, cy - 0.0013f, 0.022f, 0.0026f, 0xFFFFFFFFu);
        drawRect(cx - 0.0013f, cy - 0.011f, 0.0026f, 0.022f, 0xFFFFFFFFu);
    }
}

// ---------------------------------------------------------------- main script

static void ScriptMain() {
    LoadConfig();

    // Startup purge: a plugin reload (Insert) loses the handles of looped PFX created by the previous plugin instance
    // (the endless "water video"). Remove all particle effects around the player once at startup so stuck loops vanish
    // immediately - no game restart needed. F10 repeats this at any time.
    {
        Entity p = PLAYER::PLAYER_PED_ID();
        if (EntityUsable(p)) {
            const Vector3 pp = ENTITY::GET_ENTITY_COORDS(p, TRUE);
            GRAPHICS::REMOVE_PARTICLE_FX_IN_RANGE(pp, 100.0f);
            // The endless "water video" is the game's own water jet emitted by the pressure-washer hold anim clip still
            // running from the previous plugin instance: stop that anim task on the player to kill it without a restart.
            TASK::STOP_ANIM_TASK(p, (int)Joaat(g_cfg.holdAnimDict.c_str()), (int)Joaat(g_cfg.holdAnimClip.c_str()), 1.0f);
            logLine("SelfCarWash: startup cleanup: removed PFX in range(100 m) + STOP_ANIM_TASK(hold clip) -> kills the old anim-driven water video without restart");
        }
    }

    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const bool focus = GameHasFocus();
        Entity ped = PLAYER::PLAYER_PED_ID();
        Entity veh = PED::GET_VEHICLE_PED_IS_USING(ped, FALSE);
        const bool inVehicle = EntityUsable(veh) && PED::IS_PED_SITTING_IN_ANY_VEHICLE(ped) != FALSE;

        // Remember the last driven vehicle (used as "your vehicle" for the trunk / washing).
        if (inVehicle && EntityUsable(veh)) {
            if (!(g_lastVehicle == veh)) {
                g_lastVehicle = veh;
                char l[180];
                std::snprintf(l, sizeof(l), "SelfCarWash: last driven vehicle set 0x%016llX", (unsigned long long)veh.a);
                logLine(l);
            }
        } else if (g_lastVehicle.valid() && !EntityUsable(g_lastVehicle)) {
            g_lastVehicle = Entity{};
        }

        VhPad pad{};
        const bool havePad = getPadState(&pad) != FALSE;
        const bool padAReal = havePad && (pad.buttons & XINPUT_GAMEPAD_A) != 0;
        const bool keyHoldE = focus && KeyDown('E');            // keyboard equivalent of holding A for the prompts
        const bool holdKeyDown = padAReal || keyHoldE;
        const bool stickCentered = havePad && std::abs((int)pad.thumbLX) <= 14745 && std::abs((int)pad.thumbLY) <= 14745;
        if (!holdKeyDown) g_waitARelease = false;

        // F5 live debug: cycle the water PTFX asset/effect candidates and show the active one on screen.
        {
            static bool prevF5 = false;
            const bool f5 = focus && KeyDown(VK_F5);
            if (f5 && !prevF5) {
                if (g_holdingWand) CycleHoldAnimCandidate(ped);   // F5 while washer is out: cycle hold-anim candidates
                else CyclePtfxDebug();
            }
            prevF5 = f5;
            static bool prevF4 = false;
            const bool f4 = focus && KeyDown(VK_F4);
            if (f4 && !prevF4) CycleTipAxis();
            prevF4 = f4;
            static bool prevF10 = false;
            const bool f10 = focus && KeyDown(VK_F10);
            if (f10 && !prevF10) {
                Entity p = PLAYER::PLAYER_PED_ID();
                if (EntityUsable(p)) {
                    const Vector3 pp = ENTITY::GET_ENTITY_COORDS(p, TRUE);
                    GRAPHICS::REMOVE_PARTICLE_FX_IN_RANGE(pp, 100.0f);
                    logLine("SelfCarWash: F10 cleared particle effects within 100 m");
                    showNotification("SelfCarWash: cleared stuck particle effects");
                }
            }
            prevF10 = f10;
        }

        if (g_holdingWand) {
            UpdateHoldingWand(ped, pad, havePad, focus, inVehicle, now);
            DrawStatus();
            DrawPtfxBanner();
            WAIT(0);
            continue;
        }

        // Carry & place the whole machine: press G (keyboard) or D-pad Down (controller) near the ground machine while
        // not holding the wand. While carrying it is attached in front of the ped; press again to place it ahead.
        if (false && !g_holdingWand && EntityUsable(g_trunkWasher) && EntityUsable(ped)) {  // carry/place feature removed per request
            static bool prevCarryKey = false;
            const bool carryKey = (focus && KeyDown('G')) || (havePad && (pad.buttons & XINPUT_GAMEPAD_DPAD_DOWN) != 0);
            if (carryKey && !prevCarryKey) {
                if (g_carryMachineActive) {
                    PlaceCarriedMachine(ped);
                } else {
                    const Vector3 mp2 = ENTITY::GET_ENTITY_COORDS(g_trunkWasher, TRUE);
                    const Vector3 pp2 = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
                    if (Dist3D(mp2, pp2) <= 3.0f) CarryStartMachine(ped);
                }
            }
            prevCarryKey = carryKey;
            if (g_carryMachineActive) {
                DrawStatus();
                DrawCleanlinessHud(100.0f - g_dirtLevel, false, g_dirtLevel <= 0.05f);
                WAIT(0);
                continue;
            }
        }
        // Walking to the machine: once close enough (or after 6 s timeout), start the pickup animation there.
        if (g_pickupWalkActive) {
            bool nearEnough = false;
            if (EntityUsable(ped) && EntityUsable(g_trunkWasher)) {
                const Vector3 mp = ENTITY::GET_ENTITY_COORDS(g_trunkWasher, TRUE);
                const Vector3 pp = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
                nearEnough = Dist3D(mp, pp) < 1.35f;
            }
            if (nearEnough || now - g_pickupWalkStart > 6000) {
                g_pickupWalkActive = false;
                TASK::CLEAR_PED_TASKS(ped, TRUE, FALSE);
                logLine(nearEnough ? "SelfCarWash: reached the machine -> pickup anim" : "SelfCarWash: walk to machine timed out -> pickup anim");
                if (!StartPickupAnim(ped)) GiveWandToPed(ped, g_lastVehicle);
            }
            WAIT(0);
            continue;
        }

        // Pickup-from-machine animation in progress: follow the clip's own progress (GET_ENTITY_ANIM_CURRENT_TIME)
        // and give the wand right as the pickup clip reaches its end (instead of a blind fixed timer).
        if (g_pickupAnimActive) {
            static ULONGLONG lastLog = 0;
            static float lastT = 0.0f;
            const Hash d = Joaat(kBoatDict);
            const float ct = EntityUsable(ped) ? ENTITY::GET_ENTITY_ANIM_CURRENT_TIME(ped, (int)d, (int)Joaat(kPickupPedClip)) : 0.0f;
            // GET_ENTITY_ANIM_CURRENT_TIME returned 0 on this build, so use a short fixed grab moment (1.0 s) instead.
            const bool reachEnd = (now - g_pickupAnimStart >= 1000);
            if (now - lastLog > 200) {
                lastLog = now;
                char tl[180];
                std::snprintf(tl, sizeof(tl), "SelfCarWash: pickup anim t=%.3f elapsed=%llums", ct, (unsigned long long)(now - g_pickupAnimStart));
                logLine(tl);
            }
            lastT = ct;
            if (reachEnd) {
                TASK::STOP_ANIM_TASK(ped, (int)d, (int)Joaat(kPickupPedClip), 1.0f);
                if (EntityUsable(g_trunkWasher)) TASK::STOP_ANIM_TASK(g_trunkWasher, (int)d, (int)Joaat(kPickupWasherClip), 1.0f);
                g_pickupAnimActive = false;
                char dl[180];
                std::snprintf(dl, sizeof(dl), "SelfCarWash: pickup anim done (t=%.3f, elapsed=%llums) -> giving held wand", ct, (unsigned long long)(now - g_pickupAnimStart));
                logLine(dl);
                SwapGroundMachineNoGun();   // replace machine with the no-sprayer model at the same grab frame
                GiveWandToPed(ped, g_lastVehicle);
            }
            WAIT(0);
            continue;
        }

        // ---- prompts while not holding the wand
        bool promptVisible = false;
        float progress = 0.0f;
        int action = 0;  // 1 = buy washer, 2 = take washer from trunk
        const char* promptText = "";
        std::string subText;

        if (!inVehicle && EntityUsable(ped)) {
            const Vector3 ppos = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
            const bool handsFree = PLAYER::IS_PLAYER_FREE_AIMING(0) == FALSE && PED::IS_PED_SHOOTING(ped) == FALSE;

            if (!g_hasWasher) {
                if (now - g_lastStoreScan >= 500) {
                    g_lastStoreScan = now;
                    std::string nm;
                    g_storeNear = FindNearbyStoreProp(ppos, g_cfg.storeRadius, &nm);
                    if (g_storeNear && nm != g_storeName) {
                        g_storeName = nm;
                        char l[220];
                        std::snprintf(l, sizeof(l), "SelfCarWash: near store counter prop '%s' (within %.1f m)", nm.c_str(), g_cfg.storeRadius);
                        logLine(l);
                    } else if (!g_storeNear) {
                        g_storeName.clear();
                    }
                }
                if (g_storeNear && handsFree && !g_waitARelease) {
                    action = 1;
                    promptVisible = true;
                    promptText = "Buy Portable Pressure Washer";
                    if (!g_storeName.empty()) subText = "Store counter: " + g_storeName;
                }
            } else if (EntityUsable(g_trunkWasher)) {
                // Step 2: the washer unit is out behind the trunk - hold A near it to pick it up.
                const Vector3 wpos = ENTITY::GET_ENTITY_COORDS(g_trunkWasher, TRUE);
                const float dw = Dist3D(ppos, wpos);
                if (dw <= 3.0f && handsFree && !g_waitARelease) {
                    action = 3;
                    promptVisible = true;
                    promptText = "Use Pressure Washer";
                    subText = "Pressure washer taken out of the trunk";
                }
            } else if (EntityUsable(g_lastVehicle)) {
                const Vector3 vpos = ENTITY::GET_ENTITY_COORDS(g_lastVehicle, TRUE);
                const float d = Dist3D(ppos, vpos);
                const bool combat = PED::IS_PED_IN_COMBAT(ped, Entity{}) != FALSE;
                const bool ownedVeh = !g_cfg.requireOwnedVehicle || IsRegisteredOwnedVehicle(g_lastVehicle);
                if (!ownedVeh && d <= g_cfg.carRadius) {
                    static Entity lastDenied{};
                    if (!(lastDenied == g_lastVehicle)) {
                        lastDenied = g_lastVehicle;
                        char dl[280];
                        std::snprintf(dl, sizeof(dl), "SelfCarWash: near last vehicle 0x%016llX but it is not registered/owned (stolen=%d parked=%d unclaimed=%d) - no washer prompt",
                                      (unsigned long long)g_lastVehicle.a, (int)(VEHICLE::IS_VEHICLE_STOLEN(g_lastVehicle) != FALSE),
                                      (int)(vh::invoke<BOOL>(0x37092468DD860B52ull, g_lastVehicle) != FALSE),
                                      (int)(vh::invoke<BOOL>(0x55884961C95B8932ull, g_lastVehicle) != FALSE));
                        logLine(dl);
                    }
                }
                if (d <= g_cfg.carRadius && ownedVeh && !combat && handsFree && !g_waitARelease) {
                    action = 2;
                    promptVisible = true;
                    promptText = "Take Out Pressure Washer";
                    subText = "Trunk of your registered vehicle";
                }
            }
        }

        // GTA VI-style hold prompt: 0.65 s smooth fill while A is held, smooth decay on release, controls disabled
        // while the prompt is up so holding A does not make the character jump/sprint.
        {
            static float viHoldProgress = 0.0f;
            float ft = MISC::GET_FRAME_TIME();
            if (!(ft > 0.0f) || ft > 0.1f) ft = 0.016f;
            if (promptVisible) {
                PAD::DISABLE_CONTROL_ACTION(0, 201, TRUE);   // INPUT_FRONTEND_ACCEPT
                PAD::DISABLE_CONTROL_ACTION(0, 22, TRUE);    // INPUT_JUMP
                PAD::DISABLE_CONTROL_ACTION(0, 21, TRUE);    // INPUT_SPRINT
                if (holdKeyDown) {
                    viHoldProgress += ft / 0.65f;
                    if (viHoldProgress >= 1.0f) {
                        viHoldProgress = 0.0f;
                        g_waitARelease = true;
                        g_promptPulseUntil = now + 260;
                        logLine("SelfCarWash: VI hold prompt complete (A held 0.65 s)");
                        if (action == 1) TryBuyWasher(ped);
                        else if (action == 2) SpawnTrunkWasher(ped, g_lastVehicle);
                        else if (action == 3) PickupTrunkWasher(ped);
                        promptVisible = false;
                    }
                } else {
                    viHoldProgress -= ft * 3.0f;
                    if (viHoldProgress < 0.0f) viHoldProgress = 0.0f;
                }
                progress = viHoldProgress;
            } else {
                viHoldProgress = 0.0f;
            }
            if (promptVisible && !g_holdingWand) {
                DrawVIHoldPrompt(promptText, progress, now < g_promptPulseUntil, padAReal ? 'A' : 'E');
            }
        }
        DrawStatus();
        DrawPtfxBanner();

        WAIT(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        g_module = module;
        scriptRegister(module, ScriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        scriptUnregister(module);
    }
    return TRUE;
}
