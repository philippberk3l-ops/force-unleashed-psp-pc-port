/* unlock_all=1: everything the game lets you unlock is unlocked while it runs:

   1. FORCE UNLEASHED modes: characters, arenas, game types, historic missions. A fixed table in the
      game's data at 08C8A31C: 47 entries of 20 bytes (name, level text, mode text, number, unlocked).
      Entries 0-18 characters, 19-28 arenas, 29-31 game types, 32-36 historic missions; the last ten
      are empty and nothing reads them. The game itself sets the last word to 1 when a level is won.
   2. STORY MODE items (costumes: it001..it065 in gamedata.ini, what the cheat
      codes switch on). 68-byte entries on the heap:
        +00 'I' 'T' 0 number   +28 cost   +2C numPurchased   +30 maxNumPurchased
        +3C numPurchased at the last checkpoint
      The game counts an item as owned when numPurchased > 0.

   3. Story levels: the main menu still has the developers' LevelSelectButton, linked to a level list
      (PlayerSelectScreen, levels from PlayerLevelSelect.ini), but it is invisible and switched off.
      Menu objects: +00 name  +0C next  +10 on, visible (bytes)  +30 x, y  +50 size  +80 first child
      +98 screen to open.

      The pause menu has their "Warp Points" button too, hidden the same way. The levels still hold the
      points (places to jump to, with the missions each one starts or ends) and the game the code to
      jump, but the list of points lost its code: here each press jumps to the next point.

   4. Lightsaber hilts, crystals, Force powers and combos: see own_collections() and max_powers().

   Editing the save is not enough: the game reads it only for STORY MODE > CONTINUE GAME. */
#include "runtime.h"
#include "rt.h"
#include <stdlib.h>
#include <string.h>

#define FU_TABLE   0x08C8A31Cu
#define FU_ENTRY   20u
#define FU_COUNT   37u
#define MAIN_MENU  0x08C3BA34u         /* -> MainMenuScreen */
#define PAUSE_MENU 0x08C3DE48u         /* -> the pause menu's root */
#define POWERS     (0x08C81BD0u + 19696)
#define ENTRY      0x44u
#define LO 0x08800000u
#define HI 0x0BFF0000u

static int unlock_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("NATIVE_UNLOCK"); on = e ? atoi(e) : g_set.unlock_all; }   /* the variable is for tests */
    return on;
}
static int is_item(u32 a) { return LBU(a) == 'I' && LBU(a + 1) == 'T' && LBU(a + 2) == 0 && LBU(a + 3) >= 1 && LBU(a + 3) <= 99; }

/* writes text over an old text of at least the same room; 0 when something else is there */
static int retext(u32 a, const char *old, const char *now)
{
    for (u32 i = 0; ; i++) { if (LBU(a + i) != (u8)old[i]) return 0; if (!old[i]) break; }
    for (u32 i = 0; ; i++) { SB(a + i, (u8)now[i]); if (!now[i]) return 1; }
}

static u32 find_items(void)
{
    for (u32 a = LO; a < HI; a += 4) {
        /* on the way: the menu's word for the entry that now opens the level list ("TEXT_MULTIPLAYER" is its key) */
        if (LW(a) == 0x544C554Du && LW(a + 4) == 0x414C5049u && LW(a + 8) == 0x00524559u && LBU(a - 1) == 0) retext(a, "MULTIPLAYER", "ALL LEVELS");
        if (LW(a) == 0x01005449u && LW(a + 0x28) == 1500 && LW(a + 0x30) == 1 && is_item(a + ENTRY) && is_item(a + 2 * ENTRY)) return a;
    }
    return 0;
}

/* the ten entries that are open in a new game: set once the game has filled the table */
static int fu_ready(void)
{
    static const unsigned char open[] = { 0, 1, 2, 7, 19, 27, 29, 30, 32, 33 };
    for (unsigned i = 0; i < sizeof open; i++) if (LW(FU_TABLE + open[i] * FU_ENTRY + 16) != 1) return 0;
    return 1;
}

