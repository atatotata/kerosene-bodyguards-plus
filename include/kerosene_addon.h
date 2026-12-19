/* Kerosene addon API, version 1.2 (Kerosene 0.12.1 and later; 1.0 and 1.1: Kerosene 0.10.0 and later). See docs/ADDONS.md.
 * By NaVAWU (github.com/NaVAWU), pull request #30. 1.2, spawning through Kerosene: Kyuhl (github.com/Kyuhl), pull request #102.
 * This fork (ABI 1.3, minor 3) also appends the World API after Kyuhl's seven 1.2 fields: everything from player_pos down. Check
 * KEROSENE_API_HAS(api, field) before using it; upstream 0.12.1+ has a shorter table (minor 2) and the check is false.
 * An addon exports kerosene_addon_info and kerosene_addon_init (required) and kerosene_addon_shutdown (optional).
 * Everything runs on Kerosene's UI fiber: return quickly and never wait. Use post_job for work that must wait. */
#ifndef KEROSENE_ADDON_H
#define KEROSENE_ADDON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The API table only grows within a major version; check api->size before using newer fields. */
#define KEROSENE_ADDON_ABI_MAJOR 1u
#define KEROSENE_ADDON_ABI_MINOR 3u

#if defined(_WIN32)
#define KEROSENE_CALL __cdecl
#define KEROSENE_EXPORT __declspec(dllexport)
#else
#define KEROSENE_CALL
#define KEROSENE_EXPORT
#endif

/* Return codes. Zero is success. */
enum {
    KEROSENE_OK = 0,
    KEROSENE_ERROR = 1,  /* something failed; see ViceHook.log */
    KEROSENE_BAD_ARG = 2,  /* null or out-of-range argument */
    KEROSENE_BAD_HANDLE = 3,  /* the handle isn't yours or is gone */
    KEROSENE_QUEUE_FULL = 4,  /* too many pending jobs; try later */
    KEROSENE_UNSUPPORTED_ABI = 5,  /* built for an ABI Kerosene doesn't support */
    KEROSENE_DUPLICATE_ID = 6,  /* another addon already uses this id */
    KEROSENE_LIMIT = 7,  /* a size or count limit was reached */
    KEROSENE_NOT_ACTIVE = 8,  /* the addon is off, faulted or going away */
    KEROSENE_NOT_IN_JOB = 9,  /* (ABI 1.2) the call must be made from inside one of your own post_job jobs */
    KEROSENE_WRONG_FIBER = KEROSENE_NOT_IN_JOB  /* World API spelling of the same code */
};

/* Why kerosene_addon_init is being called (api->init_reason). */
enum {
    KEROSENE_INIT_FIRST_START = 0,
    KEROSENE_INIT_KEROSENE_RELOAD = 1,   /* reserved: not sent yet */
    KEROSENE_INIT_OWNERSHIP_CHANGE = 2,  /* reserved: not sent yet */
    KEROSENE_INIT_REENABLED = 3          /* the user switched the addon (or all addons) back on */
};

/* Item badges for item_set_badge. */
enum { KEROSENE_BADGE_NONE = 0, KEROSENE_BADGE_EXP = 1, KEROSENE_BADGE_NA = 2 };

/* Levels for log. */
enum { KEROSENE_LOG_INFO = 0, KEROSENE_LOG_WARNING = 1, KEROSENE_LOG_ERROR = 2 };

/* Text limits (fixed): longer text is cut. The MAX_MENUS, MAX_ITEMS_PER_MENU and MAX_SUBSCRIPTIONS values are the defaults of
 * limits the user can change in Addon Settings > Limits; a call over a limit returns 0 and a line is logged once. */
enum {
    KEROSENE_MAX_ID = 64,
    KEROSENE_MAX_LABEL = 96,
    KEROSENE_MAX_DESCRIPTION = 512,
    KEROSENE_MAX_OPTION = 96,
    KEROSENE_MAX_OPTIONS = 128,
    KEROSENE_MAX_MENUS = 32,
    KEROSENE_MAX_ITEMS_PER_MENU = 128,
    KEROSENE_MAX_TEXT = 128
};

/* Events (ABI 1.1). Advisory: an addon is told, and cannot cancel or change anything. Delivered on the UI fiber. */
enum {
    KEROSENE_EVENT_MENU_OPENED = 1,
    KEROSENE_EVENT_MENU_CLOSED = 2,
    KEROSENE_EVENT_ENTITY_SPAWNED = 3,        /* data: KeroEntitySpawnedV1, for a ped or vehicle Kerosene created */
    KEROSENE_EVENT_PLAYER_MODEL_CHANGED = 4,  /* data: KeroModelChangedV1 */
    KEROSENE_EVENT_EFFECTS_OFF = 5,           /* "Turn Everything Off" was pressed: switch off what your addon applies */
    KEROSENE_EVENT_DATA_RELOADED = 6,         /* "Reload Data Files" finished (vehicle, ped, bookmark and location lists) */
    KEROSENE_EVENT_TELEPORTED = 7,            /* data: KeroTeleportedV1, after Kerosene moved the player to a place and landed */
    KEROSENE_EVENT_CLEAN_MODE_CHANGED = 8     /* data: KeroCleanModeV1 */
};
/* KEROSENE_ENTITY_OBJECT (ABI 1.2) is for model_kind and spawn_object only: KEROSENE_EVENT_ENTITY_SPAWNED is never sent for an object. */
enum { KEROSENE_ENTITY_PED = 0, KEROSENE_ENTITY_VEHICLE = 1, KEROSENE_ENTITY_OBJECT = 2 };
enum { KEROSENE_MAX_SUBSCRIPTIONS = 32 };

