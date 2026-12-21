// Bodyguards+ - a standalone bodyguard squad addon for stock Kerosene.
//
// Kerosene's own Bodyguards page is core code and an addon cannot hook into it. This addon is therefore a
// self-contained squad manager with its own guards, its own native calls and its own settings; it does not touch
// core Kerosene or the core Bodyguards feature. Use one or the other, not both at once.
//
// Everything that may wait (model requests, ped creation) runs in a post_job on Kerosene's worker
// fiber. The tick only issues tasks and reads state, throttled to 4 Hz, and every native goes through the SEH
// guard in `gd` plus the addon-level kill switch (Diagnostics page).
//
// Settings live in settings.ini, guard handles to reclaim after a plugin reload in state.ini, both in the addon
// data folder Kerosene hands us (mods\Kerosene\addons\io.github.atatotata.bodyguardsplus\).
#define NOMINMAX
#include "kerosene_addon.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "nativecaller.h"  // ViceHook SDK: vh::invoke, WAIT, spawnPed (fallback only)

namespace {

using std::string;
using std::vector;

const KeroseneApiV1* g_api = nullptr;
void* g_ctx = nullptr;
string g_dir;  // addon data folder, ends with a backslash

// ---------------------------------------------------------------------------------------------------------------
// strings, logging, files, ini
// ---------------------------------------------------------------------------------------------------------------

string fmt(const char* f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

void klog(int level, const char* f, ...) {
    if (!g_api) return;
    char buf[512];
    va_list ap;
    va_start(ap, f);
    vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    g_api->log(g_ctx, level, buf);
}

void knote(const char* f, ...) {
    if (!g_api) return;
    char buf[512];
    va_list ap;
    va_start(ap, f);
    vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    g_api->notify(g_ctx, buf);
}

std::wstring widen(const string& s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}

bool readFile(const string& path, string& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, widen(path).c_str(), L"rb") != 0 || !f) return false;
    char buf[4096];
    size_t n;
    out.clear();
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return true;
}

bool writeFile(const string& path, const string& data) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, widen(path).c_str(), L"wb") != 0 || !f) return false;
    const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    return ok;
}

// A tiny INI: one `key=value` per line, `;`/`#` comments, no sections. Enough for our two files.
struct Ini {
    vector<std::pair<string, string>> kv;

    void load(const string& path) {
        kv.clear();
        string text;
        if (!readFile(path, text)) return;
        size_t pos = 0;
        while (pos <= text.size()) {
            size_t nl = text.find('\n', pos);
            if (nl == string::npos) nl = text.size();
            string line = text.substr(pos, nl - pos);
            pos = nl + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
            while (!line.empty() && (line[0] == ' ' || line[0] == '\t')) line.erase(line.begin());
            if (line.empty() || line[0] == ';' || line[0] == '#') continue;
            const size_t eq = line.find('=');
            if (eq == string::npos) continue;
            string k = line.substr(0, eq), v = line.substr(eq + 1);
            while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
            while (!v.empty() && (v[0] == ' ' || v[0] == '\t')) v.erase(v.begin());
            set(k, v);
        }
    }
    const string* find(const string& key) const {
        for (const auto& p : kv)
            if (p.first == key) return &p.second;
        return nullptr;
    }
    string get(const string& key, const string& def = "") const {
        const string* v = find(key);
        return v ? *v : def;
    }
    int geti(const string& key, int def) const {
        const string* v = find(key);
        if (!v || v->empty()) return def;
        return atoi(v->c_str());
    }
    float getf(const string& key, float def) const {
        const string* v = find(key);
        if (!v || v->empty()) return def;
        return float(atof(v->c_str()));
    }
    void set(const string& key, const string& val) {
        for (auto& p : kv)
            if (p.first == key) {
                p.second = val;
                return;
            }
        kv.push_back({key, val});
    }
    void seti(const string& key, int v) { set(key, fmt("%d", v)); }
    void setf(const string& key, float v) { set(key, fmt("%.3f", v)); }
    bool save(const string& path) const {
        string text = "; Bodyguards+ (kerosene-addon-bodyguards) - written by the addon\n";
        for (const auto& p : kv) text += p.first + "=" + p.second + "\n";
        return writeFile(path, text);
    }
};

// ---------------------------------------------------------------------------------------------------------------
// native ids (ViceHook SDK, game build 1794606036). Every one goes through gd::ncall below.
// ---------------------------------------------------------------------------------------------------------------
enum : uint64_t {
    N_PLAYER_PED = 0x6471F11FF69D8A77ull,
    N_FREE_AIM = 0xF47CF152597E83EEull,
    N_LOCK_TARGET = 0x6637598F5199C222ull,
    N_NEARBY_PEDS = 0x8173B594DC070A03ull,
    N_CLOSEST_PED = 0x58807E9B3CC54789ull,
    N_IS_SHOOTING = 0x32F80E5ECB9E97D7ull,
    N_IN_COMBAT = 0x9959D871B7A60E03ull,
    N_REL_GROUP = 0x9D26A0FB82422FB7ull,
    N_SET_REL_GROUP = 0x7D62226D37F58B53ull,
    N_REL_DEFAULT = 0xE84E1C71BD022F0Full,
    N_SET_REL_DEFAULT = 0xAE786617524C0DF9ull,
    N_GROUP_OF = 0x4B18598A0E9D1ECCull,
    N_GROUP_MEMBER = 0xCB98EE6E644FE1C7ull,
    N_JOIN_GROUP = 0x9A24CE4A60CB7F01ull,
    N_LEAVE_GROUP = 0x04EB943D128BFF80ull,
    N_GROUP_TELEPORT = 0x4C0DB9B8D1D0BDBFull,
    N_IN_ANY_VEH = 0xE2DA35F466854298ull,
    N_VEH_USING = 0xE5D157829F6B52FEull,
    N_INTO_VEH = 0x61E3F9C208A4F29Dull,
    N_PED_IN_SEAT = 0x8F49AC9944BF22DDull,
    N_SEAT_FREE = 0x355B131B1FAD3E4Eull,
    N_LEAVE_VEH = 0xC090DDB8AFB2AB20ull,
    N_TASK_COMBAT = 0xF8453B7B0E991B7Bull,
    N_TASK_FOLLOW = 0xCA847381CFB51BD1ull,
    N_TASK_STAND = 0x126CE6A66E641EC1ull,
    N_TASK_GO = 0x8705C177A43BB734ull,
    N_TASK_FACE = 0xF53C7A8EE2256CF5ull,
    N_TASK_CLIMB = 0xBCAEED0E7626033Dull,
    N_BLOCK_EVENTS = 0x9268240B607556B2ull,
    N_KEEP_TASK = 0xF043FD1068E2C789ull,
    N_ACCURACY = 0xE2B62149851047A3ull,
    N_SHOOT_RATE = 0x66F8AD239EB25FDDull,
    N_COMBAT_ATTR = 0xF86A1FE660886B8Cull,
    N_COMBAT_FLOAT = 0xBE1267E300BE4B4Eull,
    N_COMBAT_MOVE = 0x65042FA8B2635EFFull,
    N_COMBAT_RANGE = 0x4DC1B684C39F98B8ull,
    N_COMBAT_ABILITY = 0xC94D0257389DD3F2ull,
    N_TARGET_LOSS = 0x67DC25B5F8FC46F8ull,
    N_HAS_WEAPON = 0x770BD74372134FD0ull,
    N_HELD_WEAPON = 0xA8FED2547BDA3A0Full,
    N_SET_WEAPON = 0xAB6883F352096D4Dull,
    N_GIVE_COLLECTION = 0x338DA2FB7665FB50ull,
    N_REMOVE_WEAPONS_OF_TYPE = 0xEA2BB98924C11E6Cull,  // _REMOVE_PED_WEAPONS_OF_TYPE(ped, carry class 1..3)
    N_REGISTER_TARGET = 0x05CB045DD0DA2651ull,
    N_CUR_TARGET = 0x6BFF5F4A3299015Dull,
    N_FACING = 0xF5ABA55C28E9B624ull,
    N_CLEAR_DEFAREA = 0xEF8BAF568B2B1FD7ull,
    N_REMOVE_TARGET = 0xC2735C01B8F8163Dull,
    N_CAN_RAGDOLL = 0xA95AB1D54ED7C88Full,
    N_RAGDOLL_IMPACT = 0x16F545DA2066C11Aull,
    N_RAGDOLL_BLOCK = 0x988D727BD996A138ull,
    N_KNOCKED_VEH = 0xE4B883B7859ACA96ull,
    N_GROUND_Z = 0x9CE61954D5D63565ull,
    N_REQUEST_MODEL = 0x9DB903CF05D701C5ull,
    N_MODEL_LOADED = 0x622A2E49ED7C4747ull,
    N_MODEL_UNNEEDED = 0xD742B065B5269106ull,
    N_IS_MODEL_PED = 0x292E82253C0F6216ull,
    N_SET_HEALTH = 0x742054EA53D89812ull,
    N_SET_MAX_HEALTH = 0xB0CBE62C0A09C873ull,
    N_ENTITY_HEALTH = 0x158C3F087DC97878ull,
    N_ENTITY_MAX_HEALTH = 0x92E8F3C3EA28A89Full,
    N_SET_INVINCIBLE = 0x3BD903475A3C78C9ull,
    N_CAN_DAMAGE_BY_REL = 0x79B61FEAF10E504Eull,
    N_DAMAGED_BY_ANY_PED = 0xD2AD278166CB163Bull,
    N_DAMAGED_BY_ENTITY = 0xEEBC537984918413ull,
    N_CLEAR_DAMAGE = 0xB23102F044E65382ull,
    N_MISSION_ENTITY = 0xF7D1A79123E63D77ull,
    N_OFFSET = 0x4F1ED7B7E7660CD7ull,
    N_SPEED = 0x5ACC207E04945AEFull,
    N_HEIGHT_AG = 0x5F709C16F2C4A451ull,
    N_IN_WATER = 0x53BB98DC221A3EDAull,
    N_SWIMMING = 0xED6A4B3D621CD89Cull,
    N_CLIMBING = 0xB74019DCAC1734B0ull,
    N_VAULTING = 0x0A8CF4A1EE838F2Eull,
    N_SET_HEADING = 0xBA3B9AE430D463F9ull,
    N_GET_HEADING = 0x91D0AAF83DCF226Aull,
    N_COORDS = 0x6C660BB25792A0F9ull,
    N_SET_COORDS = 0xF9F5FD94F97BC258ull,
    N_EXISTS = 0xD1F0E9882BD42914ull,
    N_DELETE_PED = 0x066C9A3A33F10EBFull,
    N_MODEL_OF = 0x6DEF2C9A2589560Cull,
    N_IS_PED = 0xD225B15A307E896Eull,
    N_IS_PLAYER = 0x73934974EDACB3CBull,
    N_RAGDOLL = 0xA7E3A4AAB81B1688ull,
    N_FALLING = 0x0E3B205C046D5EFDull,
    N_REL_BETWEEN = 0xF1508EDE145A52C5ull,
    N_IS_DEAD = 0x18AFB44582A4E077ull,
    N_LAW = 0x0E8BD0B87E6522A1ull,
    N_CLEAR_TASKS = 0xE9500D321E10C3EDull,
    N_CLEAR_TASKS_IMM = 0x834CDF67555CB075ull,
    N_FLEEING = 0xC7E07B7D44331FF4ull,
    N_SHAPE_START = 0x5CE1AA79C886F927ull,
    N_SHAPE_RESULT = 0xAEF704E212175383ull,
    N_INTERIOR = 0xA89B909E4BE89767ull,
    N_VALID_INTERIOR = 0xA6086093FE83E4CEull,
    N_ROOM_KEY = 0x14AD5039F891B91Full,
    N_INTERIOR_SCENE = 0xAF04EFE13F20E9E6ull,
    N_WANTED = 0xF6740262543ACD06ull,
    N_SET_VISIBLE = 0x37B27ED0E86B4B03ull,
    N_CAN_CLIMB = 0xF706C3B3DB512D59ull,
    N_CAN_VAULT = 0x057706287F9B98BBull,
};

namespace gd {

bool g_kill = false;  // addon-level kill switch: no native is called while this is set
bool g_losFaulted = false;

struct OffEntry {
    uint64_t id;
};
OffEntry g_offs[256];
int g_offCount = 0;

bool off(uint64_t id) {
    if (g_kill) return true;
    for (int i = 0; i < g_offCount; ++i)
        if (g_offs[i].id == id) return true;
    return false;
}

void markOff(uint64_t id, const char* name) {
    for (int i = 0; i < g_offCount; ++i)
        if (g_offs[i].id == id) return;
    if (g_offCount < int(sizeof g_offs / sizeof g_offs[0])) g_offs[g_offCount++].id = id;
    if (name && name[0])
        klog(1, "native %s (0x%016llX) faulted: off for this session", name, (unsigned long long)id);
    else
        klog(1, "native 0x%016llX faulted: off for this session", (unsigned long long)id);
}

#define GUARD_NATIVE 1

template <class R, class... A>
R ncall(uint64_t id, const char* name, A... a) {
    if (off(id)) return R{};
#if GUARD_NATIVE
    __try {
        return vh::invoke<R>(id, a...);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        markOff(id, name);
        return R{};
    }
#else
    return vh::invoke<R>(id, a...);
#endif
}

template <class... A>
void ncallv(uint64_t id, const char* name, A... a) {
    if (off(id)) return;
#if GUARD_NATIVE
    __try {
        vh::invoke<void>(id, a...);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        markOff(id, name);
    }
#else
    vh::invoke<void>(id, a...);
#endif
}

}  // namespace gd

using gd::ncall;
using gd::ncallv;

void killSwitch(bool on) {
    gd::g_kill = on;
    gd::g_losFaulted = false;
    klog(0, "kill switch %s", on ? "on: no more natives" : "off");
}

void resetFaults() {
    gd::g_offCount = 0;
    gd::g_losFaulted = false;
    klog(0, "native fault list cleared");
}

// ---------------------------------------------------------------------------------------------------------------
// hashing (the game's name hash and 64-bit model key) - needed for weapons, sides and peds
// ---------------------------------------------------------------------------------------------------------------

uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (const char* p = s; p && *p; ++p) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
        h += uint32_t(uint8_t(c));
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