/* menu objects: +00 name  +08 parent  +0C next  +80 first child  +98 screen a button opens */
static int is_obj(u32 o) { return o >= LO && o < HI && !(o & 3); }
static int name_is(u32 obj, const char *n)
{
    u32 p = LW(obj);
    if (p < LO || p >= HI) return 0;
    for (;; n++, p++) { if (LBU(p) != (u8)*n) return 0; if (!*n) return 1; }
}
static u32 child(u32 obj, const char *n, int deep)
{
    u32 o = is_obj(obj) ? LW(obj + 0x80) : 0;
    for (int i = 0; i < 60 && is_obj(o); i++, o = LW(o + 0x0C)) {
        if (name_is(o, n)) return o;
        if (deep) { u32 r = child(o, n, deep - 1); if (r) return r; }
    }
    return 0;
}
static void show_level_list(int which)
{
    static int told;
    u32 menu = LW(MAIN_MENU);
    if (!is_obj(menu) || !name_is(menu, "MainMenuScreen")) return;
    u32 root = LW(menu + 8), modes = child(root, "SingleMulti", 0), button = child(modes, "multi", 1);
    u32 list = child(root, which == 2 ? "GameSetup" : "PlayerSelectScreen", 0);
    if (!button || !list || LW(button + 0x98) == list) return;
    SW(button + 0x98, list);
    if (!told) { told = 1; rt_log("unlock_all: the main menu opens the level list"); }
}

static u32 find_deep(u32 obj, const char *n, int deep)
{
    if (!is_obj(obj)) return 0;
    if (name_is(obj, n)) return obj;
    return child(obj, n, deep);
}

/* The level's warp points: +10 on  +4C class table  +A0 place (4x4)  +F0 name */
#define WARP_CLASS  0x08C5C4D8u
#define WARP_JUMP   0x08A71F64u
#define PAUSE_OPEN  0x08C38FC8u        /* byte: the pause menu is open */
#define MAX_WARPS   64
static u32 g_warps[MAX_WARPS];
static int g_nwarps, g_warp_next, g_warp_wait;
static void find_warps(void)
{
    u32 was = g_nwarps ? g_warps[0] : 0;
    g_nwarps = 0;
    for (u32 a = 0x09000000u; a < HI && g_nwarps < MAX_WARPS; a += 4)
        if (LW(a) == WARP_CLASS && LBU(a - 76 + 240) > 32) g_warps[g_nwarps++] = a - 76;
    if (was != (g_nwarps ? g_warps[0] : 0)) g_warp_next = 0;    /* another level */
}
void warp_request(int n) { find_warps(); g_warp_next = n; g_warp_wait = 1; }    /* test runs */
void warp_list(void)
{
    find_warps();
    for (int i = 0; i < g_nwarps; i++) {
        float p[3]; for (int k = 0; k < 3; k++) { u32 w = LW(g_warps[i] + 208 + 4 * k); memcpy(&p[k], &w, 4); }
        rt_log("warp point %d: %s at %.0f %.0f %.0f", i, (const char *)PTR(g_warps[i] + 240), p[0], p[1], p[2]);
    }
}

