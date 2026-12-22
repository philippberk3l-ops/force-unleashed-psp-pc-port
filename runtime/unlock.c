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
#include <stdio.h>
#include "runtime.h"
#include "rt.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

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

/* Test runs: the player keeps full health; every other character is down to its last point, so that the next
   hit wins the fight the normal way. Characters: +4C class table  +280 place  +470 health  +474 1.0 */
static float lwf(u32 a) { u32 w = LW(a); float f; memcpy(&f, &w, 4); return f; }
static void swf(u32 a, float f) { u32 w; memcpy(&w, &f, 4); SW(a, w); }
static int g_god;
void test_god(void) { g_god = !g_god; }
static int g_hunt;
u32 g_hunt_class;         /* only characters of this class (0 = the nearest of any) */
static u32 g_prey;
void test_weak(int report)      /* 0 = weaken, 1 = list, 2 = go to the strongest one nearby */
{
    u32 player = LW(0x08C81CB0u);
    float best = 0; g_prey = 0;
    int in_level = is_obj(player);
    for (u32 a = 0x09000000u; a < HI - 0x800; a += 64) {
        u32 v = LW(a + 76);
        if (a == player || v < 0x08C48000u || v >= 0x08C80000u || LW(a + 0x474) != 0x3F800000u) continue;
        float h = lwf(a + 0x470), shown = lwf(a + 0x6D8);
        if (!(h >= 1 && h <= 50000 && shown >= 1 && shown <= 50000)) continue;
        if (report == 2) {
            float d = 0; for (int k = 0; in_level && k < 12; k += 4) { float q = lwf(a + 0x280 + k) - lwf(player + 0x280 + k); d += q * q; }
            if (LW(a + 0x280) && LW(a + 0x280) != 0x7F7FFFFFu && (!g_hunt_class || v == g_hunt_class) && d < 1e8f && 1e8f - d > best) { best = 1e8f - d; g_prey = a; }
        }
        else if (report) rt_log("character %08X class %08X health %.0f (shown %.0f) at %.0f %.0f %.0f", a, v, h, shown, lwf(a + 0x280), lwf(a + 0x284), lwf(a + 0x288));
        else swf(a + 0x470, 1.0f);
    }
    if (report == 2 && g_prey) g_hunt = 1;
}

/* A level started from ALL LEVELS may skip its opening scene (Raxus Prime 1 and 2). The level's script takes the
   scene's pieces out of memory when the scene ends, so they would stay, and no other piece of the level
   would find room. Here the game's own function takes them out once the player is walking about.
   Piece manager 08C81F70: +0C slots (80 bytes: +00 number +04 data +08 piece +0C state, 2 = loaded), +10 their count.
   Piece: +00 name. */
#define PIECES       0x08C81F70u
#define PIECE_UNLOAD 0x089C70F0u
static const char *piece_name(u32 piece) { return is_obj(piece) && is_obj(LW(piece) & ~3u) ? (const char *)PTR(LW(piece)) : 0; }
static void unload_piece(CPU *c, u32 piece)
{
    CPU save = *c;
    c->r[4] = PIECES; c->r[5] = piece; c->r[6] = 0; c->r[29] -= 512; c->r[31] = 0;
    run_guest(c, PIECE_UNLOAD);
    *c = save;
}
static void unload_opening(CPU *c)
{
    for (int pass = 0; pass < 4; pass++) {      /* the last one loaded builds on the one before it */
        u32 slots = LW(PIECES + 0x0C), n = LW(PIECES + 0x10), found = 0;
        if (!is_obj(slots) || n > 32) return;
        for (u32 i = 0; i < n; i++) {
            u32 piece = LW(slots + 80 * i + 8);
            const char *nm = piece_name(piece);
            if (nm && LW(slots + 80 * i + 12) == 2 && (!strncmp(nm, "RA_Chunk_", 9) || !strncmp(nm, "RP_Chunk_", 9)) && strstr(nm, "IntroCS")) found = piece;
        }
        if (!found) return;
        rt_log("unlock_all: takes the skipped opening scene out of memory (%s)", piece_name(found));
        unload_piece(c, found);
    }
}

static int pieces_loading(void)
{
    u32 slots = LW(PIECES + 0x0C), n = LW(PIECES + 0x10);
    if (!is_obj(slots) || n > 32) return 0;
    for (u32 i = 0; i < n; i++) if (LW(slots + 80 * i + 12) == 1) return 1;
    return 0;
}

/* NATIVE_CHECK_MODELS=1 (test runs): says when the game's chain of loaded models breaks.
   Model: +00 name  +24 users  +3C next. 08C3EEEC holds the first. */