typedef struct KeroEventV1 {
    uint32_t size;       /* sizeof(KeroEventV1) */
    uint32_t type;       /* KEROSENE_EVENT_* */
    double time;         /* seconds, the clock Kerosene uses */
    const void* data;    /* the event's struct, or null; valid only during the callback */
    uint32_t data_size;
} KeroEventV1;

typedef struct KeroEntitySpawnedV1 {
    uint32_t kind;       /* KEROSENE_ENTITY_* */
    uint64_t model;      /* the 64-bit model key */
    uint64_t entity[2];  /* the game's 16-byte entity reference; check it still exists before using it later */
} KeroEntitySpawnedV1;

typedef struct KeroModelChangedV1 {
    uint64_t old_model, new_model;
} KeroModelChangedV1;

typedef struct KeroTeleportedV1 {
    float x, y, z;       /* where the player was put */
    uint32_t water;      /* 1: on a water surface */
} KeroTeleportedV1;

typedef struct KeroCleanModeV1 {
    uint32_t on;         /* 1: clean recording mode is on: Kerosene draws nothing */
} KeroCleanModeV1;

enum { KEROSENE_DATA_VEHICLE = 0, KEROSENE_DATA_PED = 1, KEROSENE_DATA_SCENARIO = 2 };

enum { KEROSENE_STATE_MENU_OPEN = 1, KEROSENE_STATE_CLEAN_MODE = 2, KEROSENE_STATE_HIDDEN_FROM_CAPTURE = 4 };

typedef void(KEROSENE_CALL* KeroEventFn)(void* user, const KeroEventV1* event);

/* Handles. 0 is invalid. They stop being valid when Kerosene reloads. */
typedef uint32_t KeroMenu;
typedef uint32_t KeroItem;

typedef void(KEROSENE_CALL* KeroTickFn)(void* user, double dt_seconds);
typedef void(KEROSENE_CALL* KeroActionFn)(void* user);
typedef void(KEROSENE_CALL* KeroToggleFn)(void* user, int32_t value);
typedef void(KEROSENE_CALL* KeroIntFn)(void* user, int32_t value);
typedef void(KEROSENE_CALL* KeroFloatFn)(void* user, float value);

typedef void(KEROSENE_CALL* KeroStringFn)(void* user, const char* value); /* the text the user typed */
/* Writes UTF-8, NUL-terminated, at most capacity bytes. */
typedef void(KEROSENE_CALL* KeroTextFn)(void* user, char* out, uint32_t capacity);
typedef void(KEROSENE_CALL* KeroJobFn)(void* user);

/* ---- World API (ABI 1.2) ------------------------------------------------------------------------------------ */
/* An opaque world entity (ped, vehicle or blip). All zero is invalid; a handle stops being valid when the entity is
 * gone, when Kerosene reloads, or when your addon stops. The game's entity reference is two 64-bit cells, so a handle
 * carries both without narrowing. Initialize one with KEROSENE_HANDLE_NONE. */
typedef struct KeroHandle { uint64_t a, b; } KeroHandle;
#define KEROSENE_HANDLE_NONE {0u, 0u}

typedef struct KeroVec3 { float x, y, z; } KeroVec3;

/* ped_info: what a ped is and where. size = sizeof(KeroPedInfoV1). */
typedef struct KeroPedInfoV1 {
    uint32_t size;
    uint64_t model;      /* the game's 64-bit model key */
    uint32_t kind;       /* KEROSENE_KIND_*: human or animal */
    uint32_t alive;      /* 1 alive, 0 dead or dying */
    uint32_t in_vehicle; /* 1 in or using one now */
    KeroHandle vehicle;  /* the vehicle in use, else all zero */
    uint32_t side;       /* relationship group hash (ped::side) */
    uint32_t home_side;  /* the group the game puts it back in */
    uint32_t category;   /* KEROSENE_CATEGORY_*: law, gang, service, ambient, animal, other */
    uint32_t flags;      /* KEROSENE_PEDFLAG_* */
    KeroVec3 pos;
    float heading;
    int32_t health, max_health;
} KeroPedInfoV1;

enum { KEROSENE_KIND_PED = 0, KEROSENE_KIND_ANIMAL = 1 };
enum { KEROSENE_CATEGORY_OTHER = 0, KEROSENE_CATEGORY_LAW = 1, KEROSENE_CATEGORY_GANG = 2,
       KEROSENE_CATEGORY_SERVICE = 3, KEROSENE_CATEGORY_AMBIENT = 4, KEROSENE_CATEGORY_ANIMAL = 5 };
enum { KEROSENE_PEDFLAG_PLAYER = 1, KEROSENE_PEDFLAG_BODYGUARD = 2, KEROSENE_PEDFLAG_ARMED = 4,
       KEROSENE_PEDFLAG_IN_COMBAT = 8 };  /* IN_COMBAT: set from IS_PED_IN_COMBAT(ped, 0); a dead ped never has it */
/* Relationship levels, as SET_RELATIONSHIP_BETWEEN_GROUPS takes them. */
enum { KEROSENE_REL_COMPANION = 0, KEROSENE_REL_RESPECT = 1, KEROSENE_REL_LIKE = 2,
       KEROSENE_REL_NEUTRAL = 3, KEROSENE_REL_DISLIKE = 4, KEROSENE_REL_HATE = 5 };