/* called on the game's own thread each time it reads the controller */
void warp_tick(CPU *c, u32 buttons)
{
    static u32 was_cross; static int was_open, armed;
    u32 cross = buttons & 0x4000u;
    int open = LBU(PAUSE_OPEN) == 1;
    if (unlock_on() && LBU(PAUSE_OPEN) <= 1) {
        if (open) {
            u32 screen = find_deep(LW(PAUSE_MENU), "PauseMainMenuScreen", 3), b = screen ? child(screen, "WarpButton", 3) : 0;
            if (b) {
                if (!was_open) {
                    armed = 0; find_warps();
                    int on = g_nwarps > 0;
                    if (LBU(b + 0x10) != on || LBU(b + 0x11) != on) { SB(b + 0x10, on); SB(b + 0x11, on); }
                }
                u32 group = LW(b + 8), sel = is_obj(group) ? LW(group + 0x90) : 99, o = is_obj(group) ? LW(group + 0x80) : 0;
                for (u32 i = 0; i < sel && is_obj(o); i++) o = LW(o + 0x0C);
                if (g_nwarps && cross && !was_cross) armed = o == b;
            }
        } else if (armed) { armed = 0; g_warp_wait = 20; }      /* the button closed the menu */
    }
    was_open = open; was_cross = cross;
    if (!g_warp_wait || open || --g_warp_wait) return;
    if (!g_nwarps) return;
    u32 w = g_warps[(unsigned)g_warp_next++ % (unsigned)g_nwarps];
    if (LW(w + 76) != WARP_CLASS) return;
    rt_log("warp to point %d of %d: %s", (g_warp_next - 1) % g_nwarps, g_nwarps, (const char *)PTR(w + 240));
    CPU save = *c;
    c->r[4] = w; c->r[29] -= 512; c->r[31] = 0;
    run_guest(c, WARP_JUMP);
    *c = save;
}

/* lightsaber hilts and crystals: the CL entries right after the items. +28 count  +2C -> one bit each */
static int own_collections(u32 a)
{
    int n = 0;
    for (; LBU(a) == 'C' && LBU(a + 1) == 'L' && LBU(a + 2) == 0; a += ENTRY) {
        u32 id = LBU(a + 3), count = LW(a + 0x28), bits = LW(a + 0x2C);
        if (!((id >= 4 && id <= 9) || id == 13) || count > 32 || bits < LO || bits >= HI) continue;
        for (u32 i = 0; i < count; i++)
            if (!(LBU(bits + i / 8) >> (i & 7) & 1)) { SB(bits + i / 8, LBU(bits + i / 8) | 1 << (i & 7)); n++; }
    }
    return n;
}
/* Force powers and combos: options reached through fixed pointers, -1 = not learned, 0-3 = level.
   The same 22 the game's own cheat codes TYRANUS, KATARN and COUNTDOOKU set. */
static int max_powers(void)
{
    int n = 0;
    for (u32 p = POWERS; p <= POWERS + 21 * 16; p += 16) {
        u32 o = LW(p);
        if (!is_obj(o) || LBU(o + 8) != 'I' || LBU(o + 9) != 'O' || (s32)LW(o + 48) < -1 || (s32)LW(o + 48) >= 3) continue;
        SW(o + 48, 3); n++;
    }
    return n;
}

/* called once per screen refresh */
void unlock_tick(void)
{
    int on = unlock_on();
    static u32 items, tick, told, told_fu;
    if (!on) return;
    if (++tick % 30) return;
    show_level_list(on);

    if (fu_ready()) {
        int n = 0;
        for (u32 i = 0; i < FU_COUNT; i++) if (LW(FU_TABLE + i * FU_ENTRY + 16) == 0) { SW(FU_TABLE + i * FU_ENTRY + 16, 1); n++; }
        if (n && !told_fu) { told_fu = 1; rt_log("unlock_all: %d characters, arenas, game types and missions unlocked", n); }
    }

    if (!items || !is_item(items) || !is_item(items + ENTRY)) {
        if (tick % 120) return;                         /* the search takes a few milliseconds */
        items = find_items();
        if (!items) return;
    }
    int n = 0; u32 a;
    for (a = items; is_item(a); a += ENTRY)
        if ((s32)LW(a + 0x2C) <= 0) { SW(a + 0x2C, 1); SW(a + 0x3C, 1); n++; }
    int h = own_collections(a), f = max_powers();
    if ((h || f) && told != items) rt_log("unlock_all: %d hilts and crystals, %d Force powers and combos at level 3", h, f);
    if (n && told != items) { told = items; rt_log("unlock_all: %d story items unlocked (list at %08X)", n, items); }
}