uint64_t rotl64(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
uint64_t fmix64(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ull;
    k ^= k >> 33;
    return k;
}
// MurmurHash3_x64_128, seed 0, low 64 bits - the game's model keys (verified: player_story000_00 = 0x6B13B6B43F959856).
uint64_t modelKey(const string& name) {
    string n = name;
    for (char& c : n)
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
    const uint8_t* data = reinterpret_cast<const uint8_t*>(n.data());
    const int len = int(n.size());
    const int nblocks = len / 16;
    uint64_t h1 = 0, h2 = 0;
    const uint64_t c1 = 0x87c37b91114253d5ull, c2 = 0x4cf5ad432745937full;
    for (int i = 0; i < nblocks; ++i) {
        uint64_t k1, k2;
        memcpy(&k1, data + i * 16, 8);
        memcpy(&k2, data + i * 16 + 8, 8);
        k1 *= c1;
        k1 = rotl64(k1, 31);
        k1 *= c2;
        h1 ^= k1;
        h1 = rotl64(h1, 27);
        h1 += h2;
        h1 = h1 * 5 + 0x52dce729;
        k2 *= c2;
        k2 = rotl64(k2, 33);
        k2 *= c1;
        h2 ^= k2;
        h2 = rotl64(h2, 31);
        h2 += h1;
        h2 = h2 * 5 + 0x38495ab5;
    }
    const uint8_t* tail = data + nblocks * 16;
    uint64_t k1 = 0, k2 = 0;
    switch (len & 15) {
        case 15: k2 ^= uint64_t(tail[14]) << 48; [[fallthrough]];
        case 14: k2 ^= uint64_t(tail[13]) << 40; [[fallthrough]];
        case 13: k2 ^= uint64_t(tail[12]) << 32; [[fallthrough]];
        case 12: k2 ^= uint64_t(tail[11]) << 24; [[fallthrough]];
        case 11: k2 ^= uint64_t(tail[10]) << 16; [[fallthrough]];
        case 10: k2 ^= uint64_t(tail[9]) << 8; [[fallthrough]];
        case 9:
            k2 ^= uint64_t(tail[8]);
            k2 *= c2;
            k2 = rotl64(k2, 33);
            k2 *= c1;
            h2 ^= k2;
            [[fallthrough]];
        case 8: k1 ^= uint64_t(tail[7]) << 56; [[fallthrough]];
        case 7: k1 ^= uint64_t(tail[6]) << 48; [[fallthrough]];
        case 6: k1 ^= uint64_t(tail[5]) << 40; [[fallthrough]];
        case 5: k1 ^= uint64_t(tail[4]) << 32; [[fallthrough]];
        case 4: k1 ^= uint64_t(tail[3]) << 24; [[fallthrough]];
        case 3: k1 ^= uint64_t(tail[2]) << 16; [[fallthrough]];
        case 2: k1 ^= uint64_t(tail[1]) << 8; [[fallthrough]];
        case 1:
            k1 ^= uint64_t(tail[0]);
            k1 *= c1;
            k1 = rotl64(k1, 31);
            k1 *= c2;
            h1 ^= k1;
            break;
        default: break;
    }
    h1 ^= uint64_t(len);
    h2 ^= uint64_t(len);
    h1 += h2;
    h2 += h1;
    h1 = fmix64(h1);
    h2 = fmix64(h2);
    h1 += h2;
    return h1;
}

// ---------------------------------------------------------------------------------------------------------------
// geometry helpers
// ---------------------------------------------------------------------------------------------------------------

Vector3 v3(float x, float y, float z) {
    Vector3 v{};
    v.x = x;
    v.y = y;
    v.z = z;
    return v;
}
float dist(const Vector3& a, const Vector3& b) {
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
float dist2d(const Vector3& a, const Vector3& b) {
    const float dx = a.x - b.x, dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

bool same(const Entity& a, const Entity& b) { return a.a == b.a && a.b == b.b; }

bool isPed(const Entity& e) {
    return e.valid() && ncall<bool>(N_EXISTS, "DOES_ENTITY_EXIST", e) &&
           ncall<bool>(N_IS_PED, "IS_ENTITY_A_PED", e);
}
bool alive(const Entity& e) {
    return isPed(e) && !ncall<bool>(N_IS_DEAD, "IS_ENTITY_DEAD", e);
}
Vector3 coords(const Entity& e) { return ncall<Vector3>(N_COORDS, "GET_ENTITY_COORDS", e, 0); }
float heading(const Entity& e) { return ncall<float>(N_GET_HEADING, "GET_ENTITY_HEADING", e); }
float speed(const Entity& e) { return ncall<float>(N_SPEED, "GET_ENTITY_SPEED", e); }
int health(const Entity& e) { return ncall<int>(N_ENTITY_HEALTH, "GET_ENTITY_HEALTH", e); }
bool inWater(const Entity& e) {
    return ncall<bool>(N_IN_WATER, "IS_ENTITY_IN_WATER", e) || ncall<bool>(N_SWIMMING, "IS_PED_SWIMMING", e);
}
bool groundZ(const Vector3& at, float& out) {
    alignas(16) float found[4] = {0, 0, 0, 0};
    alignas(16) float normal[4] = {0, 0, 0, 0};
    Vector3 from = at;
    from.z = 1000.f;
    if (!ncall<bool>(N_GROUND_Z, "GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD", from, reinterpret_cast<Any>(found),
                     reinterpret_cast<Any>(normal)))
        return false;
    if (!std::isfinite(found[0])) return false;
    out = found[0];
    return true;
}

Entity playerPed() { return ncall<Entity>(N_PLAYER_PED, "PLAYER_PED_ID"); }

// ---------------------------------------------------------------------------------------------------------------
// settings
// ---------------------------------------------------------------------------------------------------------------

constexpr int kMax = 7;
constexpr float kCatchUp = 30.f, kThreatRadius = 70.f;
constexpr float kLineClear = 0.9f, kStep = 2.2f;
constexpr int kTurnsToBanish = 3;
constexpr int kGangCombatRange = 20;
constexpr float kPursueTimeout = 30.f, kPursueStall = 6.f, kPursueLogGap = 5.f;
constexpr float kPursueRetryAfter = 2.f, kPursueNoCombatAfter = 6.f;
constexpr float kPursueCooldown = 30.f, kPursueCooldown2 = 90.f, kPursueCooldown3 = 300.f;
constexpr int kDefaultWeaponSet = 1;
constexpr int kWeaponNone = -1;
constexpr int kWeaponMelee = 100;
constexpr int kPursueMemo = 32;
constexpr int kKindGang = 1, kKindHostile = 2;

int g_preset = 0;
int g_weapon = kDefaultWeaponSet;
int g_health = 1;
int g_count = 2;
int g_spacing = 1;
bool g_defend = true, g_assist = true, g_ride = true, g_keep = true, g_hold = false;
bool g_espAssault = false;     // new option: off
bool g_gangPursue = false;     // new option: off
bool g_hostilePursue = false;  // new option: off
int g_gangTargets = 0, g_gangPoint = kMax;  // 0 hated gang, 1 threatening, 2 by gang label
float g_gangRadius = 80.f;
int g_station = 0;  // off
int g_stationPatrol = 2;
float g_stationRadius = 6.f, g_stationLeash = 25.f;
int g_climb = 0;  // off
int g_drop = 0, g_avoidWater = 1, g_climbGiveup = 4;

const char* const kHealthNames[] = {"Normal", "Tough (2x)", "Tank (4x)", "Invincible"};
const char* const kSpacingNames[] = {"Tight", "Normal", "Loose", "Wide"};
const float kSpacingScales[] = {0.6f, 1.f, 1.6f, 2.4f};
float spacingScale() { return kSpacingScales[g_spacing < 0 ? 0 : g_spacing > 3 ? 3 : g_spacing]; }
float spaced(float d) { return d * spacingScale(); }

const float kSlots[kMax][2] = {{-1.4f, -1.2f}, {1.4f, -1.2f}, {-2.4f, -2.6f}, {2.4f, -2.6f},
                               {0.f, -3.0f},   {-3.4f, -0.2f}, {3.4f, -0.2f}};
Vector3 slotOffset(int slot) {
    const float s = spacingScale();
    float x = kSlots[slot % kMax][0] * s, y = kSlots[slot % kMax][1] * s;
    const float len = std::sqrt(x * x + y * y);
    if (len < 1.2f) {
        if (len < 0.001f)
            y = -1.2f;
        else {
            x *= 1.2f / len;
            y *= 1.2f / len;
        }
    }
    return v3(x, y, 0.f);
}
Vector3 slotPos(const Entity& around, int slot) {
    Vector3 p = coords(around);
    Vector3 off = ncall<Vector3>(N_OFFSET, "GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS", around, slotOffset(slot));
    float z = p.z;
    if (groundZ(off, z) && std::fabs(z - p.z) < 2.5f) off.z = z;
    else off.z = p.z;
    return off;
}

int maxHealth() {
    switch (g_health) {
        case 0: return 200;
        case 2: return 800;
        case 3: return 200;
        default: return 400;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// presets and combat style
// ---------------------------------------------------------------------------------------------------------------

struct Preset {
    const char* label;
    const char* models[3];
};
const Preset kPresets[] = {
    {"Private Security", {"s_m_x_aa_privatesecurityhighend_00", "s_m_x_aa_privatesecurityhigh_00", nullptr}},
    {"Elite Coast Guard",
     {"s_m_x_aa_elitecoastguardheavy_00", "s_m_x_aa_elitecoastguardlight_00", "s_m_x_aa_elitecoastguard_00"}},
    {"Penthouse Security", {"g_m_m_penthouse_security_00", "g_m_m_penthouse_security_01", nullptr}},
    {"Bouncers", {"s_m_m_aa_bouncerhigh_00", "s_m_x_aa_bouncerlow_00", nullptr}},
    {"Guardia", {"g_m_m_guardia_grd_00", "g_m_m_guardia_00", "g_f_m_guardia_00"}},
    {"Hitman", {"cs_the_hitman", "cs_hitman", nullptr}},
    {"Valentina's Bodyguard", {"cs_valentinabodyguard", nullptr, nullptr}},
    {"Female Security",
     {"s_f_x_aa_privatesecurityhighend_00", "s_f_x_di_privatesecurity_00", "s_f_x_aa_securityguard_00"}},
};
const int kPresetCount = int(sizeof kPresets / sizeof kPresets[0]);

// Combat attribute and float ids are the game's own enum values, hardcoded from the build data for build
// 1794606036 (the ids the core build table reads out of the executable). They are not build-independent; an
// unverified id is harmless because every native call is fault-guarded and an unknown attribute is ignored.
struct FlagId {
    int id;
    bool on;
};
struct FloatId {
    int id;
    float v;
};
struct Style {
    int ability, movement, range, targetLoss;
    const FlagId* flags;
    int nflags;
    const FloatId* floats;
    int nfloats;
};

// Stand and shoot: no flee decision, no cover, no charge, no chase, no backing off, no flinching.
const FlagId kStandFlags[] = {
    {7, true},   {43, true},  {38, true},  {42, true},  {48, true},  {50, true},  {54, true},  {23, true},
    {115, true}, {75, true},  {61, true},  {127, true}, {113, true}, {8, false},  {15, false}, {16, false},
    {17, false}, {19, false}, {25, false}, {64, false}, {65, false}, {76, false}, {78, false}, {80, false},
    {90, false}, {96, false}, {102, false}, {122, false}, {123, false}, {124, false}, {144, false}, {145, false},
    {161, false}, {13, false}, {22, false},
};
const FloatId kStandFloats[] = {
    {8, 0.f},   {7, 0.f},   {69, 0.f},   {12, 0.f}, {44, 0.f},
    {48, -1.f}, {50, -1.f}, {55, 250.f}, {30, 100.f}, {61, 100000.f}, {62, 100000.f},
};
// The chase variant of standAndFight: advance and chase on foot, engage from closer.
const FlagId kChaseFlags[] = {
    {7, true},   {43, true},  {38, true},  {42, true},  {48, true},  {50, true},  {54, true},  {23, true},
    {115, true}, {75, true},  {61, true},  {127, true}, {113, true}, {17, true},  {8, false},  {15, false},
    {16, false}, {19, false}, {25, false}, {64, false}, {65, false}, {76, false}, {78, false}, {80, false},
    {90, false}, {96, false}, {102, false}, {122, false}, {123, false}, {124, false}, {144, false}, {145, false},
    {161, false}, {13, false}, {22, false},
};
const FloatId kChaseFloats[] = {
    {8, 0.f},   {7, 0.f},   {69, 0.f},   {12, 0.f}, {44, 2.f},
    {48, -1.f}, {50, -1.f}, {55, 20.f},  {30, 80.f}, {61, 100000.f}, {62, 100000.f},
};
const Style kStandStyle = {2, 0, 3, 0, kStandFlags, static_cast<int>(sizeof kStandFlags / sizeof kStandFlags[0]),
                           kStandFloats, static_cast<int>(sizeof kStandFloats / sizeof kStandFloats[0])};
const Style kChaseStyle = {2, 2, 3, 0, kChaseFlags, static_cast<int>(sizeof kChaseFlags / sizeof kChaseFlags[0]),
                           kChaseFloats, static_cast<int>(sizeof kChaseFloats / sizeof kChaseFloats[0])};

void applyStyle(const Entity& e, const Style& st) {
    ncallv(N_COMBAT_ABILITY, "SET_PED_COMBAT_ABILITY", e, st.ability);
    ncallv(N_COMBAT_MOVE, "SET_PED_COMBAT_MOVEMENT", e, st.movement);
    ncallv(N_COMBAT_RANGE, "SET_PED_COMBAT_RANGE", e, st.range);
    ncallv(N_TARGET_LOSS, "SET_PED_TARGET_LOSS_RESPONSE", e, st.targetLoss);
    for (int i = 0; i < st.nflags; ++i)
        ncallv(N_COMBAT_ATTR, "SET_PED_COMBAT_ATTRIBUTES", e, st.flags[i].id, st.flags[i].on ? 1 : 0);
    for (int i = 0; i < st.nfloats; ++i)
        ncallv(N_COMBAT_FLOAT, "SET_COMBAT_FLOAT", e, st.floats[i].id, st.floats[i].v);
}

// ---------------------------------------------------------------------------------------------------------------
// weapons
// ---------------------------------------------------------------------------------------------------------------
const int kSetCount = 4;
const char* const kSetLabels[] = {"Basic", "Gunslinger", "Heavy", "Stealth"};
const char* const kSetCollections[] = {"LOADOUT_CHEAT_BASIC_WEAPONS", "LOADOUT_CHEAT_GUNSLINGER_WEAPONS",
                                       "LOADOUT_CHEAT_HEAVY_WEAPONS", "LOADOUT_CHEAT_STEALTH_WEAPONS"};
const uint32_t kSetWeapons[4][3] = {
    {0x5875B5DCu, 0xF802B279u, 0},                          // Klose K17, Pump Action Shotgun
    {0x58A6DAA2u, 0x98FD64C0u, 0x5C8D3FBBu},                // Klose K17 MCD, Duke Mustang .357, Combat SMG
    {0xE1697765u, 0xF83634D3u, 0xBD56DB74u},                // KZ-59, Combat Shotgun, Heavy Sniper
    {0xB6617F6Eu, 0x5C8D3FBBu, 0x88996B66u},                // Automatic Pistol, Combat SMG, Compact Assault Rifle
};
struct Melee {
    const char* name;
    uint32_t hash;
};
const Melee kMelee[] = {{"Machete", 0xED6E6008u},  {"Baseball Bat", 0x29E48687u}, {"Combat Knife", 0x4969611Cu},
                        {"Crowbar", 0xD39BACD9u},  {"Brass Knuckles", 0xE9578D10u}};
const int kMeleeCount = int(sizeof kMelee / sizeof kMelee[0]);

bool hasWeapon(const Entity& p, uint32_t hash) {
    return hash && ncall<bool>(N_HAS_WEAPON, "HAS_PED_GOT_WEAPON", p, hash, 0, 0);
}
uint32_t heldWeapon(const Entity& p) { return ncall<uint32_t>(N_HELD_WEAPON, "_GET_PED_CURRENT_HELD_WEAPON", p); }
void setCurrentWeapon(const Entity& p, uint32_t hash) {
    ncallv(N_SET_WEAPON, "SET_CURRENT_PED_WEAPON", p, hash, 1, 0, 0, 0, 0);
}
bool isMeleeHash(uint32_t h) {
    for (int i = 0; i < kMeleeCount; ++i)
        if (kMelee[i].hash == h) return true;
    return false;
}
int gunsHeld(const Entity& p, int set) {
    int n = 0;
    for (int i = 0; i < 3; ++i)
        if (kSetWeapons[set][i] && hasWeapon(p, kSetWeapons[set][i])) ++n;
    return n;
}
int meleeHeld(const Entity& p) {
    int n = 0;
    for (int i = 0; i < kMeleeCount; ++i)
        if (hasWeapon(p, kMelee[i].hash)) ++n;
    return n;
}
bool meleeFighter(const Entity& p) {
    const uint32_t h = heldWeapon(p);
    return isMeleeHash(h) || (h == 0 && meleeHeld(p) > 0);
}
bool hasWeaponForFight(const Entity& p) {
    if (heldWeapon(p)) return true;
    if (meleeHeld(p) > 0) return true;
    for (int s = 0; s < kSetCount; ++s)
        if (gunsHeld(p, s) > 0) return true;
    return false;
}

// Melee only: get a firearm out of the guard's hands, so the game's combat weapon pick has nothing to
// fall back to but the melee. A fresh guard of the security presets carries a firearm in its default
// inventory, and SET_CURRENT_PED_WEAPON to a melee weapon does not stick against it (0.1.3/0.1.4 field
// reports: melee guards kept switching back to firearms every few seconds). Worker fiber only (spawnJob
// and the strip job below), like the item gives: removals may wait while the game takes a weapon away.
//
// _REMOVE_PED_WEAPONS_OF_TYPE(ped, carry class) takes one carry class off the body per call (3 = long
// gun, 2 = handgun) - the same native Kerosene's own loadout apply uses to clear a kind (weapons.cpp:241,
// 387). It removes, it neither drops nor stores, and it skips weapons that have no object on the body
// (weapons.cpp:241-245), so a just-created guard's default guns may not be removable yet at spawn time:
// whatever is still held then is taken here in play instead, when it has a body object. Kerosene's
// clearKind (:373-405) is the pattern: remove by class, wait for the weapon to leave, give back anything
// not of the kind being cleared. This addon does not carry Kerosene's full weapon catalog, so "carried"
// is probed with HAS_PED_GOT_WEAPON over the set tables, the known default guns below, the melee items,
// and any hash seen held before; the class of a hash comes from the small table below (a hash not in it
// is tried as class 3, then class 2, as Kerosene's loader does for unclassified weapons).
struct KnownGun {
    uint32_t hash;
    int cls;  // 3 long gun, 2 handgun
};
const KnownGun kKnownGuns[] = {
    {0x5875B5DCu, 2},  // Klose K17 (Basic / Gunslinger collection)
    {0xF802B279u, 3},  // Pump Action Shotgun (Basic)
    {0x58A6DAA2u, 2},  // Klose K17 MCD (Gunslinger)
    {0x98FD64C0u, 2},  // Duke Mustang .357 (Gunslinger)
    {0x5C8D3FBBu, 3},  // Combat SMG (Gunslinger / Stealth)
    {0xE1697765u, 3},  // KZ-59 (Heavy)
    {0xF83634D3u, 3},  // Combat Shotgun (Heavy)
    {0xBD56DB74u, 3},  // Heavy Sniper (Heavy)
    {0xB6617F6Eu, 2},  // Automatic Pistol (Stealth)
    {0x88996B66u, 3},  // Compact Assault Rifle (Stealth)
    // Default-inventory guns seen on fresh security guards in 0.1.4 field tests (class by weapon kind):
    {0xF238661Cu, 3},  // Moreland 850 (shotgun)
    {0x298D4E30u, 3},  // Duke 556 (rifle)
    {0x7F0243FEu, 2},  // Pistol (Story Version)
};
const int kKnownGunCount = int(sizeof kKnownGuns / sizeof kKnownGuns[0]);

bool isRagdoll(const Entity& p);  // defined below; guardDownNow (below, near stripJob) gates on it

int knownGunClass(uint32_t h) {
    for (int i = 0; i < kKnownGunCount; ++i)
        if (kKnownGuns[i].hash == h) return kKnownGuns[i].cls;
    for (int s = 0; s < kSetCount; ++s)
        for (int i = 0; i < 3; ++i)
            if (kSetWeapons[s][i] == h) return 0;  // a collection gun: class unknown to us, probe below
    return 0;
}

int weaponSet();  // defined just below the helpers; the strip runs only for the Melee setting
bool giveItemViaKerosene(const Entity& p, uint32_t hash, int32_t ammo, bool equip);  // defined below

// Everything of interest on one guard right now: which probe hashes it holds. Kept deliberately cheap.
struct CarriedProbe {
    vector<uint32_t> guns;   // firearms held, from the tables and the seen-default list
    vector<uint32_t> melee;  // melee items held
};

CarriedProbe probeCarried(const Entity& p) {
    CarriedProbe c;
    for (int i = 0; i < kKnownGunCount; ++i)
        if (hasWeapon(p, kKnownGuns[i].hash)) c.guns.push_back(kKnownGuns[i].hash);
    for (int s = 0; s < kSetCount; ++s)
        for (int i = 0; i < 3; ++i) {
            const uint32_t h = kSetWeapons[s][i];
            if (h && hasWeapon(p, h) && std::find(c.guns.begin(), c.guns.end(), h) == c.guns.end())
                c.guns.push_back(h);
        }
    for (int i = 0; i < kMeleeCount; ++i)
        if (hasWeapon(p, kMelee[i].hash)) c.melee.push_back(kMelee[i].hash);
    return c;
}

// Spawn-time strip (worker fiber, inside spawnJob): remove each probed gun by its class, repeat while a
// class still holds one, and give back any melee the remove also took (via ped_give_weapon, never a raw
// give). Logs how many went and what stayed; a gun that never leaves usually has no body object yet, the
// log says so and the on-demand strip takes it in play. Returns the number of guns removed.
int removeFirearmsViaKerosene(const Entity& p) {
    if (weaponSet() != kWeaponMelee || !alive(p) || gd::off(N_REMOVE_WEAPONS_OF_TYPE)) return 0;
    const CarriedProbe baseline = probeCarried(p);  // melee held before the strip, for the give-back below
    int removed = 0;
    for (int cls = 3; cls >= 2; --cls) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            const CarriedProbe before = probeCarried(p);
            vector<uint32_t> inClass;
            for (uint32_t h : before.guns)
                if (!knownGunClass(h) || knownGunClass(h) == cls) inClass.push_back(h);
            if (inClass.empty()) break;
            ncallv(N_REMOVE_WEAPONS_OF_TYPE, "_REMOVE_PED_WEAPONS_OF_TYPE", p, cls);
            bool gone = false;
            for (int f = 0; f < 45 && !gone; ++f) {
                WAIT(0);
                if (!g_api) return removed;
                for (uint32_t h : inClass)
                    if (!hasWeapon(p, h)) gone = true;
            }
            if (!gone) break;  // nothing left the inventory for this class: stop, do not loop
            for (uint32_t h : inClass)
                if (!hasWeapon(p, h)) ++removed;
        }
    }
    if (!g_api) return removed;
    // Give back any melee a class remove also took (the give-back Kerosene's clearKind does at
    // weapons.cpp:398-406): baseline melee that is no longer held. Through ped_give_weapon only.
    for (uint32_t h : baseline.melee) {
        if (!g_api) break;
        if (!hasWeapon(p, h)) giveItemViaKerosene(p, h, 1, false);
    }
    return removed;
}


// Item gives only through Kerosene's World API ped_give_weapon, never a raw native call from this addon:
// the per-item async give needs a complete 48-byte item block whose type token is a game-internal value an
// addon cannot build, and an incomplete block crashed the game on its own thread (12/19 diag run: the last
// log line was the give; an incomplete block made the game process it and crash). ped_give_weapon waits on
// the game's async task, so it is worker-fiber only (KEROSENE_WRONG_FIBER elsewhere) and returns
// KEROSENE_BAD_HANDLE for a ped that is not in the addon's own lists. The fork's api_ped_give_weapon accepts
// a living ped in the caller's World API lists OR its ABI 1.2 `spawned` list, so guards just made by
// spawn_ped in spawnJob (this addon runs in its own post_job there, worker fiber) can be given items. A
// Kerosene that refuses spawned guards, and a guard reclaimed from state.ini (never in the spawned list),
// gets KEROSENE_BAD_HANDLE: that is expected, collection-only.
bool g_itemsRefused = false;  // a BAD_HANDLE told us this Kerosene will not give items to spawned guards

// Give one weapon through Kerosene's ped_give_weapon. Worker fiber only; the caller re-checks g_api after
// any WAIT before calling this. Returns true when the give landed (KEROSENE_OK, so HAS_PED_GOT_WEAPON holds).
// On KEROSENE_BAD_HANDLE it latches g_itemsRefused and logs once, so every later guard takes the collection
// path without a call; on stock Kerosene (no ped_give_weapon field) it returns false without trying.
bool giveItemViaKerosene(const Entity& p, uint32_t hash, int32_t ammo, bool equip) {
    if (g_itemsRefused || !g_api || !KEROSENE_API_HAS(g_api, ped_give_weapon) || !hash || !p.valid()) return false;
    const KeroHandle h{p.a, p.b};
    const int32_t rc = g_api->ped_give_weapon(g_ctx, h, hash, ammo > 0 ? ammo : 1, equip ? 1 : 0);
    if (rc == KEROSENE_OK) return true;
    if (rc == KEROSENE_BAD_HANDLE) {
        g_itemsRefused = true;
        klog(1, "items: this Kerosene refuses item gives for spawned guards; collection only");
    } else if (rc != KEROSENE_NOT_ACTIVE && rc != KEROSENE_WRONG_FIBER) {
        klog(1, "items: give %08X rc=%d", unsigned(hash), int(rc));
    }
    return false;
}

int weaponSet() {
    if (g_weapon == kWeaponNone || g_weapon == kWeaponMelee) return g_weapon;
    if (g_weapon < 0 || g_weapon >= kSetCount) return kDefaultWeaponSet;
    return g_weapon;
}

// Collection gives only (see the note above). Never waits.
void armNow(Entity p) {
    if (!alive(p)) return;
    const int set = weaponSet();
    if (set == kWeaponNone) {
        if (!hasWeaponForFight(p)) {
            // Own Weapons with nothing held: fall back to the default set so a fresh guard is not unarmed.
            ncallv(N_GIVE_COLLECTION, "GIVE_WEAPON_COLLECTION", p, joaat(kSetCollections[kDefaultWeaponSet]),
                   joaat("loadout"));
            const uint32_t pick = kSetWeapons[kDefaultWeaponSet][0];
            if (pick) setCurrentWeapon(p, pick);
        }
        return;
    }
    if (set == kWeaponMelee) {
        // Item gives happen in spawnJob (worker fiber); here, on whichever fiber: a guard that already
        // holds a melee weapon keeps it. Otherwise the melee combat style below is all it gets (fists).
        uint32_t pick = 0;
        if (hasWeapon(p, kMelee[0].hash)) pick = kMelee[0].hash;
        else if (hasWeapon(p, kMelee[1].hash)) pick = kMelee[1].hash;
        else
            for (int i = 2; i < kMeleeCount && !pick; ++i)
                if (hasWeapon(p, kMelee[i].hash)) pick = kMelee[i].hash;
        if (pick) setCurrentWeapon(p, pick);
        ncallv(N_COMBAT_ABILITY, "SET_PED_COMBAT_ABILITY", p, 2);
        ncallv(N_COMBAT_RANGE, "SET_PED_COMBAT_RANGE", p, 0);
        return;
    }
    ncallv(N_GIVE_COLLECTION, "GIVE_WEAPON_COLLECTION", p, joaat(kSetCollections[set]), joaat("loadout"));
    if (gunsHeld(p, set) > 0) {
        setCurrentWeapon(p, kSetWeapons[set][0]);
        ncallv(N_COMBAT_ABILITY, "SET_PED_COMBAT_ABILITY", p, 2);
        ncallv(N_COMBAT_RANGE, "SET_PED_COMBAT_RANGE", p, 2);
    }
}

// The item half of arming, worker fiber only (spawnJob): the melee items for the Melee setting (the first
// one equipped), or the kSetWeapons a collection give left missing for a gun set, through Kerosene's
// ped_give_weapon. Returns how many gives landed. Each give waits, so this runs inside spawnJob's per-guard
// step; g_api is re-checked before every call (a WAIT inside a give can land after shutdown cleared it).
int armItemsViaKerosene(const Entity& p) {
    if (g_itemsRefused || !g_api || !KEROSENE_API_HAS(g_api, ped_give_weapon) || !alive(p)) return 0;
    const int set = weaponSet();
    int given = 0;
    if (set == kWeaponMelee) {
        bool equipped = false;
        for (int i = 0; i < kMeleeCount; ++i) {
            if (!g_api) break;
            const uint32_t hash = kMelee[i].hash;
            if (!hash || hasWeapon(p, hash)) continue;
            if (giveItemViaKerosene(p, hash, 1, i == 0)) {
                ++given;
                if (i == 0) equipped = true;
            }
            if (g_itemsRefused) break;
        }
        if (!equipped && g_api && alive(p)) {  // first item was held or its give failed: equip the first held one
            for (int i = 0; i < kMeleeCount; ++i)
                if (hasWeapon(p, kMelee[i].hash)) {
                    setCurrentWeapon(p, kMelee[i].hash);
                    break;
                }
        }
        return given;
    }
    if (set == kWeaponNone || set < 0 || set >= kSetCount) return 0;
    for (int i = 0; i < 3; ++i) {
        if (!g_api) break;
        const uint32_t hash = kSetWeapons[set][i];
        if (!hash || hasWeapon(p, hash)) continue;
        if (giveItemViaKerosene(p, hash, 250, i == 0)) ++given;
        if (g_itemsRefused) break;
    }
    return given;
}

// ---------------------------------------------------------------------------------------------------------------
// guard bookkeeping
// ---------------------------------------------------------------------------------------------------------------

struct Guard {
    Entity ped;
    string name;
    Entity target, pursue, post, wp, ride;
    double deadAt = 0, seatSince = 0, exitSince = 0, taskedAt = 0, stuckSince = 0, leashAt = 0;
    float lastDist = 0;
    bool regrouping = false, stepping = false, banished = false;
    float stepOff = 0;
    double stepUntil = 0, stepAt = 0;
    double hurtYouAt = 0;
    int fightingYou = 0;
    vector<double> turns;
    bool firingAtYou = false;
    int afterYou = 0;
    bool pursueActive = false;
    int pursueKind = 0, pursuePhase = 0;
    double pursueAt = 0, pursueProgressAt = 0, pursueLogAt = 0, pursueFightAt = 0;
    bool pursueRetried = false, pursueProvoked = false;
    float pursueLastDist = 0;
    int pursueHp = 0;
    double pursueHurtAt = 0;
    int station = 0;  // 0 none, 1 wait, 2 patrol
    float wpDist = 0;
    int wpSlot = -1;
    double wpAt = 0, stationAt = 0, stationLogAt = 0;
    double climbAt = 0, climbEpisodeAt = 0, climbLogAt = 0, climbApplyAt = 0;
    double armAt = 0, unarmedLogAt = 0;
    bool meleeLogged = false;
    double meleeHoldAt = 0;
    uint32_t meleeHoldLoggedFor = 0;
    // Down state (0.1.8). Latched while the guard looks down; no tasking/regroup/arm/health work until it
    // dies or the latch clears (recovery rule in think()'s guard health loop).
    bool standDown = false;
    int standDownHp = 0;          // health last seen while latched (a drop restarts the stability timer)
    double standDownDropAt = 0;   // last time health dropped while latched
    int standDownClearedHp = 0;   // hp at which a stable latch was cleared: low health alone re-latches only below it
    double stripAt = 0;            // last on-demand strip queued for this guard (throttle)
    bool stripInFlight = false;    // one strip job at a time per guard
    uint32_t stripFailsHash = 0;   // a hash whose class took nothing twice: stop trying it for this guard
    int stripFails = 0;
    int climbTries = 0;
    bool climbGivenUp = false;
    Vector3 climbFrom{};
    float climbGoalDist = 0;
    bool climbHit = false;
    float climbDist = 0;
    double climbProbeAt = 0;
};

struct Foe {
    Entity ped;
    double seen = 0;
    bool ordered = false;
    double orderedAt = 0;
    bool direct = false;
};
const float kForget = 8.f, kOrderTimeout = 45.f;

struct Memo {
    Entity target, guard;
    double until = 0, lastFailure = 0;
    int failures = 0, kind = 0;
    bool squad = false, logged = false;
};

vector<Guard> g_guards;
vector<Foe> g_foes;
vector<Memo> g_memo;
double g_now = 0;
bool g_loaded = false;
double g_nextThink = 0, g_nextRegroup = 0, g_nextRegister = 0;
Entity g_player{};
Entity g_aimed{};
double g_aimedAt = 0;

// station state
bool g_stationed = false;
int g_stationMode = 0;
bool g_stationVisit = false, g_stationSkipVisit = false;
Vector3 g_entrance{};
float g_entranceHeading = 0;
bool g_haveEntrance = false;
Vector3 g_patrol[4]{};
bool g_patrolOk[4]{};
bool g_inside = false, g_insideJump = false;
Entity g_stationPlayer{};
double g_stationClearAt = 0;
struct Sample {
    Vector3 pos;
    float heading;
};
vector<Sample> g_insideSamples;

Guard* guardOf(const Entity& e) {
    for (Guard& g : g_guards)
        if (same(g.ped, e)) return &g;
    return nullptr;
}
bool isGuard(const Entity& e) { return e.valid() && guardOf(e) != nullptr; }

// -----------------------------------------------------------------------------------------------------------
// down state (proven-safe signals only)
// -----------------------------------------------------------------------------------------------------------
// 0.1.8: the two bleed-out status natives added in 0.1.6 faulted in this game build (12/21 07:37:
// 0xC0000005, then a 20 s stall and a crash) and are never called again (their ids are gone from the
// native enum above). A living guard is observed down with the pre-0.1.6 isDown-style signals instead: health at or below a
// quarter of its configured maximum (never above 100), or ragdolled with at most 100 health - the low
// health and posture of a bleed-out. The Guard::standDown latch then keeps it down: think/regroup/station/
// arm/health/strip work all skip it (see those sites) and clearTasks is never called on it.
int guardDownHp() { return std::min(100, maxHealth() / 4); }
bool guardDownNow(const Entity& p) {
    if (!alive(p)) return false;
    const int hp = health(p);
    if (hp <= guardDownHp()) return true;
    return isRagdoll(p) && hp <= 100;
}
// True when the ped is a guard that is standing down, or a ped that looks down right now. Used by the
// worker-fiber jobs (stripJob, armJob) to re-check a ped before working on it.
bool guardStandDown(const Entity& p) {
    const Guard* g = guardOf(p);
    return (g && g->standDown) || guardDownNow(p);
}
// A latched guard whose health has not dropped for this long, and that is not ragdolled, is not bleeding
// out: the latch clears (think(), guard health loop) and normal work resumes.
constexpr double kStandDownStable = 4.5;

// -----------------------------------------------------------------------------------------------------------
// on-demand melee strip (worker fiber): a Melee guard still holding a firearm H in play loses it here.
// Queueing lives in the tick (regroup); this runs in a post_job, so the remove and any give-back may
// wait. The job param packs H (hash) in the high word and the ped handle's `a` in the low word; it finds
// the guard by that handle and re-checks it is still alive and still ours before every native. The guard
// is re-found at the end (the list may have moved). Class of H: the known table, else try 3 then 2; a
// class that took nothing twice for the same hash on this guard stops being tried for it.
struct StripJobParam {
    Entity ped;
    uint32_t hash;
};
StripJobParam* g_stripParam = nullptr;  // one strip at a time, squad-wide (jobs are cheap; the throttle is per guard)

void stripJob(void* user) {
    StripJobParam* sp = static_cast<StripJobParam*>(user);
    if (!sp) return;
    // Ownership: the job owns the param from here on. The queueing side deletes it only when post_job
    // refused to enqueue it (see regroup); once queued, the job deletes it on every exit through this
    // guard, and the guard clears the squad-wide in-flight pointer only while it still points here, so a
    // stale job can never clear a newer job's throttle flag (and never use freed memory).
    struct StripDone {
        StripJobParam* sp;
        ~StripDone() {
            if (g_stripParam == sp) g_stripParam = nullptr;
            delete sp;
        }
    };
    StripDone done{sp};
    const Entity ped = sp->ped;
    const uint32_t hash = sp->hash;
    auto finish = [&](const char* how) {
        if (Guard* g = guardOf(ped)) {
            g->stripInFlight = false;
            klog(0, "melee strip: %s %s", g->name.c_str(), how);
        }
    };
    if (!g_api || !alive(ped) || !isGuard(ped) || weaponSet() != kWeaponMelee || guardStandDown(ped)) {
        if (Guard* g = guardOf(ped)) g->stripInFlight = false;
        return;
    }
    if (!hash || isMeleeHash(hash) || gd::off(N_REMOVE_WEAPONS_OF_TYPE)) {
        if (Guard* g = guardOf(ped)) g->stripInFlight = false;
        return;
    }
    if (!hasWeapon(ped, hash)) {
        // Already gone (someone else took it, or it was never carried): nothing to do.
        if (Guard* g = guardOf(ped)) g->stripInFlight = false;
        return;
    }
    const CarriedProbe baseline = probeCarried(ped);
    int firstClass = knownGunClass(hash);
    const int classes[2] = {firstClass ? firstClass : 3, firstClass ? (firstClass == 3 ? 2 : 3) : 2};
    bool removedNow = false;
    int tookClass = 0;
    for (int ci = 0; ci < 2 && !removedNow; ++ci) {
        const int cls = classes[ci];
        ncallv(N_REMOVE_WEAPONS_OF_TYPE, "_REMOVE_PED_WEAPONS_OF_TYPE", ped, cls);
        bool gone = false;
        for (int f = 0; f < 45 && !gone; ++f) {
            WAIT(0);
            if (!g_api || !alive(ped) || guardStandDown(ped)) {
                if (Guard* g = guardOf(ped)) g->stripInFlight = false;
                return;
            }
            if (!hasWeapon(ped, hash)) gone = true;
        }
        if (gone) {
            removedNow = true;
            tookClass = cls;
            break;
        }
        if (Guard* g = guardOf(ped)) {
            if (g->stripFailsHash == hash) ++g->stripFails;
            else {
                g->stripFailsHash = hash;
                g->stripFails = 1;
            }
        }
        if (ci == 0 && firstClass) break;  // a table class is definitive: one failed try is enough
    }
    if (!g_api || !alive(ped) || guardStandDown(ped)) {
        if (Guard* g = guardOf(ped)) g->stripInFlight = false;
        return;
    }
    // Give back any melee the remove also took, and put the melee back in hand if the pick changed.
    for (uint32_t h : baseline.melee) {
        if (!g_api) break;
        if (!hasWeapon(ped, h)) giveItemViaKerosene(ped, h, 1, false);
    }
    if (!g_api || !alive(ped) || guardStandDown(ped)) {
        if (Guard* g = guardOf(ped)) g->stripInFlight = false;
        return;
    }
    if (removedNow) {
        uint32_t pick = 0;
        for (int i = 0; i < kMeleeCount; ++i)
            if (hasWeapon(ped, kMelee[i].hash)) {
                pick = kMelee[i].hash;
                break;
            }
        if (pick) {
            setCurrentWeapon(ped, pick);
            ncallv(N_COMBAT_ABILITY, "SET_PED_COMBAT_ABILITY", ped, 2);
            ncallv(N_COMBAT_RANGE, "SET_PED_COMBAT_RANGE", ped, 0);
        }
        if (Guard* g = guardOf(ped)) {
            g->stripFails = 0;  // a success clears the strike for this guard
            g->stripFailsHash = 0;
        }
    }
    char buf[96];
    if (removedNow) snprintf(buf, sizeof buf, "removed %08X (class %d)", unsigned(hash), tookClass);
    else snprintf(buf, sizeof buf, "could not remove %08X (class %d took nothing)", unsigned(hash), classes[0]);
    finish(buf);
}


int aliveCount() {
    int n = 0;
    for (const Guard& g : g_guards)
        if (g.deadAt == 0 && alive(g.ped)) ++n;
    return n;
}

void saveSettings();
void saveState();
void armAllAsync(const char* why);
bool deleteGuardPed(const Entity& ped);

// ---------------------------------------------------------------------------------------------------------------
// basic ped control
// ---------------------------------------------------------------------------------------------------------------

void ignoreEvents(const Entity& p) {
    ncallv(N_BLOCK_EVENTS, "SET_BLOCKING_OF_NON_TEMPORARY_EVENTS", p, 1);
    ncallv(N_KEEP_TASK, "SET_PED_KEEP_TASK", p, 1);
}
void clearTasks(const Entity& p, bool immediate) {
    if (immediate)
        ncallv(N_CLEAR_TASKS_IMM, "CLEAR_PED_TASKS_IMMEDIATELY", p, 0, 0);
    else
        ncallv(N_CLEAR_TASKS, "CLEAR_PED_TASKS", p, 0, 0);
}
void taskFight(const Entity& p, const Entity& t) {
    ncallv(N_TASK_COMBAT, "TASK_COMBAT_PED", p, t, 0, 0, 0, 0);
}
void taskFollow(const Entity& p, const Entity& leader, const Vector3& off, float pace) {
    ncallv(N_TASK_FOLLOW, "TASK_FOLLOW_TO_OFFSET_OF_ENTITY", p, leader, off, pace, -1, 0.75f, 1, 0, 0, 0, 0);
}
void taskStand(const Entity& p) { ncallv(N_TASK_STAND, "TASK_STAND_STILL", p, -1); }
void taskGo(const Entity& p, const Vector3& to, float pace) {
    ncallv(N_TASK_GO, "TASK_GO_TO_COORD_ANY_MEANS", p, to, pace, Entity{}, 0, 0, 0.f);
}
void taskFace(const Entity& p, const Vector3& at) { ncallv(N_TASK_FACE, "TASK_TURN_PED_TO_FACE_COORD", p, at, 0); }
void taskClimb(const Entity& p) { ncallv(N_TASK_CLIMB, "TASK_CLIMB", p, 0); }
void registerTarget(const Entity& p, const Entity& t) { ncallv(N_REGISTER_TARGET, "REGISTER_TARGET", p, t, 1); }
void forgetTarget(const Entity& p, const Entity& t) { ncallv(N_REMOVE_TARGET, "_REMOVE_TARGET", p, t); }
Entity currentTarget(const Entity& p) { return ncall<Entity>(N_CUR_TARGET, "GET_CURRENT_TARGET_FOR_PED", p); }
bool inCombatWith(const Entity& p, const Entity& q) { return ncall<bool>(N_IN_COMBAT, "IS_PED_IN_COMBAT", p, q); }
bool isShooting(const Entity& p) { return ncall<bool>(N_IS_SHOOTING, "IS_PED_SHOOTING", p); }
bool isFacing(const Entity& p, const Entity& q) { return ncall<bool>(N_FACING, "IS_PED_FACING_PED", p, q); }
bool isRagdoll(const Entity& p) { return ncall<bool>(N_RAGDOLL, "IS_PED_RAGDOLL", p); }
bool isFalling(const Entity& p) { return ncall<bool>(N_FALLING, "IS_PED_FALLING", p); }
bool isDown(const Entity& p) {
    if (!alive(p)) return true;
    if (health(p) <= 20) return true;
    return isRagdoll(p) && health(p) <= 100;
}
// isDown is for targets and candidates (health / ragdoll only since 0.1.8; the two bleed-out status natives
// are gone). Guards have their own latched down state: Guard::standDown, set from guardDownNow() and maintained in
// think()'s guard health loop. A standing-down guard gets no tasking, no clearTasks, no regroup, station,
// arm, health or strip work until it dies or the latch clears (see think()'s guard health loop).

void setEntityHealth(const Entity& p, int hp) {
    ncallv(N_SET_MAX_HEALTH, "SET_PED_MAX_HEALTH", p, hp);
    ncallv(N_SET_HEALTH, "SET_ENTITY_HEALTH", p, hp, Entity{}, 0, 0);
}

void setRagdoll(const Entity& p, bool allowed) {
    ncallv(N_CAN_RAGDOLL, "SET_PED_CAN_RAGDOLL", p, allowed ? 1 : 0);
    ncallv(N_RAGDOLL_IMPACT, "SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT", p, allowed ? 1 : 0);
}
void resistKnockdown(const Entity& p) {
    ncallv(N_RAGDOLL_BLOCK, "SET_RAGDOLL_BLOCKING_FLAGS", p, 1 | 16);
    ncallv(N_KNOCKED_VEH, "SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE", p, 1);
}
void setAim(const Entity& p) {
    ncallv(N_ACCURACY, "SET_PED_ACCURACY", p, 100);
    ncallv(N_SHOOT_RATE, "SET_PED_SHOOT_RATE", p, 400);
}

uint32_t playerSide() {
    const Entity me = playerPed();
    return me.valid() ? ncall<uint32_t>(N_REL_GROUP, "GET_PED_RELATIONSHIP_GROUP_HASH", me) : 0;
}

void makeOurs(const Entity& p) {
    ncallv(N_LAW, "SET_PED_LAW_BEHAVIOUR", p, 0);
    const uint32_t side = playerSide();
    if (side) {
        ncallv(N_SET_REL_GROUP, "SET_PED_RELATIONSHIP_GROUP_HASH", p, side);
        ncallv(N_SET_REL_DEFAULT, "SET_PED_RELATIONSHIP_GROUP_DEFAULT_HASH", p, side);
        ncallv(N_CAN_DAMAGE_BY_REL, "SET_ENTITY_CAN_BE_DAMAGED_BY_RELATIONSHIP_GROUP", p, 0, side);
    }
}

void harden(const Entity& p) {
    ignoreEvents(p);
    setAim(p);
    applyStyle(p, kStandStyle);
    ncallv(N_CLEAR_DEFAREA, "REMOVE_PED_DEFENSIVE_AREA", p, 0);
    resistKnockdown(p);
}

void brace(const Entity& p) {
    const bool god = g_health == 3;
    ignoreEvents(p);
    ncallv(N_SET_INVINCIBLE, "SET_ENTITY_INVINCIBLE", p, god ? 1 : 0);
    setRagdoll(p, !god);
}

void applyClimb(const Entity& p) {
    ncallv(N_CAN_CLIMB, "SET_CAN_CLIMB", p, 1);
    ncallv(N_CAN_VAULT, "SET_CAN_AUTO_VAULT", p, g_climb ? 1 : 0);
}
void applyClimbAll() {
    for (const Guard& g : g_guards)
        if (alive(g.ped)) applyClimb(g.ped);
}

void applyHealth() {
    for (Guard& g : g_guards)
        if (alive(g.ped) && !g.standDown) {  // healing a guard standing down (bleeding out) would stand it up
            setEntityHealth(g.ped, maxHealth());
            brace(g.ped);
        }
}

void enlist(Entity p, bool arm) {
    ncallv(N_MISSION_ENTITY, "SET_ENTITY_AS_MISSION_ENTITY", p, 1, 1);
    makeOurs(p);
    const Entity me = playerPed();
    if (!g_hold && me.valid()) {
        ncallv(N_JOIN_GROUP, "SET_PED_AS_GROUP_MEMBER", p, me);
        ncallv(N_GROUP_TELEPORT, "SET_PED_CAN_TELEPORT_TO_GROUP_LEADER", p, me, 0);
    }
    harden(p);
    setEntityHealth(p, maxHealth());
    brace(p);
    clearTasks(p, true);
    applyClimb(p);
    if (arm) armNow(p);
}

// ---------------------------------------------------------------------------------------------------------------
// nearby peds (the game's own list; the ring sample is only a fallback)
// ---------------------------------------------------------------------------------------------------------------

bool readablePtr(uint64_t p, size_t n) {
    if (p < 0x10000 || p + n < p) return false;
    MEMORY_BASIC_INFORMATION mi;
    for (uint64_t q = p & ~0xFFFull; q < p + n; q += 0x1000)
        if (!VirtualQuery(reinterpret_cast<void*>(q), &mi, sizeof(mi)) || mi.State != MEM_COMMIT ||
            (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & 0xEE))
            return false;
    return true;
}

template <class Accept>
bool scanNearbyRaw(Entity self, Accept accept) {
    alignas(16) uint64_t buf[8] = {};
    ncallv(N_NEARBY_PEDS, "GET_PED_NEARBY_PEDS", self, reinterpret_cast<Any>(buf), -1);
    __try {
        const uint64_t arr = buf[0];
        if (!readablePtr(arr, 0x30)) return false;
        const uint64_t* q = reinterpret_cast<const uint64_t*>(arr);
        const uint64_t count = q[2];
        if (count > 512) return false;
        if (count == 0) return true;
        if (!readablePtr(arr + 0x28, size_t(count) * 16)) return false;
        for (uint64_t i = 0; i < count; ++i) {
            Entity e{};
            e.a = q[5 + i * 2];
            e.b = q[6 + i * 2];
            if (e.valid()) accept(e);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void nearbyPeds(float radius, int max, vector<Entity>& out) {
    out.clear();
    const Entity self = playerPed();
    if (!self.valid()) return;
    const Vector3 c = coords(self);
    auto accept = [&](const Entity& e) {
        if (int(out.size()) >= max || same(e, self)) return;
        for (const Entity& o : out)
            if (same(o, e)) return;
        if (!isPed(e) || ncall<bool>(N_IS_PLAYER, "IS_PED_A_PLAYER", e)) return;
        if (dist(coords(e), c) > radius) return;
        out.push_back(e);
    };
    bool managed = false;
    if (!gd::off(N_NEARBY_PEDS)) managed = scanNearbyRaw(self, accept);
    if (!managed && !gd::off(N_COORDS)) {
        const float r = radius * 0.6f;
        for (int i = 0; i < 8 && int(out.size()) < max; ++i) {
            Vector3 p = c;
            p.x += r * std::cos(i * 0.785398f);
            p.y += r * std::sin(i * 0.785398f);
            Entity found{};
            if (ncall<bool>(N_CLOSEST_PED, "GET_CLOSEST_PED", p, radius * 0.5f, 1, 1,
                            reinterpret_cast<Any>(&found), 0, 0, 0, 0))
                accept(found);
        }
    }
    std::sort(out.begin(), out.end(), [&](const Entity& a, const Entity& b) {
        return dist(coords(a), c) < dist(coords(b), c);
    });
}

// ---------------------------------------------------------------------------------------------------------------
// who is hostile (the addon classifies this itself; core's Ped ESP does it in Kerosene's visuals)
// ---------------------------------------------------------------------------------------------------------------

bool inCombatWithSquad(const Entity& p) {
    for (const Guard& g : g_guards)
        if (alive(g.ped) && inCombatWith(p, g.ped)) return true;
    return false;
}
// By-gang-label (Gang Targets option 2): a ped is a gang target when Kerosene's ped_info reports
// category == KEROSENE_CATEGORY_GANG, whatever its relation to the player. api_ped_info needs no
// ownership (byContext + size checks, then BAD_HANDLE only for a missing/not-a-ped handle), and the call
// is from-anywhere, so the tick may use it. Cost stays bounded: the category is cached per ped handle
// for at least 2 s and collectCands scans at most the existing 24 nearby peds. Without ped_info (stock
// Kerosene) this falls back to the hate check and logs once.
struct GangCacheEntry {
    Entity ped;
    uint32_t category = KEROSENE_CATEGORY_OTHER;
    double at = -1e9;
};
GangCacheEntry g_gangCache[64];
int g_gangCacheNext = 0;
bool g_gangLabelMissLogged = false;

bool relationHatesPlayer(const Entity& p);  // defined just below; gangByLabel falls back to it

bool gangByLabel(const Entity& p, double now) {
    if (!g_api || !KEROSENE_API_HAS(g_api, ped_info)) {
        if (!g_gangLabelMissLogged) {
            g_gangLabelMissLogged = true;
            if (g_api) klog(1, "gang label: this Kerosene has no ped_info; falling back to the hate check");
        }
        return relationHatesPlayer(p);  // no ped_info: fail to the option-0 rule
    }
    int staleSlot = -1;
    for (int s = 0; s < int(sizeof g_gangCache / sizeof g_gangCache[0]) && staleSlot < 0; ++s) {
        GangCacheEntry& e = g_gangCache[s];
        if (e.ped.valid() && same(e.ped, p)) {
            if (now - e.at < 2.0) return e.category == KEROSENE_CATEGORY_GANG;
            staleSlot = s;  // stale entry for this ped: refresh it in place below
        }
    }
    KeroPedInfoV1 info{};
    info.size = sizeof info;
    const KeroHandle h{p.a, p.b};
    if (g_api->ped_info(g_ctx, h, &info) != KEROSENE_OK) return relationHatesPlayer(p);
    GangCacheEntry& slot = g_gangCache[staleSlot >= 0 ? staleSlot : g_gangCacheNext];
    if (staleSlot < 0) g_gangCacheNext = (g_gangCacheNext + 1) % int(sizeof g_gangCache / sizeof g_gangCache[0]);
    slot.ped = p;
    slot.category = info.category;
    slot.at = now;
    return info.category == KEROSENE_CATEGORY_GANG;
}

bool relationHatesPlayer(const Entity& p) {
    const Entity me = playerPed();
    if (!me.valid()) return false;
    return ncall<uint32_t>(N_REL_BETWEEN, "GET_RELATIONSHIP_BETWEEN_PEDS", p, me) == 5;  // 5 = hate
}
bool hostileToUs(const Entity& p) {
    const Entity me = playerPed();
    if (!p.valid() || same(p, me) || isGuard(p) || !alive(p)) return false;
    // Fighting the player or a guard. NOT isShooting: in a war every fighter fires at someone, and
    // calling that "hostile to us" marked the whole 48-ped war as our foe every tick (0.1.6 field log).
    if (inCombatWith(p, me) || inCombatWithSquad(p)) return true;
    return false;
}

bool isFoe(const Entity& e) {
    for (const Foe& f : g_foes)
        if (same(f.ped, e)) return true;
    return false;
}
bool isDirectFoe(const Entity& e) {
    for (const Foe& f : g_foes)
        if (same(f.ped, e)) return f.direct;
    return false;
}
void markFoe(const Entity& p, double now, bool ordered = false, bool refresh = true, bool direct = false) {
    for (Foe& f : g_foes)
        if (same(f.ped, p)) {
            if (refresh) f.seen = now;
            if (direct) f.direct = true;
            if (ordered) {
                f.ordered = true;
                f.orderedAt = now;
            }
            return;
        }
    Foe f;
    f.ped = p;
    f.seen = now;
    f.ordered = ordered;
    f.orderedAt = ordered ? now : 0;
    f.direct = direct;
    g_foes.push_back(f);
}

// ---------------------------------------------------------------------------------------------------------------
// pursuit (gang and hostile, escalating cooldowns with decay)
// ---------------------------------------------------------------------------------------------------------------

const Memo* coolingMemo(const Entity& target, double now) {
    for (const Memo& m : g_memo)
        if (same(m.target, target) && now < m.until) return &m;
    return nullptr;
}
void rememberPursuit(Entity target, Entity guard, double now, bool squad, int kind) {
    Memo* memo = nullptr;
    for (Memo& m : g_memo)
        if (same(m.target, target)) memo = &m;
    if (!memo) {
        if (int(g_memo.size()) >= kPursueMemo) g_memo.erase(g_memo.begin());
        g_memo.push_back(Memo{});
        memo = &g_memo.back();
        memo->target = target;
        memo->kind = kind;
    }
    if (now - memo->until < 15.0 && memo->failures > 0) {
        // a burst of failures on one target escalates as one episode
    } else if (now > memo->until + 60.0) {
        memo->failures = 0;
    }
    memo->failures = memo->failures < 1 ? 1 : memo->failures + 1;
    double cool = memo->failures == 1 ? kPursueCooldown : memo->failures == 2 ? kPursueCooldown2 : kPursueCooldown3;
    if (kind == kKindGang && squad) cool = std::min(cool, double(kPursueCooldown2));  // gang cap 90 s
    memo->until = now + cool;
    memo->lastFailure = now;
    memo->squad = squad;
    memo->guard = guard;
    memo->logged = false;
}

void endPursuit(Guard& g, const char* reason, double now, bool keepTarget = false) {
    if (!g.pursueActive) return;
    if (now - g.pursueLogAt > kPursueLogGap) {
        klog(0, "%s stops pursuing (%s)", g.name.c_str(), reason);
        g.pursueLogAt = now;
    }
    // Only chase failures go on cooldown. Everything else (ended, target down, in a vehicle, guard down,
    // station, ...) is not a failure of this target and must not create or extend a memo: in a war the
    // old always-remember rule put every target on a squad 30-90 s cooldown the moment it fired a shot
    // (0.1.6 field log: 51 "(ended)" stops, 6 "cooling down (89 s left)" lines).
    const bool chaseFailure = reason && (!strcmp(reason, "stalled") || !strcmp(reason, "timed out") ||
                                        !strcmp(reason, "out of range"));
    if (chaseFailure) {
        const bool noCombat = strstr(reason, "combat") != nullptr;
        rememberPursuit(g.pursue, g.ped, now, !noCombat, g.pursueKind);
    }
    g.pursueActive = false;
    g.pursue = Entity{};
    if (!keepTarget) g.target = Entity{};
    g.taskedAt = 0;
    g.pursueRetried = g.pursueProvoked = false;
    g.pursueFightAt = 0;
    g.pursueLastDist = 0;
    g.pursueHp = 0;
    g.pursueHurtAt = 0;
    g.pursueKind = 0;
    g.pursuePhase = 0;
}

struct Cand {
    Entity ped;
    float d = 0;
    int kind = 0;
};
void collectCands(vector<Cand>& out) {
    out.clear();
    if (!(g_gangPursue || g_hostilePursue) || g_hold || g_stationed) return;
    const Entity me = playerPed();
    if (!me.valid()) return;
    if (ncall<int>(N_WANTED, "GET_PLAYER_WANTED_LEVEL", 0) >= 3) return;
    const float radius = g_gangRadius;
    const Vector3 c = coords(me);
    vector<Entity> peds;
    nearbyPeds(radius, 64, peds);  // a war is 48 fighters plus guards and ambient; 24 missed most of it
    auto add = [&](const Entity& p) {
        if (int(out.size()) >= kMax) return;
        if (!p.valid() || same(p, me) || isGuard(p) || !alive(p) || isDown(p)) return;
        if (ncall<bool>(N_GROUP_MEMBER, "IS_PED_GROUP_MEMBER", p, me, 0)) return;
        const float d = dist(coords(p), c);
        if (d > radius) return;
        const bool hostile = hostileToUs(p);
        bool gang = false;
        if (!hostile) {
            if (g_gangTargets == 0) gang = relationHatesPlayer(p);
            else if (g_gangTargets == 2) gang = gangByLabel(p, g_now);
        }
        if (!hostile && !gang) return;
        const int kind = hostile ? kKindHostile : kKindGang;
        if (kind == kKindGang && !g_gangPursue) return;
        if (kind == kKindHostile && !g_hostilePursue) return;
        for (Cand& o : out)
            if (same(o.ped, p)) {
                if (kind > o.kind) o.kind = kind;
                return;
            }
        out.push_back(Cand{p, d, kind});
    };
    for (const Entity& p : peds) add(p);
    for (const Foe& f : g_foes) add(f.ped);
    std::sort(out.begin(), out.end(), [](const Cand& a, const Cand& b) {
        if (a.kind != b.kind) return a.kind > b.kind;
        return a.d < b.d;
    });
}

bool beginPursuit(Guard& g, const Cand& c, double now) {
    const Memo* m = coolingMemo(c.ped, now);
    if (m) {
        if (!m->logged) {
            const_cast<Memo*>(m)->logged = true;
            klog(0, "%s: pursuit target cooling down (%.0f s left)", g.name.c_str(), m->until - now);
        }
        return false;
    }
    g.pursueActive = true;
    g.pursue = c.ped;
    g.target = Entity{};
    g.pursueKind = c.kind;
    g.pursuePhase = 1;
    g.pursueAt = g.pursueProgressAt = now;
    g.pursueLogAt = 0;
    g.pursueFightAt = 0;
    g.pursueRetried = g.pursueProvoked = false;
    g.pursueLastDist = c.d;
    g.pursueHp = health(c.ped);
    g.pursueHurtAt = 0;
    klog(0, "%s pursues %s (%s, %.0f m)", g.name.c_str(), c.kind == kKindGang ? "gang" : "hostile", "target", c.d);
    return true;
}

void provokeTarget(const Entity& p, const Entity& guard, double now) {
    registerTarget(guard, p);
    taskFight(p, guard);
    // Not direct: a pursued target must never count as preempting its own pursuit (see think()).
    markFoe(p, now, true, true, false);
}

void timelineFollow(Guard& g, const Entity& target, float behind, double now);

void updatePursuit(Guard& g, bool preempting, double now, const Vector3& here, float radius, bool riding, Entity gv) {
    if (!g.pursueActive) return;
    Entity p = g.pursue;
    if (!(g_gangPursue || g_hostilePursue) || g_hold || (g.station != 0) || preempting ||
        ncall<int>(N_WANTED, "GET_PLAYER_WANTED_LEVEL", 0) >= 3 || !alive(p) || isDown(p) ||
        same(p, playerPed()) || isGuard(p)) {
        endPursuit(g, !alive(p) || isDown(p) ? "target down" : "ended", now);
        return;
    }
    const Vector3 pc = coords(p);
    const float gd = dist(coords(g.ped), pc);
    const float pd = dist(pc, here);
    if (pd > radius * 1.5f) {
        endPursuit(g, "out of range", now);
        return;
    }
    if (riding || gv.valid()) {
        endPursuit(g, "in a vehicle", now);
        return;
    }
    const int hp = health(p);
    if (g.pursueHp > 0 && hp < g.pursueHp - 1) g.pursueHurtAt = now;
    g.pursueHp = hp;
    const bool engaged = inCombatWith(p, g.ped) || isShooting(p) || now - g.pursueHurtAt < 2.0;
    // Every fighter engages inside kGangCombatRange: melee guards included. The phase-1 follow had to
    // close to 2.5 m within kPursueStall, and a moving war fighter never let it - "stalled" at 6-11 m,
    // every time (0.1.6 field log). Inside 20 m the game's combat AI closes the last metres itself.
    const float engageRange = float(kGangCombatRange);
    if (gd <= engageRange || engaged) {
        g.pursuePhase = 2;
        if (!same(g.target, p) || now - g.pursueFightAt > kPursueNoCombatAfter ||
            (now - g.pursueFightAt > kPursueRetryAfter && !g.pursueRetried)) {
            if (!inCombatWith(p, g.ped) && now - g.pursueFightAt > kPursueRetryAfter) g.pursueRetried = true;
            g.target = p;
            g.taskedAt = now;
            g.pursueFightAt = now;
            taskFight(g.ped, p);
            applyStyle(g.ped, meleeFighter(g.ped) ? kChaseStyle : kStandStyle);
        }
        if (!engaged && !g.pursueProvoked) {
            provokeTarget(p, g.ped, now);
            g.pursueProvoked = true;
        }
        return;
    }
    // phase 1: chase
    if (gd < g.pursueLastDist - 0.5f) g.pursueProgressAt = now;
    g.pursueLastDist = gd;
    if (now - g.pursueAt > kPursueTimeout) {
        endPursuit(g, "timed out", now);
        return;
    }
    if (now - g.pursueProgressAt > kPursueStall) {
        // try a climb, otherwise give up
        if (g_climb) {
            // the climb handler gets a chance in think(); if it cannot, end
        }
        endPursuit(g, "stalled", now);
        return;
    }
    timelineFollow(g, p, meleeFighter(g.ped) ? 0.5f : 1.5f, now);
    g.target = Entity{};
}

void timelineFollow(Guard& g, const Entity& target, float behind, double now) {
    if (now - g.taskedAt > 1.0) {
        taskFollow(g.ped, target, v3(0.f, behind, 0.f), 3.f);
        g.taskedAt = now;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// climb & vault (experimental)
// ---------------------------------------------------------------------------------------------------------------
double g_losAt = 0;
bool losProbe(const Vector3& from, const Vector3& to, Entity ignore, Vector3& point, float& distance, bool& answered) {
    answered = false;
    if (gd::off(N_SHAPE_START) || gd::off(N_SHAPE_RESULT)) return false;
    if (g_now - g_losAt < 0.25) return false;
    g_losAt = g_now;
    const int h = ncall<int>(N_SHAPE_START, "START_SHAPE_TEST_LOS_PROBE", from, to, -1, ignore, 7);
    if (h <= 0) return false;
    alignas(16) uint64_t hitRaw[2] = {0, 0}, endRaw[2] = {0, 0}, normalRaw[2] = {0, 0}, entityRaw[2] = {0, 0};
    const int status = ncall<int>(N_SHAPE_RESULT, "GET_SHAPE_TEST_RESULT", h, reinterpret_cast<Any>(hitRaw),
                                  reinterpret_cast<Any>(endRaw), reinterpret_cast<Any>(normalRaw),
                                  reinterpret_cast<Any>(entityRaw), 0);
    answered = status == 2;
    if (status != 2) return false;
    const bool hit = (hitRaw[0] & 0xFF) != 0;
    Vector3 end{};
    memcpy(&end, endRaw, sizeof end);
    point = end;
    distance = dist(from, end);
    return hit;
}

bool tryClimb(Guard& g, const Vector3& at, double now, const Vector3& goal, float goalDist, float pace, Entity gv) {
    if (g_climb == 0 || g_stationed || g.station != 0) return false;
    if (gv.valid() || g.ride.valid() || ncall<bool>(N_IN_ANY_VEH, "IS_PED_IN_ANY_VEHICLE", g.ped, 0, 0, 0))
        return false;
    if (isRagdoll(g.ped) || isFalling(g.ped) || isDown(g.ped)) return false;
    if (goalDist <= 0.1f) return false;
    float gz = 0;
    if (!groundZ(at, gz)) return false;
    const float drop = at.z - gz;
    if (drop > float(g_drop) + 0.05f) return false;
    if (g_avoidWater && inWater(g.ped)) return false;
    const float hag = ncall<float>(N_HEIGHT_AG, "GET_ENTITY_HEIGHT_ABOVE_GROUND", g.ped, 0);
    if (hag < 0.f || hag >= 1.2f) return false;
    if (dist(at, g.climbFrom) > 1.f) {
        g.climbFrom = at;
        g.climbEpisodeAt = now;
        g.climbTries = 0;
        g.climbGivenUp = false;
    }
    if (g.climbTries >= 3 || now - g.climbEpisodeAt > double(g_climbGiveup)) {
        if (!g.climbGivenUp) {
            if (now - g.climbLogAt > 5.0) {
                klog(0, "bg path: %s gave up climbing", g.name.c_str());
                g.climbLogAt = now;
            }
            g.climbGivenUp = true;
        }
        return false;
    }
    if (now - g.climbAt < 2.5) return false;
    Vector3 point{};
    float pdist = 0;
    bool answered = false;
    const bool hit = losProbe(v3(at.x, at.y, at.z + 1.f), v3(goal.x, goal.y, goal.z + 1.f), g.ped, point, pdist, answered);
    g.climbProbeAt = now;
    g.climbHit = hit;
    g.climbDist = pdist;
    const bool obstacle = answered && hit && pdist <= 2.5f;
    ++g.climbTries;
    g.climbAt = now;
    g.taskedAt = now;
    if (obstacle) taskFace(g.ped, point);
    if (obstacle)
        taskClimb(g.ped);
    else
        taskGo(g.ped, goal, pace);
    if (now - g.climbLogAt > 5.0) {
        klog(0, "bg path: %s %s tries %d obstacle %d drop %.1f", g.name.c_str(), obstacle ? "climb" : "straight",
             g.climbTries, obstacle ? 1 : 0, drop);
        g.climbLogAt = now;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// when you go inside (experimental)
// ---------------------------------------------------------------------------------------------------------------

int patrolCount() {
    int n = g_stationPatrol < 0 ? 0 : g_stationPatrol;
    n = std::min(n, std::min(g_count, aliveCount()));
    return n;
}
bool buildPatrolRing(const Vector3& entrance, double now) {
    bool any = false;
    for (int i = 0; i < 4; ++i) {
        const float ang = g_entranceHeading + i * 1.5707963f;
        Vector3 p = entrance;
        p.x += std::sin(ang) * g_stationRadius;
        p.y += std::cos(ang) * g_stationRadius;
        float z = entrance.z;
        if (groundZ(p, z) && std::fabs(z - entrance.z) < 3.f) {
            p.z = z;
            g_patrol[i] = p;
            g_patrolOk[i] = true;
            any = true;
        } else {
            g_patrolOk[i] = false;
        }
    }
    (void)now;
    return any;
}

void nextPatrolPoint(Guard& g) {
    for (int k = 1; k <= 4; ++k) {
        const int i = ((g.wpSlot < 0 ? 0 : g.wpSlot) + k) % 4;
        if (g_patrolOk[i]) {
            g.wpSlot = i;
            return;
        }
    }
    g.wpSlot = -1;
}

void issueStationTask(Guard& g) {
    if (g.station == 2 && g.wpSlot >= 0 && g.wpSlot < 4 && g_patrolOk[g.wpSlot]) {
        taskGo(g.ped, g_patrol[g.wpSlot], 2.5f);
        g.wpDist = dist(coords(g.ped), g_patrol[g.wpSlot]);
    } else {
        taskStand(g.ped);
        if (g_haveEntrance) taskFace(g.ped, g_entrance);
    }
    g.taskedAt = g_now;
    g.wpAt = g_now;
}

void captureEntrance() {
    if (g_insideSamples.empty()) return;
    const Sample& s = g_insideSamples.back();
    float z = s.pos.z;
    if (groundZ(s.pos, z) && z > s.pos.z + 2.5f) return;  // the roof is not the door
    g_entrance = s.pos;
    g_entranceHeading = s.heading;
    g_haveEntrance = true;
}

void enterStation(double now) {
    if (g_stationed || !g_haveEntrance) return;
    g_stationMode = g_station;
    buildPatrolRing(g_entrance, now);
    const int limit = g_station == 2 ? patrolCount() : 0;
    int patrolled = 0;
    for (Guard& g : g_guards) {
        if (g.deadAt != 0 || !alive(g.ped)) continue;
        if (g.standDown) continue;  // standing down: leave it to bleed out or recover (latch is cleared in think)
        endPursuit(g, "station", now);
        ncallv(N_LEAVE_GROUP, "REMOVE_PED_FROM_GROUP", g.ped);
        clearTasks(g.ped, true);
        g.target = Entity{};
        g.regrouping = g.stepping = false;
        g.lastDist = 0;
        g.wpSlot = -1;
        if (patrolled < limit) {
            g.station = 2;
            nextPatrolPoint(g);
            ++patrolled;
        } else {
            g.station = 1;
        }
        issueStationTask(g);
        g.stationAt = g.stationLogAt = now;
    }
    g_stationed = true;
    klog(0, "station: guards stay outside (%d patrolling)", patrolled);
}

void exitStation(const char* why, double now) {
    if (!g_stationed) {
        g_stationVisit = g_stationSkipVisit = false;
        return;
    }
    int slot = 0;
    for (Guard& g : g_guards) {
        g.station = 0;
        g.wpSlot = -1;
        if (g.deadAt == 0 && alive(g.ped) && !g.standDown) {
            endPursuit(g, "station ended", now);
            g.target = Entity{};
            g.regrouping = g.stepping = false;
            clearTasks(g.ped, false);
            taskFollow(g.ped, playerPed(), slotOffset(slot), 2.f);
            g.taskedAt = g.leashAt = now;
        }
        ++slot;
    }
    g_stationed = false;
    g_stationVisit = g_stationSkipVisit = false;
    g_haveEntrance = false;
    g_stationClearAt = now + 2.0;
    klog(0, "station: guards rejoin you (%s)", why ? why : "");
}

bool foeNearStation(const Entity& p) {
    const Vector3 c = coords(p);
    for (const Guard& g : g_guards)
        if (g.station != 0 && alive(g.ped) && dist(coords(g.ped), c) <= g_stationLeash * 1.5f) return true;
    return false;
}

void stationGuardTick(Guard& g, double now) {
    if (g.station == 1) {
        if (now - g.stationAt > 5.0) {
            issueStationTask(g);
            g.stationAt = now;
        }
        return;
    }
    if (g.wpSlot < 0) {
        nextPatrolPoint(g);
        issueStationTask(g);
        return;
    }
    const Vector3 wp = g_patrol[g.wpSlot];
    const float d = dist(coords(g.ped), wp);
    if (d < 1.5f) {
        nextPatrolPoint(g);
        issueStationTask(g);
        g.stationAt = now;
        return;
    }
    if (speed(g.ped) < 0.3f) {
        if (g.stuckSince == 0) g.stuckSince = now;
    } else {
        g.stuckSince = 0;
    }
    if ((g.stuckSince != 0 && now - g.stuckSince > 2.0) || now - g.stationAt > 8.0) {
        nextPatrolPoint(g);
        issueStationTask(g);
        g.stationAt = now;
        g.stuckSince = 0;
    }
    if (now - g.stationLogAt > 5.0) {
        klog(0, "station: %s walks to point %d (%.1f m)", g.name.c_str(), g.wpSlot, d);
        g.stationLogAt = now;
    }
}

bool interiorPositive() {
    const Entity me = playerPed();
    const int id = ncall<int>(N_INTERIOR, "GET_INTERIOR_FROM_ENTITY", me);
    const bool valid = id > 0 && ncall<bool>(N_VALID_INTERIOR, "IS_VALID_INTERIOR", id);
    const uint32_t room = ncall<uint32_t>(N_ROOM_KEY, "GET_ROOM_KEY_FROM_ENTITY", me);
    const bool scene = ncall<bool>(N_INTERIOR_SCENE, "IS_INTERIOR_SCENE", me);
    const int hits = (valid ? 1 : 0) + (room != 0 ? 1 : 0) + (scene ? 1 : 0);
    return hits >= 2;
}

int g_inHits = 0, g_outHits = 0;
void stationThink(double now) {
    const Entity me = playerPed();
    if (g_station == 0) {
        if (g_stationed) exitStation("mode off", now);
        g_insideSamples.clear();
        g_inside = false;
        return;
    }
    if (g_stationPlayer.valid() && !same(g_stationPlayer, me)) {
        if (g_stationed) exitStation("player changed", now);
        g_insideSamples.clear();
        g_inHits = g_outHits = 0;
    }
    g_stationPlayer = me;
    const bool pos = interiorPositive();
    if (pos) {
        ++g_inHits;
        g_outHits = 0;
    } else {
        ++g_outHits;
        g_inHits = 0;
        if (int(g_insideSamples.size()) >= 40) g_insideSamples.erase(g_insideSamples.begin());
        g_insideSamples.push_back(Sample{coords(me), heading(me)});
    }
    if (!g_inside && pos && g_inHits >= 3) {
        g_inside = true;
        captureEntrance();
        if (g_station != 0 && g_haveEntrance) enterStation(now);
    } else if (g_inside && !pos && g_outHits >= 5) {
        g_inside = false;
        if (g_stationed) exitStation("you came out", now);
    }
    if (g_inside && !g_stationed && g_station != 0 && g_haveEntrance) enterStation(now);
}

// ---------------------------------------------------------------------------------------------------------------
// squad behaviour
// ---------------------------------------------------------------------------------------------------------------

int freeingSeat(const Entity& v) {
    for (int s = 0; s < 8; ++s)
        if (ncall<bool>(N_SEAT_FREE, "IS_VEHICLE_SEAT_FREE", v, s)) return s;
    return -2;
}
void seat(Guard& g, const Entity& v) {
    const int s = freeingSeat(v);
    if (s < 0) return;
    ncallv(N_INTO_VEH, "SET_PED_INTO_VEHICLE", g.ped, v, s);
    g.ride = v;
    g.seatSince = 0;
}

int pursuingCount() {
    int n = 0;
    for (const Guard& g : g_guards)
        if (g.pursueActive) ++n;
    return n;
}

void fight(Guard& g, const Entity& t, double now, bool clear, bool pursuing) {
    if (clear) clearTasks(g.ped, true);
    g.target = t;
    g.taskedAt = now;
    g.regrouping = false;
    taskFight(g.ped, t);
    applyStyle(g.ped, (pursuing || meleeFighter(g.ped)) ? kChaseStyle : kStandStyle);
}

void reclaim(Guard& g, const Entity& me, double now, const char* why) {
    if (g.station != 0) exitStation(why, now);
    g.turns.push_back(now);
    while (!g.turns.empty() && now - g.turns.front() > 30.0) g.turns.erase(g.turns.begin());
    klog(0, "%s %s (%d turn(s) in 30 s)", g.name.c_str(), why, int(g.turns.size()));
    if (int(g.turns.size()) >= kTurnsToBanish) {
        g.banished = true;
        return;
    }
    clearTasks(g.ped, true);
    forgetTarget(g.ped, me);
    makeOurs(g.ped);
    ncallv(N_CLEAR_DAMAGE, "CLEAR_ENTITY_LAST_DAMAGE_ENTITY", me);
    harden(g.ped);
    brace(g.ped);
    applyClimb(g.ped);
    g.target = Entity{};
    g.pursueActive = false;
    g.pursue = Entity{};
    g.taskedAt = 0;
    g.regrouping = g.stepping = false;
    armNow(g.ped);
    g.armAt = now;
    g.fightingYou = g.afterYou = 0;
    g.firingAtYou = false;
    g.hurtYouAt = 0;
}

Entity g_playerRef{};
void regroup() {
    const Entity me = playerPed();
    for (Guard& g : g_guards) {
        if (g.deadAt != 0 || !alive(g.ped)) continue;
        // Standing down: nothing at all this pass (harden/makeOurs/member/brace/arm/melee/strip would all
        // cancel the bleed-out and stand it up). think() sets and logs the latch once per wound.
        if (g.standDown) continue;
        if (g_foes.empty()) harden(g.ped);
        makeOurs(g.ped);
        if (g_now - g.climbApplyAt > 0.5) {
            applyClimb(g.ped);
            g.climbApplyAt = g_now;
        }
        if (g_now - g.armAt > 5.0) {
            const int set = weaponSet();
            if (set != kWeaponNone) {
                const int held = meleeFighter(g.ped) ? meleeHeld(g.ped) : gunsHeld(g.ped, set);
                if (held == 0) {
                    armNow(g.ped);
                    g.armAt = g_now;
                }
            }
        }
        // Melee hold (tick): the combat AI re-decides the held weapon every regroup, and a firearm it still
        // carries wins over the melee we set at hire (0.1.3). When the Melee setting is on and this guard is
        // holding something that is not melee while it carries a melee item, put the melee back in its hand:
        // at most one re-equip native per guard per second, and one log line per guard per held weapon.
        // No item is given here (gives wait; the tick is the wrong fiber) and no collection either.
        if (weaponSet() == kWeaponMelee && g_now - g.meleeHoldAt >= 1.0) {
            const uint32_t held = heldWeapon(g.ped);
            if (held && !isMeleeHash(held) && meleeHeld(g.ped) > 0) {
                g.meleeHoldAt = g_now;
                uint32_t pick = 0;
                for (int i = 0; i < kMeleeCount; ++i)
                    if (hasWeapon(g.ped, kMelee[i].hash)) {
                        pick = kMelee[i].hash;
                        break;
                    }
                if (pick) {
                    setCurrentWeapon(g.ped, pick);
                    ncallv(N_COMBAT_ABILITY, "SET_PED_COMBAT_ABILITY", g.ped, 2);
                    ncallv(N_COMBAT_RANGE, "SET_PED_COMBAT_RANGE", g.ped, 0);
                    if (g.meleeHoldLoggedFor != held) {
                        g.meleeHoldLoggedFor = held;
                        klog(0, "melee hold: %s switched back to melee %08X (was %08X)", g.name.c_str(), unsigned(pick),
                             unsigned(held));
                    }
                }
                // Take the gun off, not just out of the hand (0.1.4 field report: 35 switch-backs in 2.5 min,
                // the same guards every few seconds). The remove waits, so it runs in a worker post_job:
                // at most one in flight per guard, at most once per guard every ~3 s, and not again for a
                // hash whose class took nothing twice (stripFails/stripFailsHash, cleared by a success).
                const bool exhausted = g.stripFailsHash == held && g.stripFails >= 2;
                if (g_api && KEROSENE_API_HAS(g_api, post_job) && !g_stripParam && !g.stripInFlight && !exhausted &&
                    g_now - g.stripAt >= 3.0 && weaponSet() == kWeaponMelee) {
                    StripJobParam* sp = new StripJobParam{g.ped, held};
                    if (g_api->post_job(g_ctx, "melee strip", stripJob, sp) == KEROSENE_OK) {
                        g.stripInFlight = true;
                        g.stripAt = g_now;
                        g_stripParam = sp;
                    } else delete sp;
                }
            }
        }
        if (g_hold || g_stationed || (g.ride.valid() && !g_foes.empty())) continue;
        if (!g_foes.empty() || g.pursueActive) continue;
        if (!ncall<bool>(N_GROUP_MEMBER, "IS_PED_GROUP_MEMBER", g.ped, me, 0)) {
            ncallv(N_JOIN_GROUP, "SET_PED_AS_GROUP_MEMBER", g.ped, me);
            ncallv(N_GROUP_TELEPORT, "SET_PED_CAN_TELEPORT_TO_GROUP_LEADER", g.ped, me, 0);
        }
    }
}

void trackAim(double now) {
    if (gd::off(N_FREE_AIM)) return;
    Entity e{};
    bool got = false;
    if (ncall<bool>(N_FREE_AIM, "GET_ENTITY_PLAYER_IS_FREE_AIMING_AT", 0, reinterpret_cast<Any>(&e)) && e.valid())
        got = true;
    else if (ncall<bool>(N_LOCK_TARGET, "GET_PLAYER_TARGET_ENTITY", 0, reinterpret_cast<Any>(&e)) && e.valid())
        got = true;
    if (got && isPed(e) && !same(e, playerPed()) && !isGuard(e) && alive(e)) {
        g_aimed = e;
        g_aimedAt = now;
    }
}
Entity recentAimed(double maxAge) {
    if (g_aimed.valid() && g_now - g_aimedAt <= maxAge && alive(g_aimed) && !isGuard(g_aimed)) return g_aimed;
    return Entity{};
}

void scanFoes(double now) {
    const Entity me = playerPed();
    if (!me.valid()) return;
    if (g_assist) {
        trackAim(now);
        if (isShooting(me)) {
            const Entity aimed = recentAimed(2.0);
            if (aimed.valid() && !same(aimed, me) && !isGuard(aimed)) markFoe(aimed, now, false, true, true);
        }
    }
    if (g_defend) {
        vector<Entity> nearby;
        nearbyPeds(kThreatRadius, 64, nearby);
        for (const Entity& p : nearby) {
            if (same(p, me) || isGuard(p) || !alive(p)) continue;
            if (ncall<bool>(N_GROUP_MEMBER, "IS_PED_GROUP_MEMBER", p, me, 0)) continue;
            const bool attacks = inCombatWith(p, me);
            const bool fightsUs = inCombatWithSquad(p);
            if (!attacks && !fightsUs) continue;
            // Not currentTarget(p): GET_CURRENT_TARGET_FOR_PED crashed Kerosene on this game build (12/15),
            // and direct == attacks was all it ever decided. A ped shooting at someone else is not ours.
            markFoe(p, now, false, true, attacks);
        }
    }
    // prune
    for (size_t i = 0; i < g_foes.size();) {
        Foe& f = g_foes[i];
        const bool gone = !alive(f.ped) || isDown(f.ped);
        const float d = gone ? 0.f : dist(coords(f.ped), coords(me));
        const bool tooFar = !gone && d > kThreatRadius * 1.5f && !foeNearStation(f.ped);
        const double age = now - f.seen;
        const bool stale = f.ordered ? (now - f.orderedAt > kOrderTimeout) : (age > kForget);
        if (gone || tooFar || stale) {
            g_foes.erase(g_foes.begin() + std::ptrdiff_t(i));
            continue;
        }
        ++i;
    }
}

void markEspAssault(double now) {
    if (!g_espAssault) return;
    vector<Entity> nearby;
    nearbyPeds(g_gangRadius, 24, nearby);
    int added = 0;
    for (const Entity& p : nearby) {
        if (added >= 12 || int(g_foes.size()) >= 24) break;
        if (hostileToUs(p) && !isFoe(p)) {
            markFoe(p, now, true, false, true);
            ++added;
        }
    }
}

float followPacePhys(const Entity& me, float behind) {
    const float sp = speed(me);
    int pace = sp < 2.2f ? 1 : sp < 5.f ? 2 : 3;
    if (behind > spaced(7.f)) pace = std::min(3, pace + 1);
    return float(pace);
}

bool inLineOfFire(const Vector3& from, const Vector3& to, const Vector3& you) {
    const float dx = to.x - from.x, dy = to.y - from.y;
    const float len2 = dx * dx + dy * dy;
    if (len2 < 0.001f) return false;
    float t = ((you.x - from.x) * dx + (you.y - from.y) * dy) / len2;
    if (t <= 0.f || t >= 1.f) return false;
    const float px = from.x + dx * t - you.x, py = from.y + dy * t - you.y;
    return (px * px + py * py) < kLineClear * kLineClear && std::fabs(you.z - (from.z + (to.z - from.z) * t)) < 2.f;
}

void stepAside(Guard& g, const Entity& me, const Vector3& at, const Vector3& here, double now) {
    if (now - g.stepAt < 2.5) return;
    const float h = heading(me);
    const float rx = std::cos(h), ry = -std::sin(h);
    const Vector3 go = v3(at.x + rx * kStep, at.y + ry * kStep, at.z);
    taskFollow(g.ped, me, v3(go.x - here.x, go.y - here.y, 0.f), 3.f);
    g.stepping = true;
    g.stepUntil = now + 2.0;
    g.stepAt = now;
}

// ---------------------------------------------------------------------------------------------------------------
// think: the per-tick control loop (4 Hz, cheap: only tasks and reads)
// ---------------------------------------------------------------------------------------------------------------

void think(double now) {
    const Entity me = playerPed();
    if (!me.valid()) return;
    if (!g_playerRef.valid() || !same(g_playerRef, me)) {
        g_playerRef = me;
        g_nextRegroup = 0;
    }
    // guard health / death / down latch. Runs before regroup() so a guard that just went down is skipped
    // there on the same tick.
    for (size_t i = 0; i < g_guards.size();) {
        Guard& g = g_guards[i];
        if (!same(g.ped, Entity{}) && !isPed(g.ped)) {
            g_guards.erase(g_guards.begin() + std::ptrdiff_t(i));
            continue;
        }
        if (g.deadAt == 0 && !alive(g.ped)) {
            g.deadAt = now;
            g.standDown = false;
            g.standDownClearedHp = 0;
            if (g.pursueActive) endPursuit(g, "guard down", now);
            knote("Bodyguard down (%d left)", aliveCount());
            saveState();
        }
        // Down state (latched). A living guard observed down (guardDownNow: critically low health, or
        // ragdolled with low health) stands down: it gets no tasking, no clearTasks, no regroup, station,
        // arm, health or strip work, so the game's bleed-out is left alone (0.1.6 field report: a mortally
        // wounded guard re-tasked every tick got back up and resumed fighting).
        // Recovery, so a guard that is merely hurt cannot stay latched forever:
        //   - the latch clears on death (deadAt path above), or
        //   - when the guard is back at its configured maximum health and not ragdolled, or
        //   - when it is not ragdolled and its health has not dropped for kStandDownStable (4.5 s): it is
        //     stable (or rising), not bleeding out. Normal think()/regroup() work resumes next tick.
        // Nothing here heals: a guard still below its maximum after a stability clear keeps that health
        // until the player heals it (Toughness change -> applyHealth) or it is reclaimed the normal way.
        // loadState adopts a down guard without healing it, so a reclaim does not clear the latch either;
        // a guard that bled out keeps losing health or stays ragdolled, so it stays latched until it dies.
        // Re-latch guard: after a stability clear at hp H (standDownClearedHp = H) low health alone
        // re-latches only when health drops below H, so a stable hurt guard does not latch again every
        // tick; the cleared level resets once health is back above the down threshold, so a new wound
        // latches as usual.
        if (g.deadAt == 0 && alive(g.ped)) {
            const int hp = health(g.ped);
            const bool ragdolled = isRagdoll(g.ped);
            if (g.standDown) {
                if (hp < g.standDownHp) {
                    g.standDownHp = hp;
                    g.standDownDropAt = now;
                }
                const bool healed = hp >= maxHealth() && !ragdolled;
                const bool stable = !ragdolled && now - g.standDownDropAt >= kStandDownStable;
                if (healed || stable) {
                    g.standDown = false;
                    if (healed) {
                        g.standDownClearedHp = 0;
                        klog(0, "wounded: %s back to full health (hp %d), standing down cleared", g.name.c_str(), hp);
                    } else {
                        g.standDownClearedHp = hp;
                        klog(0, "wounded: %s not bleeding out (hp %d stable), standing down cleared", g.name.c_str(), hp);
                    }
                }
            } else {
                if (g.standDownClearedHp > 0 && hp > guardDownHp()) g.standDownClearedHp = 0;
                const bool down = hp <= guardDownHp() || (ragdolled && hp <= 100);
                if (down && (g.standDownClearedHp == 0 || hp < g.standDownClearedHp)) {
                    g.standDown = true;
                    g.standDownHp = hp;
                    g.standDownDropAt = now;
                    klog(0, "wounded: %s down (hp %d), standing down until death", g.name.c_str(), hp);
                    // Drop whatever the guard was doing: no stale target, regroup, step-aside or station
                    // assignment survives the latch (think() and regroup() skip the guard from here on).
                    if (g.pursueActive) endPursuit(g, "guard down", now);
                    g.target = Entity{};
                    g.regrouping = g.stepping = false;
                    g.lastDist = 0;
                    g.station = 0;
                    g.wpSlot = -1;
                }
            }
        }
        if (g.deadAt != 0 && now - g.deadAt > 10.0) {
            g_guards.erase(g_guards.begin() + std::ptrdiff_t(i));
            saveState();
            continue;
        }
        ++i;
    }
    if (now >= g_nextRegroup) {
        regroup();
        g_nextRegroup = now + 2.0;
    }
    if (g_guards.empty()) {
        if (g_stationed) exitStation("no guards", now);
        return;
    }
    const Entity veh = ncall<Entity>(N_VEH_USING, "GET_VEHICLE_PED_IS_USING", me, 0);
    const bool riding = veh.valid();
    const Vector3 here = coords(me);
    stationThink(now);
    trackAim(now);
    scanFoes(now);
    markEspAssault(now);

    vector<Cand> cands;
    collectCands(cands);
    const float radius = g_gangRadius;
    const bool tell = now >= g_nextRegister;
    if (tell) g_nextRegister = now + 2.0;

    int slot = 0;
    for (Guard& g : g_guards) {
        const int mySlot = slot++;
        if (g.deadAt != 0 || !alive(g.ped)) continue;
        // Standing down (latched in the guard health loop above): tell it nothing until it dies or the latch
        // clears (full health and not ragdolled, or health holding steady while not ragdolled for 4.5 s).
        // Every task below (clearTasks, fight, follow, climb, catch-up teleport,
        // vehicle/station work, target registration) would cancel the bleed-out and stand the ped up,
        // so skip the guard entirely; regroup() skips it too.
        if (g.standDown) continue;
        const Entity gv = ncall<Entity>(N_VEH_USING, "GET_VEHICLE_PED_IS_USING", g.ped, 0);
        const Vector3 at = coords(g.ped);

        // turned on you?
        if (inCombatWith(g.ped, me)) {
            reclaim(g, me, now, "attacked you");
            if (g.banished) continue;
        }
        if (g.target.valid() && !isFoe(g.target) && !same(g.target, g.pursue)) g.target = Entity{};
        // ride with you
        if (g_ride && !g_hold && !g_stationed && riding) {
            if (same(gv, veh)) {
                g.ride = veh;
                g.seatSince = 0;
            } else if (!gv.valid()) {
                if (g.seatSince == 0) g.seatSince = now;
                else if (now - g.seatSince > 2.5 && dist(at, here) < 60.f) seat(g, veh);
            }
        }
        if (!g_stationed && !riding && !gv.valid() && same(g.ride, veh) && g.ride.valid()) {
            ncallv(N_LEAVE_VEH, "TASK_LEAVE_ANY_VEHICLE", g.ped, 0, 0);
            if (g.exitSince == 0) g.exitSince = now;
            else if (now - g.exitSince > 4.0) {
                ncallv(N_SET_COORDS, "SET_ENTITY_COORDS", g.ped, slotPos(me, mySlot), 0, 0, 0, 0, 0.f);
                ncallv(N_SET_HEADING, "SET_ENTITY_HEADING", g.ped, heading(me));
                g.ride = Entity{};
                g.exitSince = 0;
            }
        } else if (!gv.valid()) {
            g.exitSince = 0;
        }

        if (g.station != 0) {
            if (gv.valid() || !alive(g.ped)) {
                exitStation("vehicle or guard gone", now);
                continue;
            }
            Entity local = Entity{};
            for (const Foe& f : g_foes) {
                if (!alive(f.ped)) continue;
                if (dist(coords(f.ped), at) <= g_stationLeash) {
                    local = f.ped;
                    break;
                }
            }
            if (local.valid()) {
                if (!same(g.target, local)) fight(g, local, now, false, false);
            } else {
                if (g.target.valid()) {
                    g.target = Entity{};
                    clearTasks(g.ped, false);
                }
                stationGuardTick(g, now);
            }
            continue;
        }

        if (tell && !g_foes.empty())
            for (const Foe& f : g_foes)
                if (alive(f.ped)) registerTarget(g.ped, f.ped);

        if (!g_foes.empty() && !g.pursueActive) {
            // pick the nearest live foe, direct (aimed at you) first
            Entity best{};
            float bestD = 1e9f;
            for (const Foe& f : g_foes) {
                if (!alive(f.ped) || isDown(f.ped)) continue;
                const float d = dist(coords(f.ped), at);
                if (f.direct) {
                    best = f.ped;
                    break;
                }
                if (d < bestD) {
                    bestD = d;
                    best = f.ped;
                }
            }
            if (best.valid() && (!same(g.target, best) || now - g.taskedAt > kPursueNoCombatAfter)) {
                const bool pursuing = g.pursueActive && same(g.pursue, best);
                fight(g, best, now, true, pursuing);
            }
        }

        // A guard's own pursued target never preempts its pursuit, even when it fires (0.1.6 field log:
        // every pursued gang fighter became "hostile" the moment it shot, ending all 7 pursuits).
        const bool pursuingOwn = g.pursueActive && g.target.valid() && same(g.pursue, g.target);
        const bool preempting = g.target.valid() && isFoe(g.target) && !pursuingOwn;
        if (g.pursueActive) {
            updatePursuit(g, preempting, now, here, radius, riding, gv);
            if (g.pursueActive) continue;
        }
        if (!preempting && !g.target.valid() && !riding && !gv.valid() && pursuingCount() < g_gangPoint) {
            if (!hasWeaponForFight(g.ped)) {
                if (now - g.unarmedLogAt > 30.0) {
                    klog(1, "%s has no weapon for pursuit: arming", g.name.c_str());
                    g.unarmedLogAt = now;
                }
                armAllAsync("pursuit");
            } else {
                // One guard per target when targets are available: the candidate list is kind-then-
                // distance sorted, so every guard in the same tick would otherwise mob the nearest one.
                auto beginOne = [&](const Cand& c) -> bool {
                    if (!alive(c.ped)) return false;
                    if (!beginPursuit(g, c, now)) return false;
                    Entity p = g.pursue;
                    const float gd = dist(coords(g.ped), coords(p));
                    g.target = p;
                    g.taskedAt = 0;
                    g.pursueLastDist = gd;
                    timelineFollow(g, p, meleeFighter(g.ped) ? 0.5f : 1.5f, now);
                    return true;
                };
                for (const Cand& c : cands) {
                    if (g.pursueActive) break;
                    bool taken = false;
                    for (const Guard& o : g_guards)
                        if (!same(o.ped, g.ped) && o.pursueActive && o.pursue.valid() && same(o.pursue, c.ped)) {
                            taken = true;
                            break;
                        }
                    if (!taken) beginOne(c);
                }
                if (!g.pursueActive)
                    for (const Cand& c : cands) {
                        if (beginOne(c)) break;
                    }
            }
            if (g.pursueActive) continue;
        }

        // fight over: back to following
        if (g_foes.empty() && !g.pursueActive) {
            if (g.target.valid()) {
                g.target = Entity{};
                g.taskedAt = 0;
                g.regrouping = g.stepping = false;
            }
        }

        // keep up
        if (g_keep && !g_hold && !g_stationed && now >= g_stationClearAt && !riding && !gv.valid() &&
            g_foes.empty() && !g.pursueActive && g.target.valid() == false) {
            const float d = dist(at, here);
            if (d > spaced(kCatchUp) && now - g.leashAt > 4.0) {
                const Vector3 to = slotPos(me, mySlot);
                ncallv(N_SET_COORDS, "SET_ENTITY_COORDS", g.ped, to, 0, 0, 0, 0, 0.f);
                ncallv(N_SET_HEADING, "SET_ENTITY_HEADING", g.ped, heading(me));
                g.leashAt = now;
                klog(0, "%s caught up (was %.0f m)", g.name.c_str(), d);
            }
        }

        // follow
        if (!g.target.valid() && !g.pursueActive && !g.regrouping && !g.stepping && !gv.valid() && !riding) {
            const Vector3 slotHere = slotPos(me, mySlot);
            const float d = dist(at, slotHere);
            const bool bolting = g.lastDist > 1.f && d > g.lastDist + spaced(1.2f) && speed(g.ped) > 3.f;
            const float pace = followPacePhys(me, d);
            bool stalled = false;
            if (d > spaced(6.f) && speed(g.ped) < 0.3f) {
                if (g.stuckSince == 0) g.stuckSince = now;
                stalled = now - g.stuckSince > 1.5;
            } else {
                g.stuckSince = 0;
            }
            if (stalled && tryClimb(g, at, now, slotHere, d, pace, gv)) {
                // a climb or a straight run was issued
            } else if (now - g.taskedAt > 1.0 || bolting) {
                taskFollow(g.ped, me, slotOffset(mySlot), pace);
                g.taskedAt = now;
            }
            g.lastDist = d;
        }

        // in line of fire: step aside
        if (!g_foes.empty()) {
            for (const Foe& f : g_foes) {
                if (!alive(f.ped)) continue;
                if (inLineOfFire(at, coords(f.ped), here)) {
                    stepAside(g, me, at, here, now);
                    break;
                }
            }
        }
    }

    // banish and forget
    for (size_t i = 0; i < g_guards.size();) {
        Guard& g = g_guards[i];
        if (g.banished) {
            knote("%s kept turning on you: sent away", g.name.c_str());
            if (alive(g.ped)) deleteGuardPed(g.ped);
            g_guards.erase(g_guards.begin() + std::ptrdiff_t(i));
            saveState();
            continue;
        }
        ++i;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// spawning, dismissing, persistence
// ---------------------------------------------------------------------------------------------------------------

int g_pending = 0;

string statePath() { return g_dir + "state.ini"; }
string settingsPath() { return g_dir + "settings.ini"; }

void saveState() {
    if (g_dir.empty()) return;
    Ini ini;
    ini.load(statePath());
    string list;
    for (const Guard& g : g_guards) {
        if (!g.ped.valid() || !isPed(g.ped)) continue;
        if (!list.empty()) list += ",";
        list += fmt("%016llX:%016llX", (unsigned long long)g.ped.a, (unsigned long long)g.ped.b);
    }
    ini.set("guards", list);
    ini.seti("pid", int(GetCurrentProcessId()));
    ini.save(statePath());
}

void loadState() {
    if (g_dir.empty()) return;
    Ini ini;
    ini.load(statePath());
    if (ini.geti("pid", 0) != int(GetCurrentProcessId())) {
        klog(0, "state.ini is from another game run: guard handles ignored");
        return;
    }
    const string list = ini.get("guards");
    if (list.empty()) return;
    size_t pos = 0;
    while (pos < list.size()) {
        size_t comma = list.find(',', pos);
        if (comma == string::npos) comma = list.size();
        const string item = list.substr(pos, comma - pos);
        pos = comma + 1;
        unsigned long long a = 0, b = 0;
        if (sscanf_s(item.c_str(), "%llx:%llx", &a, &b) != 2) continue;
        Entity e{};
        e.a = a;
        e.b = b;
        if (!isPed(e) || !alive(e) || ncall<bool>(N_IS_PLAYER, "IS_PED_A_PLAYER", e)) continue;
        Guard g;
        g.ped = e;
        g.name = fmt("Bodyguard %d", int(g_guards.size()) + 1);
        makeOurs(e);
        if (guardDownNow(e)) {
            // Adopt the ped without harden/brace/healing: resetting its health or tasking it would cancel
            // the bleed-out. It stands down until it dies, its health holds steady for kStandDownStable
            // not ragdolled, or a heal brings it back to full health (see think()). This does not heal it,
            // so a reclaim does not clear the latch.
            g.standDown = true;
            g.standDownHp = health(e);
            g.standDownDropAt = g_now;
            klog(0, "reclaimed %s already down (hp %d), standing down until death", g.name.c_str(), health(e));
        } else {
            harden(e);
            brace(e);
            setEntityHealth(e, maxHealth());
            applyClimb(e);
        }
        g_guards.push_back(g);
    }
    if (!g_guards.empty()) {
        klog(0, "reclaimed %d bodyguard(s) from state.ini", int(g_guards.size()));
        armAllAsync("reclaim");
    }
}

void loadSettings() {
    if (g_dir.empty()) return;
    Ini ini;
    ini.load(settingsPath());
    g_preset = std::max(0, std::min(ini.geti("hire_preset", g_preset), kPresetCount - 1));
    g_weapon = ini.geti("hire_weapon", g_weapon);
    g_health = std::max(0, std::min(ini.geti("hire_health", g_health), 3));
    g_count = std::max(1, std::min(ini.geti("hire_count", g_count), kMax));
    g_spacing = std::max(0, std::min(ini.geti("spacing", g_spacing), 3));
    g_defend = ini.geti("defend", g_defend ? 1 : 0) != 0;
    g_assist = ini.geti("assist", g_assist ? 1 : 0) != 0;
    g_ride = ini.geti("ride", g_ride ? 1 : 0) != 0;
    g_keep = ini.geti("keep", g_keep ? 1 : 0) != 0;
    g_espAssault = ini.geti("esp_assault", 0) != 0;
    g_gangPursue = ini.geti("gang_pursue", 0) != 0;
    g_hostilePursue = ini.geti("hostile_pursue", 0) != 0;
    g_gangTargets = std::max(0, std::min(ini.geti("gang_targets", g_gangTargets), 2));
    g_gangPoint = std::max(1, std::min(ini.geti("gang_point", g_gangPoint), kMax));
    g_gangRadius = std::max(25.f, std::min(ini.getf("gang_radius", g_gangRadius), 500.f));
    g_station = std::max(0, std::min(ini.geti("station", 0), 2));
    g_stationPatrol = std::max(0, std::min(ini.geti("station_patrol", g_stationPatrol), kMax));
    g_stationRadius = std::max(2.f, std::min(ini.getf("station_radius", g_stationRadius), 15.f));
    g_stationLeash = std::max(10.f, std::min(ini.getf("station_leash", g_stationLeash), 60.f));
    g_climb = ini.geti("climb", 0) != 0 ? 1 : 0;
    g_drop = std::max(0, std::min(ini.geti("drop", g_drop), 3));
    g_avoidWater = ini.geti("avoid_water", g_avoidWater) != 0 ? 1 : 0;
    g_climbGiveup = std::max(2, std::min(ini.geti("climb_giveup", g_climbGiveup), 10));
}

void saveSettings() {
    if (g_dir.empty()) return;
    Ini ini;
    ini.seti("hire_preset", g_preset);
    ini.seti("hire_weapon", g_weapon);
    ini.seti("hire_health", g_health);
    ini.seti("hire_count", g_count);
    ini.seti("spacing", g_spacing);
    ini.seti("defend", g_defend ? 1 : 0);
    ini.seti("assist", g_assist ? 1 : 0);
    ini.seti("ride", g_ride ? 1 : 0);
    ini.seti("keep", g_keep ? 1 : 0);
    ini.seti("esp_assault", g_espAssault ? 1 : 0);
    ini.seti("gang_pursue", g_gangPursue ? 1 : 0);
    ini.seti("hostile_pursue", g_hostilePursue ? 1 : 0);
    ini.seti("gang_targets", g_gangTargets);
    ini.seti("gang_point", g_gangPoint);
    ini.setf("gang_radius", g_gangRadius);
    ini.seti("station", g_station);
    ini.seti("station_patrol", g_stationPatrol);
    ini.setf("station_radius", g_stationRadius);
    ini.setf("station_leash", g_stationLeash);
    ini.seti("climb", g_climb);
    ini.seti("drop", g_drop);
    ini.seti("avoid_water", g_avoidWater);
    ini.seti("climb_giveup", g_climbGiveup);
    ini.save(settingsPath());
}

// ABI 1.2 (Kyuhl PR #102): Kerosene's spawn_ped loads the model itself and releases it once created,
// and it marks the new ped a mission entity so the game never despawns it. Kerosene tracks the ped in this
// addon's spawned list, which moves over on reactivate and is not cleared on deactivate; dead or game-removed
// entries are pruned lazily only when the spawn cap is reached (aliveSpawns), and otherwise drained by
// delete_spawned through dismiss, banish or the COP refusal below. delete_spawned only removes entities this
// addon's spawn calls made, from anywhere. So a guard may be deleted natively here AND by delete_spawned
// later without error, and neither path is required: dismissing natively keeps reclaimed guards
// (ViceHook-era spawns, restored from state.ini) working too. Kerosene's World > Clear Area also removes
// Kerosene-spawned peds, which alive() then prunes from the squad.
// Builds without spawn_ped fall back to ViceHook's spawnPed, kept only for the old path.
bool deleteGuardPed(const Entity& ped) {
    if (!g_api || !ped.valid()) return false;
    if (KEROSENE_API_HAS(g_api, delete_spawned)) {
        const uint64_t h[2] = {ped.a, ped.b};
        if (g_api->delete_spawned(g_ctx, h) == KEROSENE_OK) return true;
    }
    if (alive(ped)) ncallv(N_DELETE_PED, "DELETE_PED", ped);
    return !isPed(ped);
}

void spawnJob(void* user) {
    const int n = int(reinterpret_cast<intptr_t>(user));
    const Entity me = playerPed();
    if (!me.valid()) {
        g_pending = std::max(0, g_pending - n);
        return;
    }
    const Entity veh = ncall<Entity>(N_VEH_USING, "GET_VEHICLE_PED_IS_USING", me, 0);
    const int preset = g_preset < 0 || g_preset >= kPresetCount ? 0 : g_preset;
    const Preset& pr = kPresets[preset];
    int variants = 0;
    for (int k = 0; k < 3; ++k)
        if (pr.models[k]) ++variants;
    bool viaKerosene = g_api && KEROSENE_API_HAS(g_api, spawn_ped);
    int made = 0;
    for (int i = 0; i < n && variants > 0; ++i) {
        if (int(g_guards.size()) >= kMax) break;
        const int slot = int(g_guards.size()) + i;
        const char* name = pr.models[slot % variants];
        const uint64_t key = modelKey(name ? name : "");
        if (!key) continue;
        const Vector3 pos = veh.valid() ? ncall<Vector3>(N_OFFSET, "GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS", veh,
                                                         v3(slot % 2 ? 3.f : -3.f, -1.f - float(slot), 0.f))
                                        : slotPos(me, slot);
        Ped ped{};
        bool ok = false;
        int32_t rc = KEROSENE_ERROR;
        if (viaKerosene) {
            // One guard per frame at most: spread a squad over several frames rather than a burst.
            if (i > 0) WAIT(0);
            // WAIT yields the fiber: the addon may have been shut down meanwhile (shutdown clears g_api).
            // Re-check right before the only g_api use on this path; on failure stop cleanly and let the
            // tail below do the pending accounting without touching g_api (knote/klog no-op when it is null).
            if (!g_api || !KEROSENE_API_HAS(g_api, spawn_ped)) {
                viaKerosene = false;
                break;
            }
            klog(1, "spawn %d/%d: model %s requested via kerosene", i + 1, n, name);
            uint64_t h[2] = {0, 0};
            rc = g_api->spawn_ped(g_ctx, key, pos.x, pos.y, pos.z, heading(me), h);
            ped.a = h[0];
            ped.b = h[1];
            ok = rc == KEROSENE_OK && ped.valid();
            if (ok) klog(1, "spawn %d/%d: %s created %016llX:%016llX via kerosene", i + 1, n, name,
                         (unsigned long long)ped.a, (unsigned long long)ped.b);
            else klog(1, "spawn %d/%d: %s via kerosene failed rc=%d", i + 1, n, name, int(rc));
        } else {
            ncallv(N_REQUEST_MODEL, "REQUEST_MODEL", key, 0);
            bool loaded = false;
            bool apiLost = false;
            for (int w = 0; w < 6000; w += 50) {
                if (ncall<bool>(N_MODEL_LOADED, "HAS_MODEL_LOADED", key)) {
                    loaded = true;
                    break;
                }
                WAIT(50);
                // Same shutdown race: WAIT(50) can hand the fiber back after g_api was cleared.
                if (!g_api) {
                    apiLost = true;
                    break;
                }
            }
            if (apiLost) break;
            klog(1, "spawn %d/%d: model %s %s via vicehook", i + 1, n, name, loaded ? "loaded" : "didn't report loaded; creating anyway");
            const bool madePed = spawnPed(key, pos, heading(me), &ped);
            ncallv(N_MODEL_UNNEEDED, "SET_MODEL_AS_NO_LONGER_NEEDED", key);
            ok = madePed && ped.valid();
            if (ok) klog(1, "spawn %d/%d: %s created %016llX:%016llX via vicehook", i + 1, n, name,
                         (unsigned long long)ped.a, (unsigned long long)ped.b);
            else klog(1, "spawn %d/%d: %s via vicehook failed", i + 1, n, name);
            if (i + 1 < n) {
                WAIT(0);
                // The next iteration, if any, re-checks before using g_api; nothing below uses it here.
            }
        }
        if (!ok) continue;
        ncallv(N_SET_VISIBLE, "SET_ENTITY_VISIBLE", ped, 1);
        const uint32_t side = ncall<uint32_t>(N_REL_GROUP, "GET_PED_RELATIONSHIP_GROUP_HASH", ped);
        const uint32_t home = ncall<uint32_t>(N_REL_DEFAULT, "GET_PED_RELATIONSHIP_GROUP_DEFAULT_HASH", ped);
        if (side == joaat("COP") || home == joaat("COP")) {
            deleteGuardPed(ped);
            klog(1, "%s is a law model: refused", name);
            continue;
        }
        Guard g;
        g.ped = ped;
        g.name = fmt("%s %d", pr.label, int(g_guards.size()) + 1);
        enlist(ped, true);
        // Items through Kerosene's ped_give_weapon (worker fiber here, inside this post_job): melee items
        // for the Melee setting (first equipped), or the collection's missing guns. With the Melee setting,
        // take every firearm off the guard first, while it is still in this job and before the tick can give
        // it anything: the combat AI picks the best weapon it holds, so a melee it merely carries loses to a
        // gun it also carries (0.1.3). None of this may run on the tick; arming elsewhere stays off. The gives
        // and the removes wait, so re-check g_api after each of them.
        int stripped = 0;
        if (weaponSet() == kWeaponMelee) stripped = removeFirearmsViaKerosene(ped);
        if (!g_api) break;  // shut down during the remove: stop without touching g_api again
        const int given = armItemsViaKerosene(ped);
        if (!g_api) break;  // shut down during the give: stop without touching g_api again
        if (weaponSet() == kWeaponMelee) {
            // What is still carried decides the log line: a gun that survived the spawn-time strip usually
            // has no body object yet, so the remove skipped it (weapons.cpp:241-245). Say so rather than
            // loop; the on-demand strip takes it in play once it is held.
            const CarriedProbe left = probeCarried(ped);
            if (stripped > 0 && left.guns.empty())
                klog(0, "spawn %d/%d: firearms removed %d (kept: %zu melee)", i + 1, n, stripped, left.melee.size());
            else if (stripped > 0)
                klog(0, "spawn %d/%d: firearms removed %d, %zu still carried (no body object yet?)",
                     i + 1, n, stripped, left.guns.size());
            else if (!left.guns.empty())
                klog(0, "spawn %d/%d: firearms none removed, %zu still carried (no body object yet?)",
                     i + 1, n, left.guns.size());
            else klog(0, "spawn %d/%d: firearms none found", i + 1, n);
        }
        if (given > 0) klog(0, "spawn %d/%d: armed (collection, %d items via kerosene)", i + 1, n, given);
        else klog(0, "spawn %d/%d: armed (collection)", i + 1, n);
        if (veh.valid() && g_ride) seat(g, veh);
        g_guards.push_back(g);
        ++made;
        saveState();
    }
    g_pending = std::max(0, g_pending - n);
    if (made == 0) knote("No bodyguard could be spawned");
    else if (made == 1) knote("Bodyguard ready");
    else knote("%d bodyguards ready", made);
    klog(0, "spawn: %d hired, %d in the squad", made, int(g_guards.size()));
}

void spawnSquad(int n) {
    if (!g_api) return;
    const int room = kMax - int(g_guards.size()) - g_pending;
    if (room <= 0) {
        knote("Squad is full");
        return;
    }
    n = std::min(n, room);
    if (n <= 0) return;
    g_pending += n;
    if (g_api->post_job(g_ctx, "spawn", spawnJob, reinterpret_cast<void*>(intptr_t(n))) != KEROSENE_OK) {
        g_pending -= n;
        knote("Could not queue the spawn");
    }
}

void dismissAll() {
    if (g_stationed) exitStation("dismissed", g_now);
    for (Guard& g : g_guards)
        if (alive(g.ped)) deleteGuardPed(g.ped);
    g_guards.clear();
    g_foes.clear();
    g_memo.clear();
    saveState();
    knote("Bodyguards dismissed");
}

void armJob(void*) {
    vector<Entity> handles;
    for (const Guard& g : g_guards)
        if (alive(g.ped) && !g.standDown) handles.push_back(g.ped);
    for (const Entity& e : handles)
        if (isPed(e) && alive(e) && !guardStandDown(e)) armNow(e);
}

void armAllAsync(const char* why) {
    if (!g_api) return;
    if (g_api->post_job(g_ctx, why ? why : "arm", armJob, nullptr) != KEROSENE_OK) klog(1, "arm job could not be queued");
}

void dumpState() {
    const uint64_t check = modelKey("player_story000_00");
    klog(0, "Bodyguards+ state: %d guards (%d alive), %d foes, %d pursuing, %d pending, kill %d, off natives %d",
         int(g_guards.size()), aliveCount(), int(g_foes.size()), pursuingCount(), g_pending, gd::g_kill ? 1 : 0,
         gd::g_offCount);
    if (check != 0x6B13B6B43F959856ull) klog(2, "modelKey self-check FAILED: 0x%016llX", (unsigned long long)check);
    for (const Guard& g : g_guards) {
        if (!alive(g.ped)) {
            klog(0, "  %s: down", g.name.c_str());
            continue;
        }
        const Vector3 at = coords(g.ped);
        klog(0, "  %s: hp %d at %.1f,%.1f,%.1f %s%s", g.name.c_str(), health(g.ped), at.x, at.y, at.z,
             g.pursueActive ? "pursuing " : "", g.pursueActive ? (g.pursueKind == kKindGang ? "gang" : "hostile") : "");
    }
    for (const Foe& f : g_foes)
        if (alive(f.ped)) klog(0, "  foe 0x%016llX%s", (unsigned long long)f.ped.a, f.direct ? " (direct)" : "");
    klog(0, "  targeting: hostile %d, gang %d, esp %d, climb %d, station %d", g_hostilePursue ? 1 : 0,
         g_gangPursue ? 1 : 0, g_espAssault ? 1 : 0, g_climb, g_station);
}

// ---------------------------------------------------------------------------------------------------------------
// menus (Kerosene addon API, ABI 1.1)
// ---------------------------------------------------------------------------------------------------------------

KeroMenu g_root = 0, g_status = 0, g_hire = 0, g_orders = 0, g_behaviour = 0, g_targets = 0, g_stationPage = 0,
         g_climbPage = 0, g_guardsPage = 0, g_diag = 0;
bool g_built = false;

void guardText(void* user, char* out, uint32_t cap) {
    const int i = int(reinterpret_cast<intptr_t>(user));
    if (i < 0 || i >= int(g_guards.size())) {
        snprintf(out, cap, "-");
        return;
    }
    const Guard& g = g_guards[i];
    if (g.deadAt != 0 || !alive(g.ped)) {
        snprintf(out, cap, "Down");
        return;
    }
    snprintf(out, cap, "HP %d  %.0f m", health(g.ped), dist(coords(g.ped), coords(playerPed())));
}
void statusOrders(void*, char* out, uint32_t cap) {
    const char* s = g_hold ? "Holding position" : g_stationed ? "Waiting outside" : g_inside ? "You are inside" : "Following you";
    snprintf(out, cap, "%s", s);
}
void statusGuards(void*, char* out, uint32_t cap) { snprintf(out, cap, "%d / %d", aliveCount(), kMax); }
void statusWeapons(void*, char* out, uint32_t cap) {
    const int set = weaponSet();
    const char* s = set == kWeaponNone ? "Own weapons" : set == kWeaponMelee ? "Melee" : kSetLabels[set];
    snprintf(out, cap, "%s", s);
}
void targetsInfo(void*, char* out, uint32_t cap) {
    int count = 0;
    vector<Entity> peds;
    nearbyPeds(g_gangRadius, 32, peds);
    for (const Entity& p : peds)
        if (hostileToUs(p)) ++count;
    snprintf(out, cap, "%d hostile nearby, %d pursuing", count, pursuingCount());
}
void stationInfo(void*, char* out, uint32_t cap) {
    snprintf(out, cap, "%s", g_station == 2 ? "Patrol" : g_station == 1 ? "Wait outside" : "Off");
}
void climbInfo(void*, char* out, uint32_t cap) { snprintf(out, cap, "%s", g_climb ? "On" : "Off"); }
void diagInfo(void*, char* out, uint32_t cap) {
    snprintf(out, cap, "%d off, kill %s", gd::g_offCount, gd::g_kill ? "on" : "off");
}

int weaponListIndex() {
    if (g_weapon == kWeaponNone) return 5;
    if (g_weapon == kWeaponMelee) return 4;
    return g_weapon < 0 || g_weapon >= kSetCount ? 0 : g_weapon;
}

void onWeaponList(void*, int32_t v) {
    if (v < 0 || v > 5) return;
    g_weapon = v < 4 ? v : v == 4 ? kWeaponMelee : kWeaponNone;
    armAllAsync("weapons");
    saveSettings();
}

void buildMenus() {
    if (g_built) return;
    const char* const kWeaponOptions[] = {"Basic", "Gunslinger", "Heavy", "Stealth", "Melee", "Own Weapons"};
    const char* const kGangOptions[] = {"All gang", "Threatening only", "By gang label"};
    const char* const kStationOptions[] = {"Off", "Wait outside", "Patrol"};
    const char* const kYesNo[] = {"Off", "On"};
    const char* presetLabels[kPresetCount];
    for (int i = 0; i < kPresetCount; ++i) presetLabels[i] = kPresets[i].label;

    g_root = g_api->menu_create(g_ctx, "Bodyguards+");
    g_status = g_api->menu_create(g_ctx, "Bodyguards+ - Status");
    g_hire = g_api->menu_create(g_ctx, "Bodyguards+ - Hire");
    g_orders = g_api->menu_create(g_ctx, "Bodyguards+ - Orders");
    g_behaviour = g_api->menu_create(g_ctx, "Bodyguards+ - Behaviour");
    g_targets = g_api->menu_create(g_ctx, "Bodyguards+ - Targets & Pursuit");
    g_stationPage = g_api->menu_create(g_ctx, "Bodyguards+ - When You Go Inside");
    g_climbPage = g_api->menu_create(g_ctx, "Bodyguards+ - Climb & Vault");
    g_guardsPage = g_api->menu_create(g_ctx, "Bodyguards+ - Your Guards");
    g_diag = g_api->menu_create(g_ctx, "Bodyguards+ - Diagnostics");

    // root: quick actions first
    g_api->add_action(g_ctx, g_root, "Spawn Squad", "Spawn a full squad with the Hire settings.", [](void*) { spawnSquad(g_count); }, nullptr);
    g_api->add_int(g_ctx, g_root, "Squad Size", "How many guards Spawn Squad hires at once.", g_count, 1, kMax, 1, "%d",
                   [](void*, int32_t v) { g_count = std::max(1, std::min(int(v), kMax)); saveSettings(); }, nullptr);
    g_api->add_list(g_ctx, g_root, "Weapons", "What new guards carry.", kWeaponOptions, 6, weaponListIndex(), onWeaponList, nullptr);
    g_api->add_action(g_ctx, g_root, "Attack Aimed Target", "Send every guard at the ped you are aiming at.", [](void*) {
        const Entity t = recentAimed(20.0);
        if (!t.valid() || !alive(t) || isGuard(t)) {
            knote("No live aimed ped");
            return;
        }
        markFoe(t, g_now, true, true, true);
        for (Guard& g : g_guards)
            if (alive(g.ped) && !g.standDown) fight(g, t, g_now, true, false);
        knote("Guards attack the aimed ped");
    }, nullptr);
    g_api->add_action(g_ctx, g_root, "Follow Me", "Guards drop their orders and follow you again.", [](void*) {
        if (g_stationed) exitStation("follow", g_now);
        g_hold = false;
        g_foes.clear();
        for (size_t i = 0; i < g_guards.size(); ++i) {
            Guard& g = g_guards[i];
            if (!alive(g.ped) || g.standDown) continue;  // standing down: no tasking (menu orders too)
            g.target = Entity{};
            g.pursueActive = false;
            clearTasks(g.ped, false);
            taskFollow(g.ped, playerPed(), slotOffset(int(i)), 2.f);
            g.taskedAt = g_now;
        }
        regroup();
        knote("Guards follow you");
    }, nullptr);
    g_api->add_action(g_ctx, g_root, "Hold Position", "Guards stay where they are and stop following.", [](void*) {
        if (g_stationed) exitStation("hold", g_now);
        g_hold = true;
        for (Guard& g : g_guards) {
            if (!alive(g.ped) || g.standDown) continue;  // standing down: no tasking (menu orders too)
            ncallv(N_LEAVE_GROUP, "REMOVE_PED_FROM_GROUP", g.ped);
            clearTasks(g.ped, false);
            taskStand(g.ped);
        }
        knote("Guards hold position");
    }, nullptr);
    g_api->add_action(g_ctx, g_root, "Bring Guards to Me", "Teleport every guard on foot to your formation.", [](void*) {
        if (g_stationed) exitStation("bring", g_now);
        for (size_t i = 0; i < g_guards.size(); ++i) {
            Guard& g = g_guards[i];
            if (!alive(g.ped) || g.standDown) continue;  // standing down: no tasking (menu orders too)
            if (ncall<bool>(N_IN_ANY_VEH, "IS_PED_IN_ANY_VEHICLE", g.ped, 0, 0, 0)) continue;
            ncallv(N_SET_COORDS, "SET_ENTITY_COORDS", g.ped, slotPos(playerPed(), int(i)), 0, 0, 0, 0, 0.f);
            ncallv(N_SET_HEADING, "SET_ENTITY_HEADING", g.ped, heading(playerPed()));
        }
        knote("Guards brought to you");
    }, nullptr);
    g_api->add_action(g_ctx, g_root, "Dismiss All", "Delete every guard and clear the saved squad.", [](void*) { dismissAll(); }, nullptr);

    g_api->add_link(g_ctx, g_root, "Status", "How the squad is doing right now.", g_status);
    g_api->add_link(g_ctx, g_root, "Hire", "Spawn or recruit guards and choose what they carry.", g_hire);
    g_api->add_link(g_ctx, g_root, "Orders", "Attack, follow, hold, come back or dismiss.", g_orders);
    g_api->add_link(g_ctx, g_root, "Behaviour", "Defend, back up your shots, ride along, keep up, spacing.", g_behaviour);
    g_api->add_link(g_ctx, g_root, "Targets & Pursuit", "Auto-attack, pursuit, gang targets and radius.", g_targets);
    g_api->add_link(g_ctx, g_root, "When You Go Inside", "Wait or patrol outside while you are inside (experimental).", g_stationPage);
    g_api->add_link(g_ctx, g_root, "Climb & Vault", "Stuck guards climb, vault and drop (experimental).", g_climbPage);
    g_api->add_link(g_ctx, g_root, "Your Guards", "Every guard's health and distance.", g_guardsPage);
    g_api->add_link(g_ctx, g_root, "Diagnostics", "State dump, arm, rearm and the native kill switch.", g_diag);

    g_api->add_info(g_ctx, g_status, "Orders", "What the squad is doing.", statusOrders, nullptr);
    g_api->add_info(g_ctx, g_status, "Guards", "Alive guards in the squad.", statusGuards, nullptr);
    g_api->add_info(g_ctx, g_status, "Weapons", "The loadout new guards get.", statusWeapons, nullptr);

    g_api->add_list(g_ctx, g_hire, "Guard Type", "Which models Spawn Squad hires.", presetLabels, uint32_t(kPresetCount),
                    g_preset, [](void*, int32_t v) { g_preset = std::max(0, std::min(int(v), kPresetCount - 1)); saveSettings(); }, nullptr);
    g_api->add_list(g_ctx, g_hire, "Weapons", "What new guards carry.", kWeaponOptions, 6, weaponListIndex(), onWeaponList, nullptr);
    g_api->add_list(g_ctx, g_hire, "Toughness", "How much health a guard gets.", kHealthNames, 4, g_health,
                    [](void*, int32_t v) { g_health = std::max(0, std::min(int(v), 3)); applyHealth(); saveSettings(); }, nullptr);
    g_api->add_int(g_ctx, g_hire, "Squad Size", "How many guards Spawn Squad hires at once.", g_count, 1, kMax, 1, "%d",
                   [](void*, int32_t v) { g_count = std::max(1, std::min(int(v), kMax)); saveSettings(); }, nullptr);
    g_api->add_action(g_ctx, g_hire, "Spawn Squad", "Spawn a full squad.", [](void*) { spawnSquad(g_count); }, nullptr);
    g_api->add_action(g_ctx, g_hire, "Spawn One Bodyguard", "Spawn a single guard.", [](void*) { spawnSquad(1); }, nullptr);
    g_api->add_action(g_ctx, g_hire, "Recruit Aimed Ped", "Make the ped you are aiming at join your squad.", [](void*) {
        const Entity t = recentAimed(20.0);
        if (!t.valid() || !alive(t)) {
            knote("No live aimed ped");
            return;
        }
        if (isGuard(t) || same(t, playerPed()) || ncall<bool>(N_IS_PLAYER, "IS_PED_A_PLAYER", t)) {
            knote("That ped can't be recruited");
            return;
        }
        if (int(g_guards.size()) >= kMax) {
            knote("Squad is full");
            return;
        }
        clearTasks(t, true);
        Guard g;
        g.ped = t;
        g.name = fmt("Recruit %d", int(g_guards.size()) + 1);
        enlist(t, true);
        g_guards.push_back(g);
        for (size_t i = 0; i < g_foes.size();) {
            if (same(g_foes[i].ped, t)) g_foes.erase(g_foes.begin() + std::ptrdiff_t(i));
            else ++i;
        }
        armAllAsync("recruit");
        saveState();
        knote("That ped works for you now");
    }, nullptr);

    g_api->add_action(g_ctx, g_orders, "Attack Aimed Target", "Send every guard at the aimed ped.", [](void*) {
        const Entity t = recentAimed(20.0);
        if (!t.valid() || !alive(t) || isGuard(t)) {
            knote("No live aimed ped");
            return;
        }
        markFoe(t, g_now, true, true, true);
        for (Guard& g : g_guards)
            if (alive(g.ped) && !g.standDown) fight(g, t, g_now, true, false);
    }, nullptr);
    g_api->add_action(g_ctx, g_orders, "Follow Me", "Drop their orders and follow you.", [](void*) {
        if (g_stationed) exitStation("follow", g_now);
        g_hold = false;
        for (size_t i = 0; i < g_guards.size(); ++i) {
            Guard& g = g_guards[i];
            if (!alive(g.ped) || g.standDown) continue;  // standing down: no tasking (menu orders too)
            g.target = Entity{};
            clearTasks(g.ped, false);
            taskFollow(g.ped, playerPed(), slotOffset(int(i)), 2.f);
            g.taskedAt = g_now;
        }
    }, nullptr);
    g_api->add_action(g_ctx, g_orders, "Hold Position", "Guards stay and stop following.", [](void*) {
        if (g_stationed) exitStation("hold", g_now);
        g_hold = true;
        for (Guard& g : g_guards) {
            if (!alive(g.ped) || g.standDown) continue;  // standing down: no tasking (menu orders too)
            ncallv(N_LEAVE_GROUP, "REMOVE_PED_FROM_GROUP", g.ped);
            clearTasks(g.ped, false);
            taskStand(g.ped);
        }
    }, nullptr);
    g_api->add_action(g_ctx, g_orders, "Bring Guards to Me", "Teleport guards on foot to your formation.", [](void*) {
        if (g_stationed) exitStation("bring", g_now);
        for (size_t i = 0; i < g_guards.size(); ++i) {
            Guard& g = g_guards[i];
            if (!alive(g.ped) || g.standDown || ncall<bool>(N_IN_ANY_VEH, "IS_PED_IN_ANY_VEHICLE", g.ped, 0, 0, 0)) continue;
            ncallv(N_SET_COORDS, "SET_ENTITY_COORDS", g.ped, slotPos(playerPed(), int(i)), 0, 0, 0, 0, 0.f);
        }
    }, nullptr);
    g_api->add_action(g_ctx, g_orders, "Dismiss All", "Delete every guard.", [](void*) { dismissAll(); }, nullptr);

    g_api->add_toggle(g_ctx, g_behaviour, "Defend You", "Attack anyone fighting or shooting you.", g_defend ? 1 : 0,
                      [](void*, int32_t v) { g_defend = v != 0; saveSettings(); }, nullptr);
    g_api->add_toggle(g_ctx, g_behaviour, "Back Up Your Shots", "Treat the ped you shoot at as a foe.", g_assist ? 1 : 0,
                      [](void*, int32_t v) { g_assist = v != 0; saveSettings(); }, nullptr);
    g_api->add_toggle(g_ctx, g_behaviour, "Ride With You", "Guards take free seats in your vehicle.", g_ride ? 1 : 0,
                      [](void*, int32_t v) { g_ride = v != 0; saveSettings(); }, nullptr);
    g_api->add_toggle(g_ctx, g_behaviour, "Keep Up", "Move a guard back to you after a teleport.", g_keep ? 1 : 0,
                      [](void*, int32_t v) { g_keep = v != 0; saveSettings(); }, nullptr);
    g_api->add_list(g_ctx, g_behaviour, "Formation Spacing", "How wide the formation is.", kSpacingNames, 4, g_spacing,
                    [](void*, int32_t v) { g_spacing = std::max(0, std::min(int(v), 3)); saveSettings(); }, nullptr);

    g_api->add_toggle(g_ctx, g_targets, "Auto-attack Hostiles", "Add peds hostile to you to the foe list automatically.",
                      g_espAssault ? 1 : 0, [](void*, int32_t v) { g_espAssault = v != 0; saveSettings(); }, nullptr);
    g_api->add_toggle(g_ctx, g_targets, "Pursue Hostiles", "Chase peds fighting you or your guards.", g_hostilePursue ? 1 : 0,
                      [](void*, int32_t v) { g_hostilePursue = v != 0; saveSettings(); }, nullptr);
    g_api->add_toggle(g_ctx, g_targets, "Pursue Gang Peds", "Chase peds whose group hates you (see README).", g_gangPursue ? 1 : 0,
                      [](void*, int32_t v) { g_gangPursue = v != 0; saveSettings(); }, nullptr);
    g_api->add_list(g_ctx, g_targets, "Gang Targets", "All hated peds, only ones already threatening, or by Kerosene's gang label regardless of relation.", kGangOptions, 3,
                    g_gangTargets, [](void*, int32_t v) { g_gangTargets = std::max(0, std::min(int(v), 2)); saveSettings(); }, nullptr);
    g_api->add_int(g_ctx, g_targets, "Point Guards", "How many guards may chase at once.", g_gangPoint, 1, kMax, 1, "%d",
                   [](void*, int32_t v) { g_gangPoint = std::max(1, std::min(int(v), kMax)); saveSettings(); }, nullptr);
    g_api->add_int(g_ctx, g_targets, "Pursuit Radius", "How far a target may be to start or continue a pursuit.", int(g_gangRadius), 25, 500, 5,
                   "%d m", [](void*, int32_t v) { g_gangRadius = std::max(25.f, std::min(float(v), 500.f)); saveSettings(); }, nullptr);
    g_api->add_info(g_ctx, g_targets, "Pursuit", "Hostiles nearby and guards pursuing.", targetsInfo, nullptr);

    g_api->add_list(g_ctx, g_stationPage, "Mode", "What guards do while you are inside.", kStationOptions, 3, g_station,
                    [](void*, int32_t v) { g_station = std::max(0, std::min(int(v), 2)); saveSettings(); }, nullptr);
    g_api->add_int(g_ctx, g_stationPage, "Guards Who Patrol", "How many walk the loop; the rest wait at the door.", g_stationPatrol, 0, kMax, 1, "%d",
                   [](void*, int32_t v) { g_stationPatrol = std::max(0, std::min(int(v), kMax)); saveSettings(); }, nullptr);
    g_api->add_int(g_ctx, g_stationPage, "Patrol Radius", "How far patrolling guards walk from the entrance.", int(g_stationRadius), 2, 15, 1, "%d m",
                   [](void*, int32_t v) { g_stationRadius = std::max(2.f, std::min(float(v), 15.f)); saveSettings(); }, nullptr);
    g_api->add_int(g_ctx, g_stationPage, "Defend Radius", "A stationed guard only fights foes this close to its post.", int(g_stationLeash), 10, 60, 5, "%d m",
                   [](void*, int32_t v) { g_stationLeash = std::max(10.f, std::min(float(v), 60.f)); saveSettings(); }, nullptr);
    g_api->add_info(g_ctx, g_stationPage, "Mode", "Current station mode.", stationInfo, nullptr);

    g_api->add_list(g_ctx, g_climbPage, "Enabled", "Let stuck guards climb and vault. Natives are unverified; every call is guarded.",
                    kYesNo, 2, g_climb, [](void*, int32_t v) { g_climb = v != 0 ? 1 : 0; applyClimbAll(); saveSettings(); }, nullptr);
    g_api->add_int(g_ctx, g_climbPage, "Drop From Ledges", "How far a stuck guard may deliberately drop; 0 never.", g_drop, 0, 3, 1, "%d m",
                   [](void*, int32_t v) { g_drop = std::max(0, std::min(int(v), 3)); saveSettings(); }, nullptr);
    g_api->add_toggle(g_ctx, g_climbPage, "Avoid Water", "Refuse a climb or drop when water is involved.", g_avoidWater ? 1 : 0,
                      [](void*, int32_t v) { g_avoidWater = v != 0 ? 1 : 0; saveSettings(); }, nullptr);
    g_api->add_int(g_ctx, g_climbPage, "Climb Give Up", "How long a stuck guard keeps trying.", g_climbGiveup, 2, 10, 1, "%d s",
                   [](void*, int32_t v) { g_climbGiveup = std::max(2, std::min(int(v), 10)); saveSettings(); }, nullptr);
    g_api->add_info(g_ctx, g_climbPage, "Enabled", "Current climb setting.", climbInfo, nullptr);

    for (int i = 0; i < kMax; ++i) {
        static char labels[kMax][16];
        snprintf(labels[i], sizeof labels[i], "Guard %d", i + 1);
        g_api->add_info(g_ctx, g_guardsPage, labels[i], "Health and distance.", guardText,
                        reinterpret_cast<void*>(intptr_t(i)));
    }

    g_api->add_info(g_ctx, g_diag, "Status", "Native faults and the kill switch.", diagInfo, nullptr);
    g_api->add_action(g_ctx, g_diag, "Dump State", "Log the squad, foes and settings.", [](void*) { dumpState(); }, nullptr);
    g_api->add_action(g_ctx, g_diag, "Arm Now", "Give every guard the selected weapons.", [](void*) { armAllAsync("arm"); }, nullptr);
    g_api->add_action(g_ctx, g_diag, "Rearm", "Give every guard the selected weapon collection again (melee items are never given).", [](void*) { armAllAsync("rearm"); }, nullptr);
    g_api->add_toggle(g_ctx, g_diag, "Native Kill Switch", "Stop every native call from this addon.", gd::g_kill ? 1 : 0,
                      [](void*, int32_t v) { killSwitch(v != 0); }, nullptr);
    g_api->add_action(g_ctx, g_diag, "Clear Native Faults", "Forget natives marked off and try them again.", [](void*) { resetFaults(); }, nullptr);

    g_built = true;
}

// ---------------------------------------------------------------------------------------------------------------
// tick and exports
// ---------------------------------------------------------------------------------------------------------------

void onTick(void*, double dt) {
    if (!g_api) return;
    if (dt > 0.0) g_now += dt > 1.0 ? 1.0 : dt;
    if (!g_loaded) {
        if (!playerPed().valid()) return;
        loadState();
        g_loaded = true;
    }
    if (g_now < g_nextThink) return;
    g_nextThink = g_now + 0.25;
    think(g_now);
}

}  // namespace

extern "C" KEROSENE_EXPORT int32_t KEROSENE_CALL kerosene_addon_info(KeroseneAddonInfoV1* out) {
    if (!out) return KEROSENE_BAD_ARG;
    out->size = sizeof(KeroseneAddonInfoV1);
    out->abi_major = KEROSENE_ADDON_ABI_MAJOR;
    out->abi_minor = KEROSENE_ADDON_ABI_MINOR;
    out->flags = 0;
    snprintf(out->id, sizeof out->id, "io.github.atatotata.bodyguardsplus");
    snprintf(out->name, sizeof out->name, "Bodyguards+");
    snprintf(out->version, sizeof out->version, "0.1.8");
    return KEROSENE_OK;
}

extern "C" KEROSENE_EXPORT int32_t KEROSENE_CALL kerosene_addon_init(const KeroseneApiV1* api) {
    if (!api) return KEROSENE_BAD_ARG;
    // Require only the stock ABI 1.2 prefix this addon calls unconditionally (register_tick, post_job,
    // the menu builders, notify, log, get_data_dir): the vendored header is the World-API fork's ABI 1.3
    // superset, and a full-size check would refuse stock Kerosene 0.13.1 (minor 2, the shorter table, but
    // a byte-identical prefix). Every fork field is behind KEROSENE_API_HAS at its use site.
    if (api->abi_major != KEROSENE_ADDON_ABI_MAJOR || !KEROSENE_API_HAS(api, register_tick) ||
        !KEROSENE_API_HAS(api, post_job) || !KEROSENE_API_HAS(api, menu_create) ||
        !KEROSENE_API_HAS(api, add_action) || !KEROSENE_API_HAS(api, add_toggle) ||
        !KEROSENE_API_HAS(api, add_int) || !KEROSENE_API_HAS(api, add_list) ||
        !KEROSENE_API_HAS(api, add_link) || !KEROSENE_API_HAS(api, add_info) ||
        !KEROSENE_API_HAS(api, notify) || !KEROSENE_API_HAS(api, log) ||
        !KEROSENE_API_HAS(api, get_data_dir))
        return KEROSENE_UNSUPPORTED_ABI;
    g_api = api;
    g_ctx = api->context;
    char dir[512] = {0};
    if (api->get_data_dir(g_ctx, dir, sizeof dir) == KEROSENE_OK) g_dir = dir;
    if (!g_dir.empty() && g_dir.back() != '\\' && g_dir.back() != '/') g_dir += '\\';
    loadSettings();
    buildMenus();
    api->register_tick(g_ctx, onTick, nullptr);
    klog(0, "Bodyguards+ %s ready (Kerosene %s, ABI %u.%u, game %u)", "0.1.8",
         api->kerosene_version ? api->kerosene_version : "?", api->abi_major, api->abi_minor, api->game_build);
    return KEROSENE_OK;
}

extern "C" KEROSENE_EXPORT void KEROSENE_CALL kerosene_addon_shutdown(void) {
    g_api = nullptr;
    g_ctx = nullptr;
}