/* Combat presets: hold position and fight, advance on the target, or use cover (hold / advance). */
enum { KEROSENE_COMBAT_STAND = 0, KEROSENE_COMBAT_CHASE = 1,
       KEROSENE_COMBAT_COVER_HOLD = 2,    /* cover on, Defensive movement, sphere defensive area at the ped */
       KEROSENE_COMBAT_COVER_ADVANCE = 3  /* cover on, WillAdvance movement */ };

/* A placement request for find_spawn_point / spawn_ped_placed (worker fiber). size = sizeof(KeroSpawnQuery). */
typedef struct KeroSpawnQuery {
    uint32_t size;
    uint32_t mode;       /* KEROSENE_SPAWN_FOOT or KEROSENE_SPAWN_ROAD */
    uint32_t flags;      /* KEROSENE_SPAWN_* below; KEROSENE_SPAWN_USE_PLACEMENT is for spawn_ped_placed */
    KeroVec3 centre;
    float min_radius, max_radius;
    KeroHandle enemy;    /* near_cover / out_of_sight reference; all zero means the player */
    /* Appended (ABI 1.2, minor stays 2): older addons have a shorter struct and get the defaults below. Only read
     * when query->size covers the field; Kerosene checks the size before reading. */
    uint32_t seed;           /* 0 = Kerosene picks a rotating per-addon value; otherwise the search start */
    float min_separation;    /* 0 = default 2.0 m: reject a point this close to a recent result of this addon */
    float avoid_player;      /* 0 = default 5.0 m: reject a point this close to the player */
    KeroVec3 cover_from;     /* PREFER_COVER / NEAR_COVER look toward this point (e.g. the enemy area); zero = the enemy
                              * handle when set, otherwise the player. Only read when the struct size covers it. */
} KeroSpawnQuery;

enum { KEROSENE_SPAWN_FOOT = 0, KEROSENE_SPAWN_ROAD = 1, KEROSENE_SPAWN_WATER = 2 };
enum { KEROSENE_SPAWN_AVOID_ROAD = 1, KEROSENE_SPAWN_AVOID_ROOF = 2,
       KEROSENE_SPAWN_OUT_OF_SIGHT = 4, KEROSENE_SPAWN_NEAR_COVER = 8,
       KEROSENE_SPAWN_USE_PLACEMENT = 16,
       KEROSENE_SPAWN_PREFER_COVER = 32 };  /* soft: score cover, but never fail the query when there is none */

/* vehicle_info: what a vehicle is and where. size = sizeof(KeroVehicleInfoV1); it may be read on any vehicle. */
typedef struct KeroVehicleInfoV1 {
    uint32_t size;          /* caller sets sizeof(KeroVehicleInfoV1) */
    int32_t  exists;        /* 0/1 */
    KeroVec3 pos;
    float    heading;       /* degrees */
    float    speed;         /* m/s */
    float    health;        /* engine/body health, -1 if unknown */
    KeroHandle driver;      /* seat -1, 0 if empty */
    int32_t  occupants;     /* count seats -1..10 */
    int32_t  frozen;        /* 0/1, -1 unknown */
    int32_t  drive_task;    /* GET_SCRIPT_TASK_STATUS of the drive-to task: raw value, -1 unknown */
} KeroVehicleInfoV1;

/* places_near: a known airport, marina, helipad or train station. size = sizeof(KeroPlace). */
typedef struct KeroPlace {
    uint32_t size;          /* caller sets sizeof(KeroPlace) */
    uint32_t kind;          /* 0 airport, 1 marina, 2 helipad, 3 train station */
    KeroVec3 pos;
    float heading;          /* 0 unless the data names a runway heading */
    char name[48];
} KeroPlace;

/* The kind values places_near takes (fixed for addons: check KEROSENE_API_HAS before using the call). */
enum { KEROSENE_PLACE_AIRPORT = 0, KEROSENE_PLACE_MARINA = 1, KEROSENE_PLACE_HELIPAD = 2,
       KEROSENE_PLACE_STATION = 3 };

enum { KEROSENE_DRIVE_NORMAL = 786603, KEROSENE_DRIVE_RUSH = 1074528293, KEROSENE_DRIVE_AVOID = 6 };

/* Flags for ped_adopt. KEROSENE_ADOPT_MISSION marks the ped as a mission entity while you hold it. */
enum { KEROSENE_ADOPT_MISSION = 1 };

/* Per-addon world limits. A call over one returns KEROSENE_LIMIT. */
enum { KEROSENE_MAX_WORLD_PEDS = 48, KEROSENE_MAX_WORLD_VEHICLES = 12,
       KEROSENE_MAX_WORLD_SIDES = 16, KEROSENE_MAX_WORLD_BLIPS = 64 };

/* Filled in by the addon in kerosene_addon_info. id must be unique: [A-Za-z0-9._-], e.g. "io.github.you.chaos". */
typedef struct KeroseneAddonInfoV1 {
    uint32_t size;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t flags;
    char id[KEROSENE_MAX_ID + 1];
    char name[KEROSENE_MAX_LABEL + 1];
    char version[32 + 1];
} KeroseneAddonInfoV1;

/* True when this Kerosene's table has the field (newer fields are missing on an older Kerosene). */
#define KEROSENE_API_HAS(api, field) ((api)->size >= offsetof(KeroseneApiV1, field) + sizeof((api)->field))

