/* atrac.c - sceAtrac3plus: sound files (RIFF .at3) the game keeps whole in its memory.

   The Force Unleashed uses four calls: sceAtracSetDataAndGetID (here is a whole file),
   sceAtracDecodeData (the next frame as 16-bit stereo), sceAtracSetLoopNum and
   sceAtracReleaseAtracID. ATRAC3plus frames go through the same decoder as the movies'
   sound (runtime/at3). Plain ATRAC3 files play as silence for now (logged once). */
#include "kernel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A(n) (c->r[4 + (n)])

void *la_at3p_open(int channels, int block_align);
void la_at3p_close(void *ctx);
void la_at3p_reset(void *ctx);
int la_at3p_decode(void *ctx, const unsigned char *frame, int size, float *left, float *right);

#define ERR_ATRAC_BAD_ID       0x80630005u
#define ERR_ATRAC_UNKNOWN_FMT  0x80630006u
#define ERR_ATRAC_NO_ID        0x80630003u
#define ERR_ATRAC_ALL_DECODED  0x80630024u
#define ERR_ATRAC_NO_LOOP_INFO 0x80630021u

#define MAX_ATRAC 6

typedef struct {
    int used, plus, channels, block_align, samples_per_frame;
    u32 buf, size;               /* the file in guest memory */
    u32 data_off, data_size;     /* the "data" chunk */
    u32 pos;                     /* next frame, from data_off */
    int loop_num;                /* -1: forever */
    int loop_start, loop_end;    /* in samples, -1: none */
    u32 sample_pos;
    u32 first_skip;              /* samples the encoder put in front (fact chunk) */
    void *dec;
} Atrac;

static Atrac g_at[MAX_ATRAC];

static u32 rd32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u16 rd16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }

static Atrac *atrac_of(u32 id) { return id < MAX_ATRAC && g_at[id].used ? &g_at[id] : NULL; }

/* sceAtracSetDataAndGetID(buffer, size) */
u32 atrac_SetDataAndGetID(CPU *c)
{
    u32 buf = A(0), size = A(1);
    const u8 *p = PTR(buf);
    if (size < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4)) return ERR_ATRAC_UNKNOWN_FMT;
    int id;
    for (id = 0; id < MAX_ATRAC && g_at[id].used; id++) {}
    if (id == MAX_ATRAC) return ERR_ATRAC_NO_ID;
    Atrac *a = &g_at[id];
    memset(a, 0, sizeof *a);
    a->buf = buf; a->size = size; a->loop_start = a->loop_end = -1;
    u32 riff_end = rd32(p + 4) + 8;
    if (riff_end > size) riff_end = size;
    for (u32 o = 12; o + 8 <= riff_end;) {
        u32 len = rd32(p + o + 4);
        const u8 *d = p + o + 8;
        if (!memcmp(p + o, "fmt ", 4) && len >= 16) {
            u16 tag = rd16(d);
            a->channels = rd16(d + 2);
            a->block_align = rd16(d + 12);
            a->plus = tag == 0xFFFE;            /* extensible: ATRAC3plus; 0x0270 is ATRAC3 */
        } else if (!memcmp(p + o, "fact", 4) && len >= 8) {
            a->first_skip = rd32(d + 4);
        } else if (!memcmp(p + o, "smpl", 4) && len >= 36 + 24 && rd32(d + 28)) {
            a->loop_start = (int)rd32(d + 36 + 8);
            a->loop_end = (int)rd32(d + 36 + 12);
        } else if (!memcmp(p + o, "data", 4)) {
            a->data_off = o + 8;
            a->data_size = len;
            break;
        }
        o += 8 + len + (len & 1);
    }
    if (!a->data_off || !a->block_align || a->channels < 1 || a->channels > 2) return ERR_ATRAC_UNKNOWN_FMT;
    if (a->data_off + a->data_size > size) a->data_size = size - a->data_off;
    a->samples_per_frame = a->plus ? 2048 : 1024;
    a->used = 1;
    if (a->plus) a->dec = la_at3p_open(a->channels, a->block_align);
    else { static int said; if (!said) { said = 1; rt_log("sound: an ATRAC3 file (not plus) plays as silence for now"); } }
    if (g_set.log_hle)
        rt_log("atrac %d: %s, %d channels, %d bytes a frame, %u bytes, loop %d-%d", id, a->plus ? "ATRAC3plus" : "ATRAC3",
               a->channels, a->block_align, a->data_size, a->loop_start, a->loop_end);
    return (u32)id;
}

u32 atrac_ReleaseAtracID(CPU *c)
{
    Atrac *a = atrac_of(A(0));
    if (!a) return ERR_ATRAC_BAD_ID;
    if (a->dec) la_at3p_close(a->dec);
    a->used = 0;
    return 0;
}

u32 atrac_SetLoopNum(CPU *c)
{
    Atrac *a = atrac_of(A(0));
    if (!a) return ERR_ATRAC_BAD_ID;
    a->loop_num = (int)A(1);
    return 0;
}

/* sceAtracDecodeData(id, out, &samples, &finished, &frames left) */
u32 atrac_DecodeData(CPU *c)
{
    Atrac *a = atrac_of(A(0));
    u32 out = A(1);
    if (!a) return ERR_ATRAC_BAD_ID;
    if (A(2)) SW(A(2), 0);
    if (A(3)) SW(A(3), 0);
    if (A(4)) SW(A(4), 0xFFFFFFFFu);                   /* all the data is in memory */
    /* a loop goes back to the frame that holds the loop start */
    if (a->loop_end >= 0 && a->loop_num != 0 && a->sample_pos > (u32)a->loop_end + a->first_skip) {
        u32 frame = ((u32)a->loop_start + a->first_skip) / (u32)a->samples_per_frame;
        a->pos = frame * (u32)a->block_align;
        a->sample_pos = frame * (u32)a->samples_per_frame;
        if (a->loop_num > 0) a->loop_num--;
        if (a->dec) la_at3p_reset(a->dec);
    }
    if (a->pos + (u32)a->block_align > a->data_size) {
        if (a->loop_num != 0) {                          /* no loop points: the whole file */
            a->pos = 0; a->sample_pos = 0;
            if (a->loop_num > 0) a->loop_num--;
            if (a->dec) la_at3p_reset(a->dec);
        } else {
            if (A(3)) SW(A(3), 1);
            return ERR_ATRAC_ALL_DECODED;
        }
    }
    int n = a->samples_per_frame;
    s16 *o = out ? (s16 *)PTR(out) : NULL;
    if (o) memset(o, 0, (size_t)n * 4);
    if (a->dec && o) {
        static float L[2048 + 64], R[2048 + 64];
        int got = la_at3p_decode(a->dec, PTR(a->buf + a->data_off + a->pos), a->block_align, L, R);
        if (got > 0) {
            if (got > 2048) got = 2048;
            for (int i = 0; i < got; i++) {
                float l = L[i], r = a->channels == 2 ? R[i] : L[i];
                int x = (int)(l * 32768.0f), y = (int)(r * 32768.0f);
                o[2 * i] = (s16)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
                o[2 * i + 1] = (s16)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
            }
        }
    }
    a->pos += (u32)a->block_align;
    a->sample_pos += (u32)n;
    if (A(2)) SW(A(2), (u32)n);
    if (a->pos + (u32)a->block_align > a->data_size && a->loop_num == 0 && A(3)) SW(A(3), 1);
    return 0;
}