#define MODELS 0x08C3EEECu
static void list_pieces(void)
{
    u32 slots = LW(PIECES + 0x0C), n = LW(PIECES + 0x10);
    if (!is_obj(slots) || n > 32) return;
    for (u32 i = 0; i < n; i++) {
        u32 s = slots + 80 * i, piece = LW(s + 8);
        const char *nm = is_obj(piece) && is_obj(LW(piece) & ~3u) ? (const char *)PTR(LW(piece)) : "-";
        rt_log("  slot %u: state %u data %08X %.40s", i, LW(s + 12), LW(s + 4), nm);
    }
}
void test_models(void)
{
    list_pieces(); int n = 0;
    for (u32 a = LW(MODELS); a >= LO && a < HI && n < 512; a = LW(a + 60)) rt_log("  model %d: %08X users %u %.31s", n++, a, LW(a + 36), (const char *)PTR(a));
}
static void check_models(void)
{
    static int on = -1, broken; static struct { u32 a, users; char n[32]; } good[512]; static int ngood;
    if (on < 0) on = getenv("NATIVE_CHECK_MODELS") != 0;
    if (!on || broken) return;
    static u32 was[32]; u32 slots = LW(PIECES + 0x0C), cnt = LW(PIECES + 0x10), sum = 0;
    if (is_obj(slots) && cnt <= 32) for (u32 i = 0; i < cnt; i++) {
        u32 now = LW(slots + 80 * i + 12) * 0x10000000u + LW(slots + 80 * i + 8);
        if (now != was[i]) { was[i] = now; sum = 1; }
    }
    if (sum) { rt_log("pieces changed"); list_pieces(); }
    int n = 0; u32 prev = 0;
    for (u32 a = LW(MODELS); a; prev = a, a = LW(a + 60)) {
        int ok = a >= LO && a < HI - 80 && !(a & 3) && LBU(a) >= 32 && LBU(a) < 127 && LW(a + 64) == prev;
        if (ok && n < 512) { good[n].a = a; good[n].users = LW(a + 36); snprintf(good[n].n, 32, "%.31s", (const char *)PTR(a)); n++; continue; }
        if (ok) break;
        broken = 1;
        rt_log("model chain broken after %d: %08X, before it %08X", n, a, prev);
        if (a >= LO && a < HI) rt_log("  now %08X %08X %08X %08X next %08X prev %08X", LW(a & ~3u), LW((a & ~3u) + 4), LW((a & ~3u) + 8), LW((a & ~3u) + 36), LW((a & ~3u) + 60), LW((a & ~3u) + 64));
        list_pieces();
        { FILE *f = fopen("models.bin", "wb"); if (f) { fwrite(PTR(0x08800000u), 1, 0x3800000, f); fclose(f); } }
        for (int i = 0; i < ngood; i++) rt_log("  last good %d: %08X users %u %s", i, good[i].a, good[i].users, good[i].n);
        return;
    }
    ngood = n;
}

/* called on the game's own thread each time it reads the controller */
void warp_tick(CPU *c, u32 buttons, int stick)
{
    check_models();
    static float px, pz, walked;
    u32 pl = LW(0x08C81CB0u);
    if (unlock_on() && is_obj(pl)) {
        float x = lwf(pl + 0x280), z = lwf(pl + 0x288), d = fabsf(x - px) + fabsf(z - pz);
        px = x; pz = z;
        if (d > 200) walked = 0;                /* another place or level */
        else if (stick && d > 1 && (walked += d) > 300) { walked = 0; unload_opening(c); }
    }
    static u32 was_cross; static int was_open, armed;
    u32 cross = buttons & 0x4000u;
    int open = LBU(PAUSE_OPEN) == 1;
    if (g_god) { u32 p = LW(0x08C81CB0u); if (is_obj(p) && lwf(p + 0x470) > 0) swf(p + 0x470, 100.0f); }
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
    if (g_hunt && !open) {      /* a warp point borrowed for a jump next to the enemy, without its missions */
        g_hunt = 0;
        if (!g_nwarps) find_warps();
        if (!g_nwarps || !is_obj(g_prey)) return;
        u32 w = g_warps[0], keep[32];
        for (int k = 0; k < 32; k++) keep[k] = LW(w + 160 + 4 * k);
        static const float turn[12] = {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0};
        for (int k = 0; k < 12; k++) swf(w + 160 + 4 * k, turn[k]);
        swf(w + 208, lwf(g_prey + 0x280)); swf(w + 212, lwf(g_prey + 0x284) + 10); swf(w + 216, lwf(g_prey + 0x288) + 110);
        SW(w + 232, 0); SW(w + 236, 0);
        unload_opening(c);
        CPU save = *c;
        c->r[4] = w; c->r[29] -= 512; c->r[31] = 0;
        run_guest(c, WARP_JUMP);
        *c = save;
        for (int k = 0; k < 32; k++) SW(w + 160 + 4 * k, keep[k]);
        SB(w + 80, 0);
        return;
    }
    /* Not while pieces still load (waits at most some 20 s): a second jump in that time makes the game throw out a
       piece the next one builds on, and two pieces end up in the same memory (crash on the Death Star). */
    static int calm, patience;
    calm = pieces_loading() ? 0 : calm + 1;
    if (!g_warp_wait || open) return;
    if (g_warp_wait > 1) { g_warp_wait--; return; }
    if (calm < 40 && ++patience < 600) return;
    g_warp_wait = 0; patience = 0; calm = 0;
    if (!g_nwarps) return;
    u32 w = g_warps[(unsigned)g_warp_next++ % (unsigned)g_nwarps];
    if (LW(w + 76) != WARP_CLASS) return;
    rt_log("warp to point %d of %d: %s", (g_warp_next - 1) % g_nwarps, g_nwarps, (const char *)PTR(w + 240));
    unload_opening(c);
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