/* Pass api->context as the first argument of every call. Callbacks run on the UI fiber and must not wait. */
typedef struct KeroseneApiV1 {
    uint32_t size;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t init_reason;
    uint32_t kerosene_major, kerosene_minor, kerosene_patch;
    uint32_t game_build;
    const char* kerosene_version;
    void* context;

    /* Runs fn every frame (one tick per addon; null removes it). */
    int32_t(KEROSENE_CALL* register_tick)(void* ctx, KeroTickFn fn, void* user);

    /* Stop being called now. Don't call this from DllMain: Kerosene may already be unloaded (Insert reloads every plugin). */
    int32_t(KEROSENE_CALL* unregister_addon)(void* ctx);

    /* Runs fn on the worker fiber, where it may wait. KEROSENE_QUEUE_FULL when too many are pending. */
    int32_t(KEROSENE_CALL* post_job)(void* ctx, const char* label, KeroJobFn fn, void* user);

    /* Your first page is your entry on the Addons page. */
    KeroMenu(KEROSENE_CALL* menu_create)(void* ctx, const char* title);
    int32_t(KEROSENE_CALL* menu_set_visible)(void* ctx, KeroMenu menu, int32_t visible);

    /* Items. Kerosene keeps each value and calls fn on every change. Each returns 0 on failure. */
    KeroItem(KEROSENE_CALL* add_action)(void* ctx, KeroMenu menu, const char* label, const char* description,
                                        KeroActionFn fn, void* user);
    KeroItem(KEROSENE_CALL* add_toggle)(void* ctx, KeroMenu menu, const char* label, const char* description,
                                        int32_t initial, KeroToggleFn fn, void* user);

    /* fmt: one printf conversion for the number (%d / %i; for add_float %f %g %e), flags, a width and a precision of
     * up to two digits, any text and %% around it ("%d s", "%d%%", "x%.1f"). Anything else shows as %d / %.2f. */
    KeroItem(KEROSENE_CALL* add_int)(void* ctx, KeroMenu menu, const char* label, const char* description,
                                     int32_t initial, int32_t min, int32_t max, int32_t step, const char* fmt,
                                     KeroIntFn fn, void* user);

    KeroItem(KEROSENE_CALL* add_float)(void* ctx, KeroMenu menu, const char* label, const char* description,
                                       float initial, float min, float max, float step, const char* fmt,
                                       KeroFloatFn fn, void* user);
    KeroItem(KEROSENE_CALL* add_list)(void* ctx, KeroMenu menu, const char* label, const char* description,
                                      const char* const* options, uint32_t option_count, int32_t initial,
                                      KeroIntFn fn, void* user);

    KeroItem(KEROSENE_CALL* add_link)(void* ctx, KeroMenu menu, const char* label, const char* description,
                                      KeroMenu target);

    /* Read-only row; fn supplies the right-hand text each time it is drawn, so keep it fast. */
    KeroItem(KEROSENE_CALL* add_info)(void* ctx, KeroMenu menu, const char* label, const char* description,
                                      KeroTextFn fn, void* user);

    /* Change an item after creation. item_remove hides it; handles are never reused. */
    int32_t(KEROSENE_CALL* item_set_label)(void* ctx, KeroItem item, const char* label);
    int32_t(KEROSENE_CALL* item_set_badge)(void* ctx, KeroItem item, int32_t badge);
    int32_t(KEROSENE_CALL* item_set_toggle)(void* ctx, KeroItem item, int32_t value);
    int32_t(KEROSENE_CALL* item_set_int)(void* ctx, KeroItem item, int32_t value);
    int32_t(KEROSENE_CALL* item_set_float)(void* ctx, KeroItem item, float value);
    int32_t(KEROSENE_CALL* item_set_list)(void* ctx, KeroItem item, int32_t index);

    int32_t(KEROSENE_CALL* item_remove)(void* ctx, KeroItem item);

    /* A corner message. log writes to ViceHook.log tagged with your id. */
    void(KEROSENE_CALL* notify)(void* ctx, const char* utf8);
    void(KEROSENE_CALL* log)(void* ctx, int32_t level, const char* utf8);

    /* Events (ABI 1.1): check KEROSENE_API_HAS(api, subscribe) first. Returns a handle (above 0), or 0 on failure. */
    int32_t(KEROSENE_CALL* subscribe)(void* ctx, uint32_t event_type, KeroEventFn fn, void* user);
    int32_t(KEROSENE_CALL* unsubscribe)(void* ctx, int32_t handle);

    /* Dynamic pages (ABI 1.1). menu_clear removes every item of a page at once; their handles stop working. */
    int32_t(KEROSENE_CALL* menu_clear)(void* ctx, KeroMenu menu);
    int32_t(KEROSENE_CALL* item_set_visible)(void* ctx, KeroItem item, int32_t visible);
    int32_t(KEROSENE_CALL* item_set_description)(void* ctx, KeroItem item, const char* description);

    /* Your own folder, mods\Kerosene\addons\<id>\ (made if missing): UTF-8 with a closing backslash. KEROSENE_LIMIT if too small. */
    int32_t(KEROSENE_CALL* get_data_dir)(void* ctx, char* out, uint32_t capacity);

    /* KEROSENE_STATE_* flags now. An addon that draws its own overlay should draw nothing while CLEAN_MODE is set. */
    uint32_t(KEROSENE_CALL* get_state)(void* ctx);

    /* Data for Kerosene's lists. kind: KEROSENE_DATA_*. Shown under the category "<your name>: <category>" (category may be
     * NULL: "Other"). For vehicles and peds `name` is the model name and `key` its 64-bit key (0: Kerosene hashes the name);
     * for scenarios `name` is the label and `key` the hash (0: Kerosene hashes the label). The same entries can be put in
     * vehicles.txt, peds.txt and scenarios.txt in your data folder. They are removed when your addon stops. */
    int32_t(KEROSENE_CALL* add_data)(void* ctx, int32_t kind, const char* category, const char* name, uint64_t key);

    /* A place for Teleport > Locations. x, y, z are game coordinates (z 0: find the ground). region and district may be NULL;
     * category is shown as "<your name>: <category>". The same can be a locations.txt in your data folder (Kerosene's
     * format: id|x|y|z|region|district|category|flags|name|area). A themes folder in your data folder adds themes to
     * Settings > Appearance > Accent Color, named "<your name>: <theme name>". */
    int32_t(KEROSENE_CALL* add_location)(void* ctx, const char* name, float x, float y, float z, const char* region, const char* district, const char* category);

    /* A heading on a page: shown as "---- label ----". An empty label gives a plain separator line. */
    KeroItem(KEROSENE_CALL* add_header)(void* ctx, KeroMenu menu, const char* label);

    /* A row that shows `initial` on the right; selecting it opens a text prompt (`prompt`, or the label when NULL) and, once
     * the user confirms, fn(user, text) is called with up to KEROSENE_MAX_TEXT characters. Cancelling does nothing.
     * item_set_text changes the shown text (fn is not called). */
    KeroItem(KEROSENE_CALL* add_text_input)(void* ctx, KeroMenu menu, const char* label, const char* description, const char* prompt,
                                            const char* initial, KeroStringFn fn, void* user);
    int32_t(KEROSENE_CALL* item_set_text)(void* ctx, KeroItem item, const char* text);

    /* Keep the value of a toggle, number, list or text item between sessions (call it right after creating the item).
     * Kerosene stores it in values.ini in your data folder under "<page title>/<label>", so give saved items a label that is
     * unique on their page and don't rename them. If a value was saved, it replaces the one you created the item with,
     * and your callback is called with it on the next tick (not inside init). The user can turn this off in Addon Settings. */
    int32_t(KEROSENE_CALL* item_set_saved)(void* ctx, KeroItem item, int32_t saved);

    /* Spawning (ABI 1.2, Kyuhl's pull request #102): check KEROSENE_API_HAS(api, spawn_vehicle) first.
     * Creates a vehicle or ped the way Kerosene's own Vehicle and Ped Spawners do (the model is loaded, made, retried once,
     * released): model_key is the 64-bit model key (model_key() gives it for a name), x, y, z game coordinates, heading in
     * radians (GTA VI's unit; facing heading h, ahead is (-sin h, cos h)). The entity is a mission entity (it doesn't
     * despawn), counts as Kerosene's (World > Clear Area removes it) and is yours: delete it with delete_spawned.
     * On KEROSENE_OK out_handle gets the game's 16-byte entity reference {a, b}, as in KeroEntitySpawnedV1; on any other
     * result it is zeroed.
     * Only from inside a job you posted with post_job: creating waits frames on the worker fiber, and the call returns
     * once the entity exists (or with KEROSENE_ERROR when the game won't make it). Anywhere else: KEROSENE_NOT_IN_JOB,
     * nothing done. KEROSENE_BAD_ARG: no out_handle, a coordinate that isn't a number, or a key that isn't a model of that
     * kind in this game build. KEROSENE_LIMIT: you already have Max Spawned Entities alive (Addon Settings > Limits).
     * Other addons get KEROSENE_EVENT_ENTITY_SPAWNED for a vehicle or ped; the addon that called is not told (it has the handle). */
    int32_t(KEROSENE_CALL* spawn_vehicle)(void* ctx, uint64_t model_key, float x, float y, float z, float heading, uint64_t out_handle[2]);
    int32_t(KEROSENE_CALL* spawn_ped)(void* ctx, uint64_t model_key, float x, float y, float z, float heading, uint64_t out_handle[2]);
    /* The same for an object (a prop, the create behind Spawn by Hash and the Spooner), placed exactly at x, y, z. */
    int32_t(KEROSENE_CALL* spawn_object)(void* ctx, uint64_t model_key, float x, float y, float z, float heading, uint64_t out_handle[2]);

    /* Deletes an entity your spawn calls made (from anywhere: no job needed). KEROSENE_OK when it is gone (or already was),
     * KEROSENE_BAD_HANDLE when it isn't one of yours, KEROSENE_ERROR when the game kept it. */
    int32_t(KEROSENE_CALL* delete_spawned)(void* ctx, const uint64_t handle[2]);

    /* The 64-bit model key of a model name, as Kerosene's lists have it ("buffalo", "player_story000_00"); a name its lists
     * don't have is hashed the way the game hashes model names. 0 for an empty or over-long name. From anywhere. */
    uint64_t(KEROSENE_CALL* model_key)(void* ctx, const char* name);

    /* What a model key is: KEROSENE_ENTITY_VEHICLE, _PED or _OBJECT (Kerosene's lists, else the game), or -1 when this game
     * build has no such model. From anywhere (nothing is loaded). A few ped models are only known to the game once they've
     * been requested: they answer -1 here, and spawn_ped still loads and makes them. */
    int32_t(KEROSENE_CALL* model_kind)(void* ctx, uint64_t model_key);

    /* Where the ped you control stands: out[0..2] x, y, z and out[3] its heading in radians. KEROSENE_ERROR when there is no
     * player ped yet (a loading screen). From anywhere. */
    int32_t(KEROSENE_CALL* get_player_position)(void* ctx, float out[4]);
    /* ---- World API (ABI 1.3 in this fork): all take api->context first. Feature-detect each one with KEROSENE_API_HAS. ---- */
    /* World API spawn_ped (KeroVec3 form) is NOT here: upstream 1.2's spawn_ped (same name, different
     * signature) sits above; this fork's placement spawn is spawn_ped_placed below (null query = at the
     * query centre / player). Dropped in the 0.13.1 rebase; existing callers use spawn_ped_placed. */
    /* Reads (UI fiber). Return values are counts / levels, or a KEROSENE_* code. */
    int32_t(KEROSENE_CALL* player_pos)(void* ctx, KeroVec3* out);
    int32_t(KEROSENE_CALL* wanted_get)(void* ctx);
    int32_t(KEROSENE_CALL* wanted_clear)(void* ctx);
    /* Peds within radius of pos (all-zero pos: the player), nearest first; the count written, at most cap. */
    uint32_t(KEROSENE_CALL* peds_near)(void* ctx, KeroVec3 pos, float radius, KeroHandle* out, uint32_t cap);
    int32_t(KEROSENE_CALL* ped_info)(void* ctx, KeroHandle ped, KeroPedInfoV1* out);

    /* Relationship groups / sides (UI fiber). side_create gives a hash you own; it is removed when your addon stops.
     * Only addon-owned sides may be changed: relations on a game-owned group are refused (KEROSENE_BAD_ARG). */
    uint32_t(KEROSENE_CALL* side_create)(void* ctx, const char* name);
    int32_t(KEROSENE_CALL* side_relation)(void* ctx, uint32_t a, uint32_t b, int32_t level);
    int32_t(KEROSENE_CALL* ped_set_side)(void* ctx, KeroHandle ped, uint32_t side);
    uint32_t(KEROSENE_CALL* ped_get_side)(void* ctx, KeroHandle ped);

    /* Tasks and combat (UI fiber). */
    int32_t(KEROSENE_CALL* ped_fight)(void* ctx, KeroHandle ped, KeroHandle target);
    int32_t(KEROSENE_CALL* ped_go_to)(void* ctx, KeroHandle ped, KeroVec3 at, float speed);
    int32_t(KEROSENE_CALL* ped_combat_style)(void* ctx, KeroHandle ped, int32_t preset);
    int32_t(KEROSENE_CALL* ped_arm_set)(void* ctx, KeroHandle ped, int32_t set);   /* giveWeaponSet index */

    /* Spawning: worker fiber only (call from post_job), else KEROSENE_WRONG_FIBER. A model of 0 is KEROSENE_BAD_ARG;
     * 1..KEROSENE_CATEGORY_ANIMAL picks a default model for that category. Spawned entities are owned by the calling
     * addon and cleaned up for it. */
    /* Spawns a vehicle with up to crew peds in its seats (category picks their model). Fills out_vehicle and up to
     * peds_cap handles in out_peds; returns the number of crew made, or a KEROSENE_* code. */
    int32_t(KEROSENE_CALL* spawn_vehicle_crew)(void* ctx, uint64_t model, KeroVec3 at, float heading, int32_t crew,
                                               uint32_t category, KeroHandle* out_vehicle, KeroHandle* out_peds,
                                               uint32_t peds_cap);
    int32_t(KEROSENE_CALL* despawn)(void* ctx, KeroHandle entity);  /* your own entities only */
    int32_t(KEROSENE_CALL* vehicle_drive_to)(void* ctx, KeroHandle vehicle, KeroVec3 at, float speed, int32_t style);

    /* Blips (UI fiber). sprite and colour are the game's hashes; blip_attach leaves the style's own colour, and
     * blip_colour (appended below) overrides it. */
    int32_t(KEROSENE_CALL* blip_attach)(void* ctx, KeroHandle entity, uint32_t sprite, uint32_t colour);
    int32_t(KEROSENE_CALL* blip_remove)(void* ctx, int32_t blip);

    int32_t(KEROSENE_CALL* ped_leave_vehicle)(void* ctx, KeroHandle ped);

    /* Placement (worker fiber). find_spawn_point samples rings around query->centre, asking the game for collision,
     * pavement/road nodes, roofs, line of sight and cover; it falls back to a ground snap. Returns KEROSENE_OK and
     * fills out, or KEROSENE_ERROR. spawn_ped_placed finds a point first when KEROSENE_SPAWN_USE_PLACEMENT is set,
     * otherwise it spawns at query->centre (a null query means the player); it is spawn_ped with placement. */
    int32_t(KEROSENE_CALL* find_spawn_point)(void* ctx, const KeroSpawnQuery* query, KeroVec3* out);
    int32_t(KEROSENE_CALL* spawn_ped_placed)(void* ctx, uint64_t model, const KeroSpawnQuery* query, float heading,
                                             KeroHandle* out);

    /* Sets the relation both ways between one of your own sides and the player's relationship group (UI fiber).
     * `side` must have come from your own side_create: a game-owned or another addon's group is refused with
     * KEROSENE_BAD_ARG and never written. Only your side and the player's group are touched. The owned->player
     * relation is set back to KEROSENE_REL_NEUTRAL when the side is removed (that is, when the addon stops or is
     * reloaded). `relation` is KEROSENE_REL_*. Returns KEROSENE_OK or a KEROSENE_* code. */
    int32_t(KEROSENE_CALL* player_side_relation)(void* ctx, uint32_t side, int32_t relation);

    /* Accuracy 0-100 for one of your own peds (UI fiber), via a guarded SET_PED_ACCURACY. A ped the addon does
     * not own, or one that is gone, gives KEROSENE_BAD_HANDLE; a value outside 0-100 gives KEROSENE_BAD_ARG. */
    int32_t(KEROSENE_CALL* ped_accuracy)(void* ctx, KeroHandle ped, int32_t accuracy);

    /* Overrides the colour of one of your blips (UI fiber); `colour` is the game's hash (blip_colour_red ...) and
     * 0 is KEROSENE_BAD_ARG. Uses the guarded _BLIP_OVERRIDE_COLOUR (0xB8122E322D15FD34). KEROSENE_BAD_HANDLE for
     * a blip the addon does not own. */
    int32_t(KEROSENE_CALL* blip_colour)(void* ctx, int32_t blip, uint32_t colour);

    /* ---- World API vehicle extension (ABI 1.2, appended) ---- */
    /* Worker fiber only: a road node near query->centre between min_radius and max_radius, obeying
     * KEROSENE_SPAWN_OUT_OF_SIGHT. Fills the node position and its heading. */
    int32_t(KEROSENE_CALL* find_road_spawn)(void* ctx, const KeroSpawnQuery* query, KeroVec3* out_pos, float* out_heading);
    /* Worker fiber only: a road node between min_d and max_d from `from` in the direction of `toward`, falling back to
     * the nearest node. out_heading may be NULL. */
    int32_t(KEROSENE_CALL* road_node_toward)(void* ctx, KeroVec3 from, KeroVec3 toward, float min_d, float max_d,
                                              KeroVec3* out_pos, float* out_heading);
    /* Your own vehicle: unfreeze and switch the engine on. It does not wait; wait at least 600 ms before driving. */
    int32_t(KEROSENE_CALL* vehicle_prepare)(void* ctx, KeroHandle vehicle);
    /* Your own vehicle: TASK_VEHICLE_DRIVE_TO_COORD(driver, vehicle, at, speed, 0, model hash, style, stop_range, -1). */
    int32_t(KEROSENE_CALL* vehicle_drive_to_ex)(void* ctx, KeroHandle vehicle, KeroVec3 at, float speed, int32_t style,
                                                 float stop_range);
    /* Your own vehicle: TASK_VEHICLE_DRIVE_WANDER. */
    int32_t(KEROSENE_CALL* vehicle_wander)(void* ctx, KeroHandle vehicle, float speed, int32_t style);
    /* Read-only on any vehicle: fills out (set out->size first). */
    int32_t(KEROSENE_CALL* vehicle_info)(void* ctx, KeroHandle vehicle, KeroVehicleInfoV1* out);
    /* Your own vehicle: TASK_LEAVE_VEHICLE(occupant, vehicle, flags) for every occupant. Returns the number ordered
     * out (0 or more), or the KEROSENE_* error code negated (a negative value) on failure. */
    int32_t(KEROSENE_CALL* vehicle_unload)(void* ctx, KeroHandle vehicle, int32_t flags);

    /* ---- World API air extension (ABI 1.2, appended) ---- */
    /* Your own ped: give a weapon item (a 32-bit joaat hash as in src/weapons_default.inc). Worker fiber only: the
     * item give waits. Returns KEROSENE_OK once HAS_PED_GOT_WEAPON is true, or KEROSENE_ERROR. `equip` also makes it
     * the current weapon (SET_CURRENT_PED_WEAPON). */
    int32_t(KEROSENE_CALL* ped_give_weapon)(void* ctx, KeroHandle ped, uint32_t weapon_hash, int32_t ammo,
                                             int32_t equip);
    /* Worker fiber only: spawn an aircraft (helicopter or plane) with crew seated directly. `at.z` is the altitude
     * above the ground, at least 30 m. No collision wait or ground snap; the engine starts at once, a plane gets
     * forward velocity so it does not stall. Returns the crew made, or a KEROSENE_* code; a non-aircraft model is
     * KEROSENE_BAD_ARG. Same caps and ownership as spawn_vehicle_crew. */
    int32_t(KEROSENE_CALL* spawn_air_crew)(void* ctx, uint64_t model, KeroVec3 at, float heading, int32_t crew,
                                            int32_t category, KeroHandle* out_vehicle, KeroHandle* out_peds,
                                            int32_t peds_cap);
    /* Your own aircraft: give its pilot (seat -1) an air task. mode is KEROSENE_AIR_*; `at` is the destination (goto
     * / circle / land), `target` the entity to chase, `speed` m/s, `radius` m (circle; 0 uses 60), `altitude` m (chase
     * height offset / minimum cruise height). Helicopter or plane is chosen by the model. LAND is a helicopter only. */
    int32_t(KEROSENE_CALL* air_task)(void* ctx, KeroHandle vehicle, int32_t mode, KeroVec3 at, KeroHandle target,
                                      float speed, float radius, float altitude);
    /* Your own ped in one of your helicopters: TASK_RAPPEL_FROM_HELI(ped, 10.0). KEROSENE_ERROR when the ped is not
     * in a helicopter. */
    int32_t(KEROSENE_CALL* ped_rappel)(void* ctx, KeroHandle ped);
    /* This build's GET_ENTITY_HEIGHT_ABOVE_GROUND for any entity, or -1 when the native is missing or faulted. */
    float(KEROSENE_CALL* entity_height_above_ground)(void* ctx, KeroHandle entity);

    /* ---- Transport (ABI 1.2, still minor 2): worker-only finds and spawns, UI commands. ---- */
    /* Worker. Finds water (GET_WATER_HEIGHT > groundZ + 1.5) in a seeded ring [min_radius, max_radius] around
     * query->centre, honouring seed, min_separation and OUT_OF_SIGHT. out_pos.z is the water surface. KEROSENE_OK or
     * KEROSENE_ERROR when there is no water. */
    int32_t(KEROSENE_CALL* find_water_spawn)(void* ctx, const KeroSpawnQuery* q, KeroVec3* out_pos, float* out_heading);
    /* Worker. Finds a shore: land within 6 m of water, nearest to `toward`, within max_d of `from`. out_land is on
     * land, out_water the approach point on the water. */
    int32_t(KEROSENE_CALL* find_shore)(void* ctx, KeroVec3 from, KeroVec3 toward, float max_d, KeroVec3* out_land,
                                        KeroVec3* out_water);
    /* Worker. Like spawn_vehicle_crew for boats: at (z = surface + 0.3), no ground snap, mission entity, engine on.
     * A non-boat model is KEROSENE_BAD_ARG. Returns crew made; KEROSENE_ERROR with *out_vehicle = 0 on failure. */
    int32_t(KEROSENE_CALL* spawn_boat_crew)(void* ctx, uint64_t model, KeroVec3 at, float heading, uint32_t crew,
                                             uint32_t category, KeroHandle* out_vehicle, KeroHandle* out_peds,
                                             uint32_t peds_cap);
    /* Your own boat: drive to `at`; beach ignores land probes and disables avoidance so it can run aground. */
    int32_t(KEROSENE_CALL* boat_drive_to)(void* ctx, KeroHandle boat, KeroVec3 at, float speed, int32_t beach);
    int32_t(KEROSENE_CALL* boat_anchor)(void* ctx, KeroHandle boat, int32_t on);
    /* Your own ped: leave the vehicle if seated, then TASK_PARACHUTE + FORCE_PED_TO_OPEN_PARACHUTE. A parachute item
     * is given first when the build has one. */
    int32_t(KEROSENE_CALL* ped_parachute)(void* ctx, KeroHandle ped);
    /* GET_PED_PARACHUTE_STATE: -1 none, 0 free fall, 1 deploying, 2 gliding, 3 landing. */
    int32_t(KEROSENE_CALL* ped_parachute_state)(void* ctx, KeroHandle ped);
    /* Known places from the data files (kind: 0 airport, 1 marina, 2 helipad, 3 train station), within max_d of
     * `from`, nearest first. Returns the count. UI or worker; z is 0 on the UI fiber. */
    int32_t(KEROSENE_CALL* places_near)(void* ctx, uint32_t kind, KeroVec3 from, float max_d, KeroPlace* out,
                                         uint32_t cap);
    /* EXPERIMENTAL, worker only. Creates a train at the nearest station or `at`, sets its coords, waits for the
     * train to load, checks the track and seats crew. Runs only when flags & 1; otherwise KEROSENE_ERROR. */
    int32_t(KEROSENE_CALL* spawn_train_crew)(void* ctx, uint64_t model, KeroVec3 at, uint32_t crew, uint32_t category,
                                              uint32_t flags, KeroHandle* out_train, KeroHandle* out_peds,
                                              uint32_t peds_cap);
    int32_t(KEROSENE_CALL* train_speed)(void* ctx, KeroHandle train, float speed);  /* cruise + current; 0 stops */

    /* ---- World API adoption (ABI 1.2, still minor 2): an ambient ped you did not spawn. ---- */
    /* Adopts a ped that already exists: alive, not the player, in no player group, no bodyguard, owned by no addon.
     * flags is KEROSENE_ADOPT_MISSION or 0. It records the ped's group and mission state and puts it in your owned
     * list, so every owned-ped call works on it; it counts toward the 48-ped cap (KEROSENE_LIMIT when full). Returns
     * KEROSENE_OK, KEROSENE_BAD_HANDLE for a ped that is gone, dead, the player's or another addon's, KEROSENE_BAD_ARG
     * for the player's group or a bodyguard. despawn refuses an adopted ped; release it instead. */
    int32_t(KEROSENE_CALL* ped_adopt)(void* ctx, KeroHandle ped, uint32_t flags);
    /* Gives an adopted ped back: its group and tasks are restored, a mission entity you made is no longer needed, and
     * it leaves your owned list. Kerosene never deletes an adopted ped, not even when your addon stops or reloads.
     * KEROSENE_BAD_HANDLE when the ped is not one you adopted. */
    int32_t(KEROSENE_CALL* ped_release)(void* ctx, KeroHandle ped);
} KeroseneApiV1;

/* Modes for air_task. */
enum { KEROSENE_AIR_GOTO = 0, KEROSENE_AIR_CIRCLE = 1, KEROSENE_AIR_CHASE = 2, KEROSENE_AIR_LAND = 3,
       KEROSENE_AIR_LAND_RUNWAY = 4 };  /* planes only: TASK_PLANE_MISSION mission 20 to a runway point */

typedef int32_t(KEROSENE_CALL* KeroseneAddonInfoFn)(KeroseneAddonInfoV1* out);
typedef int32_t(KEROSENE_CALL* KeroseneAddonInitFn)(const KeroseneApiV1* api);
typedef void(KEROSENE_CALL* KeroseneAddonShutdownFn)(void);

#ifdef __cplusplus
}
#endif
#endif
