/* ge_d3d.inc: the GE drawn with Direct3D 11, on the processor (WARP) or on the graphics card you choose.

   Included into ge.c (it uses the Raster state and Target records directly). It compiles
   shaders once, and uses WARP only.

   Each render target lives in a Direct3D texture with its own depth/stencil buffer. The
   copy in Target.color is only refreshed when someone needs the pixels (VRAM write-back,
   screenshots). VRAM is written back when the game or the GE reads a target's memory as
   anything other than a texture of the same format; drawing into a target that is then
   used as a texture stays in Direct3D. */

#include <d3d11.h>
#include <d3dcompiler.h>

typedef struct GdTarget {
    int W, H;
    ID3D11Texture2D *color, *depth, *snap, *stage;
    ID3D11RenderTargetView *rtv;
    ID3D11DepthStencilView *dsv;
    ID3D11ShaderResourceView *snap_srv, *color_srv, *depth_srv;   /* depth_srv: only for FSR 3 */
    int st_stale;                       /* the stencil is only in the alpha (ge_fsr.inc) */
    int snap_stale;                     /* drawn to since the sampling copy was taken */
    D3D11_RECT dirty;                   /* ... and where: the copy only needs this part */
    struct VkTarget *vk;                /* the same in Vulkan (ge_vk.inc) */
} GdTarget;

typedef struct { float x, y, z, w; float r, g, b, a; float u, v, fog, pad; } GdVert;

typedef struct {
    int m0[4];      /* tex_on, tfunc, talpha, tdouble */
    int m1[4];      /* fog_on, atest_on, afunc, clear */
    int m2[4];      /* aref, amask, stencil value into alpha (on, value) */
    float tenv[4], fogc[4], uvxf[4];
    int m3[4];      /* palette lookup: on (2: one byte of a 32-bit pixel), shift, mask, start | target format << 8 */
    float ex[4];    /* texture width in texels */
} GdConst;

/* ge_vk.inc draws instead of all this when Vulkan was chosen: g_vk 1. (2, test runs: both, to compare) */
static int g_vk;
struct VkTex;
static int vk_init(void);
static struct VkTarget *vk_target_new(int W, int H, float far_end);
static void vk_target_reset(struct VkTarget *t, float far_end);
static void vk_target_free(struct VkTarget *t);
static void vk_target_upload(struct VkTarget *t, const u32 *px);
static void vk_target_download(struct VkTarget *t, u32 *px);
static void vk_compare(struct VkTarget *t, const u32 *px);
static struct VkTex *vk_tex_new(int w, int h, int levels, const D3D11_SUBRESOURCE_DATA *sd);
static void vk_tex_free(struct VkTex *t);
static void vk_submit(const Raster *Q, struct VkTarget *g, int n);
static int vk_present(Target *t, HWND hwnd, int widescreen);
static void vk_kick(void);
static void gd_pace(void);

static DWORD g_gd_thread;
static ID3D11Device *g_dev;
static ID3D11DeviceContext *g_ctx;
static ID3D11VertexShader *g_vs, *g_vs_blit;
static ID3D11PixelShader *g_ps, *g_ps_blit;
static ID3D11InputLayout *g_il;
static ID3D11Buffer *g_vb, *g_cb, *g_cb_blit;
static ID3D11RasterizerState *g_rs;
static ID3D11SamplerState *g_samp[8];
static IDXGISwapChain *g_swap;
static ID3D11RenderTargetView *g_back_rtv;
static int g_swap_w, g_swap_h;
static UINT g_vb_pos;
static u64 g_gd_draws;   /* counts batches drawn: a new picture since the last present? */
u64 g_gd_snaps, g_gd_batches, g_gd_zout, g_gd_present_us;
static u64 gd_now_us(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (u64)(c.QuadPart * 1000000.0 / f.QuadPart); }   /* for the speed log */
#define GD_VB_BYTES (8u << 20)

static const char *g_gd_hlsl =
"cbuffer C : register(b0) { int4 m0; int4 m1; int4 m2; float4 tenv; float4 fogc; float4 uvxf; int4 m3; float4 ex; };\n"
/* The settings a draw can have. gd_shader() compiles a small shader per combination in use, with these as
   constants; without them (the first, general shader) they are read from the constant buffer. */
"#ifndef S_FUNC\n"
"#define S_TEX (m0.x)\n#define S_FUNC (m0.y)\n#define S_TALPHA (m0.z)\n#define S_DOUBLE (m0.w)\n"
"#define S_FOG (m1.x)\n#define S_ATEST (m1.y)\n#define S_AFUNC (m1.z)\n#define S_CLEAR (m1.w)\n"
"#define S_STENCIL (m2.z)\n#define S_DEPAL (m3.x)\n#define S_BLOCK (fogc.w > 0)\n"
"#endif\n"
"Texture2D tx : register(t0); SamplerState sm : register(s0); Texture2D pal : register(t1);\n"
/* a render target read as palette indices: rebuild the PSP pixel value, then look it up */
"float4 depal(float4 t, float u) {\n"
"  int f = m3.w >> 8; uint v;\n"
"  if (f == 3) { uint4 q = (uint4)round(t * 255); v = q.r | q.g << 8 | q.b << 16 | q.a << 24; }\n"
"  else if (f == 0) { uint3 q = (uint3)round(t.rgb * float3(31, 63, 31)); v = q.r | q.g << 5 | q.b << 11; }\n"
"  else if (f == 1) { uint4 q = (uint4)round(t * float4(31, 31, 31, 1)); v = q.r | q.g << 5 | q.b << 10 | q.a << 15; }\n"
"  else { uint4 q = (uint4)round(t * 15); v = q.r | q.g << 4 | q.b << 8 | q.a << 12; }\n"
"  if (S_DEPAL == 2) v = (v >> (((uint)floor(u * ex.x) & 3) * 8)) & 255;\n"
"  uint i = (((v >> (uint)m3.y) & (uint)m3.z) | ((uint)(m3.w & 31) << 4)) & 511;\n"
"  return pal.Load(int3(i, 0, 0)); }\n"
"struct VI { float4 p : POSITION; float4 c : COLOR; float3 t : TEXCOORD0; };\n"
"struct VO { float4 p : SV_Position; float4 c : COLOR; float3 t : TEXCOORD0; };\n"
"VO vs(VI i) { VO o; o.p = i.p; o.c = i.c / 255.0; o.t = i.t; return o; }\n"
"bool cmp(int f, int a, int b) {\n"
"  if (f == 0) return false; if (f == 1) return true; if (f == 2) return a == b; if (f == 3) return a != b;\n"
"  if (f == 4) return a < b; if (f == 5) return a <= b; if (f == 6) return a > b; return a >= b; }\n"
/* two outputs (dual-source blending): o.c0 is stored, its alpha the stencil value when the
   draw writes the stencil (the PSP keeps the stencil in the picture's alpha); blending
   uses the draw's own alpha from o.c1 */
"struct PO { float4 c0 : SV_Target0; float4 c1 : SV_Target1; };\n"
"PO ps(VO i) {\n"
"  PO o; float4 c = saturate(i.c);\n"
"  if (S_CLEAR) { o.c0 = c; o.c1 = c; return o; }\n"
"  if (S_TEX) {\n"
/* video memory read as data (fogc.w: the picture's scale): every pixel of a PSP pixel's block
   reads the texel the PSP read at its centre. Read in between, a pass that steps 4 bytes per
   pixel to pick one colour channel hits two others in turn: vertical stripes. */
"    float2 uv = i.t.xy;\n"
"    if (S_BLOCK) { float2 d = (floor(i.p.xy / fogc.w) + 0.5) * fogc.w - i.p.xy; uv += ddx(i.t.xy) * d.x + ddy(i.t.xy) * d.y + tenv.w; }\n"
"    float4 t = tx.Sample(sm, uv * uvxf.xy + uvxf.zw);\n"
"    if (S_DEPAL) t = depal(t, uv.x);\n"
"    float3 o;\n"
"    if (S_FUNC == 0) o = c.rgb * t.rgb;\n"
"    else if (S_FUNC == 1) o = S_TALPHA ? lerp(c.rgb, t.rgb, t.a) : t.rgb;\n"
"    else if (S_FUNC == 2) o = c.rgb * (1 - t.rgb) + tenv.rgb * t.rgb;\n"
"    else if (S_FUNC == 3) o = t.rgb;\n"
"    else o = c.rgb + t.rgb;\n"
"    if (S_DOUBLE) o *= 2;\n"
"    c.rgb = saturate(o);\n"
"    if (S_TALPHA) { if (S_FUNC == 0 || S_FUNC == 2 || S_FUNC == 4) c.a *= t.a; else if (S_FUNC == 3) c.a = t.a; }\n"
"  }\n"
"  if (S_FOG) { float f = saturate(i.t.z); c.rgb = c.rgb * f + fogc.rgb * (1 - f); }\n"
"  if (S_ATEST) { int a = (int)(c.a * 255 + 0.5) & m2.y; if (!cmp(S_AFUNC, a, m2.x & m2.y)) discard; }\n"
"  o.c0 = c; o.c1 = c;\n"
"  if (S_STENCIL) o.c0.a = m2.w / 255.0;\n"
"  return o;\n"
"}\n"
/* the final picture onto the window */
"cbuffer B : register(b0) { float4 rect; float4 uvr; float4 px; };\n"
"struct BO { float4 p : SV_Position; float2 t : TEXCOORD0; };\n"
"BO vs_blit(uint id : SV_VertexID) { BO o; float2 q = float2(id & 1, id >> 1);\n"
"  o.p = float4(rect.x + q.x * rect.z, rect.y - q.y * rect.w, 0, 1); o.t = q * uvr.xy; return o; }\n"
/* px.xy: one pixel of the drawn picture. px.z: how many of them make one on the screen (more than 2: read them
   all, or edges flicker). px.w: smooth the edges first. An edge is found by brightness, and the picture is mixed
   along it, never across. */
"float3 rd(float2 t) { return tx.SampleLevel(sm, clamp(t, 0, uvr.xy), 0).rgb; }\n"
"float lum(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }\n"
"float3 edge(float2 t) {\n"
"  float3 c = rd(t); float m = lum(c), a = lum(rd(t + px.xy * float2(-1, -1))), b = lum(rd(t + px.xy * float2(1, -1))),\n"
"    d = lum(rd(t + px.xy * float2(-1, 1))), e = lum(rd(t + px.xy));\n"
"  float lo = min(m, min(min(a, b), min(d, e))), hi = max(m, max(max(a, b), max(d, e)));\n"
"  if (hi - lo < max(0.04, hi * 0.125)) return c;\n"
"  float2 g = float2((d + e) - (a + b), (a + d) - (b + e));\n"
"  g = clamp(g / (min(abs(g.x), abs(g.y)) + max((a + b + d + e) * 0.03125, 0.0078125)), -8, 8) * px.xy;\n"
"  float3 n = (rd(t - g / 6) + rd(t + g / 6)) * 0.5, w = n * 0.5 + (rd(t - g * 0.5) + rd(t + g * 0.5)) * 0.25;\n"
"  float l = lum(w); return l < lo || l > hi ? n : w; }\n"
"float4 ps_blit(BO i) : SV_Target {\n"
"  int n = (int)clamp(ceil(px.z * 0.5 - 0.01), 1, 4); float3 s = 0;\n"
"  for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {\n"
"    float2 t = i.t + px.xy * px.z * ((float2(x, y) + 0.5) / n - 0.5);\n"
"    if (px.w > 0) s += edge(t); else s += rd(t); }\n"
"  return float4(s / (n * n), 1); }\n";

static void *gd_compile(const char *entry, const char *model)
{
    ID3DBlob *b = NULL, *err = NULL;
    if (FAILED(D3DCompile(g_gd_hlsl, strlen(g_gd_hlsl), "ge", NULL, NULL, entry, model, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &err))) {
        rt_log("GE (Direct3D): shader %s did not compile: %s", entry, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?");
        return NULL;
    }
    return b;
}

/* The small shader for this draw's settings (the general one if it can't be made). WARP runs shaders on
   the processor, for every pixel: deciding everything once instead of per pixel is a large part of the time. */
u64 g_gd_shader_us; int g_gd_shaders;
static ID3D11PixelShader *gd_shader(const GdConst *k)
{
    static struct { u32 key; ID3D11PixelShader *ps; } cache[256];
    static int n, last;
    extern int g_perf_turn;
    static int mode = -1;
    if (mode < 0) { const char *e = getenv("NATIVE_BIG_SHADER"); mode = e ? atoi(e) : 0; }
    if (mode == 1 || (mode == 2 && (g_perf_turn & 1))) return g_ps;         /* to compare: 1 = the old way, 2 = in turn */
    int tex = k->m0[0] != 0, clear = k->m1[3] != 0, v[11] = {0};
    v[7] = clear;
    if (!clear) {
        v[0] = tex;
        if (tex) { v[1] = k->m0[1] > 4 ? 4 : k->m0[1]; v[2] = k->m0[2] != 0; v[3] = k->m0[3] != 0; v[9] = k->m3[0]; v[10] = k->fogc[3] > 0; }
        v[4] = k->m1[0] != 0;
        if (k->m1[1] && k->m1[2] != 1) { v[5] = 1; v[6] = k->m1[2] & 7; }   /* a test that always passes is no test */
        v[8] = k->m2[2] != 0;
    }
    u32 key = (u32)(v[0] | v[1] << 1 | v[2] << 4 | v[3] << 5 | v[4] << 6 | v[5] << 7 | v[6] << 8 | v[7] << 11 | v[8] << 12 | v[9] << 13 | v[10] << 15);
    if (last < n && cache[last].key == key) return cache[last].ps;
    for (int i = 0; i < n; i++) if (cache[i].key == key) { last = i; return cache[i].ps; }
    if (n == 256) return g_ps;
    u64 t0 = gd_now_us();
    static const char *names[11] = {"S_TEX", "S_FUNC", "S_TALPHA", "S_DOUBLE", "S_FOG", "S_ATEST", "S_AFUNC", "S_CLEAR", "S_STENCIL", "S_DEPAL", "S_BLOCK"};
    char num[11][4];
    D3D_SHADER_MACRO mac[12];
    for (int i = 0; i < 11; i++) { snprintf(num[i], sizeof num[i], "%d", v[i]); mac[i].Name = names[i]; mac[i].Definition = num[i]; }
    mac[11].Name = NULL; mac[11].Definition = NULL;
    ID3DBlob *b = NULL, *err = NULL;
    ID3D11PixelShader *ps = NULL;
    if (FAILED(D3DCompile(g_gd_hlsl, strlen(g_gd_hlsl), "ge", mac, NULL, "ps", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &err)))
        rt_log("GE (Direct3D): small shader %05X did not compile: %s", key, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?");
    else ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &ps);
    if (b) ID3D10Blob_Release(b);
    if (err) ID3D10Blob_Release(err);
    cache[n].key = key; cache[n].ps = ps ? ps : g_ps; last = n++;
    g_gd_shader_us += gd_now_us() - t0; g_gd_shaders = n;
    rt_log("GE: shader %d for settings %05X made in %.1f ms", n, key, (gd_now_us() - t0) / 1000.0);
    return cache[last].ps;
}

#include "ge_card.inc"
static void taa_start(void);
static int gd_init(void)
{
    if ((g_vk = vk_init()) == 1) {                 /* Vulkan, if chosen and there (ge_vk.inc) */
        g_gd_thread = GetCurrentThreadId();
        { void prof_start(void); prof_start(); }
        return 1;
    }
    HRESULT hr = card_device();                    /* the processor, unless a card was chosen (ge_card.inc) */
    if (FAILED(hr)) {
        rt_log("GE: Direct3D 11 is not available; drawing with the older renderer");
        return 0;
    }
    ID3DBlob *vs = gd_compile("vs", "vs_4_0"), *ps = gd_compile("ps", "ps_4_0");
    ID3DBlob *vsb = gd_compile("vs_blit", "vs_4_0"), *psb = gd_compile("ps_blit", "ps_4_0");
    if (!vs || !ps || !vsb || !psb) return 0;
    ID3D11Device_CreateVertexShader(g_dev, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), NULL, &g_vs);
    ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps), NULL, &g_ps);
    ID3D11Device_CreateVertexShader(g_dev, ID3D10Blob_GetBufferPointer(vsb), ID3D10Blob_GetBufferSize(vsb), NULL, &g_vs_blit);
    ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(psb), ID3D10Blob_GetBufferSize(psb), NULL, &g_ps_blit);
    D3D11_INPUT_ELEMENT_DESC el[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    ID3D11Device_CreateInputLayout(g_dev, el, 3, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), &g_il);
    D3D11_BUFFER_DESC bd = {GD_VB_BYTES, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &g_vb);
    D3D11_BUFFER_DESC cd = {sizeof(GdConst), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Device_CreateBuffer(g_dev, &cd, NULL, &g_cb);
    cd.ByteWidth = 48;
    ID3D11Device_CreateBuffer(g_dev, &cd, NULL, &g_cb_blit);
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, FALSE, TRUE, FALSE, FALSE};
    ID3D11Device_CreateRasterizerState(g_dev, &rd, &g_rs);
    for (int i = 0; i < 8; i++) {
        D3D11_SAMPLER_DESC s = {0};
        s.Filter = (i & 1) ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT;
        if ((i & 1) && g_card) { s.Filter = D3D11_FILTER_ANISOTROPIC; s.MaxAnisotropy = (UINT)g_set.aniso; }   /* costs a card next to nothing */
        s.AddressU = (i & 2) ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
        s.AddressV = (i & 4) ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
        s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        ID3D11Device_CreateSamplerState(g_dev, &s, &g_samp[i]);
    }
    taa_start();
    g_gd_thread = GetCurrentThreadId();
    { void prof_start(void); prof_start(); }
    return 1;
}

/* ------------------------------------------------------------------ targets and textures */

static void gd_all_dirty(GdTarget *g)
{
    g->snap_stale = 1;
    g->dirty.left = g->dirty.top = 0; g->dirty.right = g->W; g->dirty.bottom = g->H;
}

/* Remember where this batch draws (never more than its scissor rectangle). */
static void gd_mark_dirty(GdTarget *g, const D3D11_RECT *sc, const GdVert *v, int n)
{
    D3D11_RECT r = *sc;
    if (n <= 192) {
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        int ok = 1;
        for (int i = 0; i < n && ok; i++) {
            if (!(v[i].w > 0)) { ok = 0; break; }
            float x = (v[i].x / v[i].w + 1) * 0.5f * (float)g->W, y = (1 - v[i].y / v[i].w) * 0.5f * (float)g->H;
            if (!(x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f)) { ok = 0; break; }
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
        if (ok && n) {
            LONG a = (LONG)floorf(x0) - 1, b = (LONG)floorf(y0) - 1, c = (LONG)ceilf(x1) + 1, d = (LONG)ceilf(y1) + 1;
            if (a > r.left) r.left = a;
            if (b > r.top) r.top = b;
            if (c < r.right) r.right = c;
            if (d < r.bottom) r.bottom = d;
        }
    }
    if (r.left < 0) r.left = 0;
    if (r.top < 0) r.top = 0;
    if (r.right > g->W) r.right = g->W;
    if (r.bottom > g->H) r.bottom = g->H;
    if (r.left >= r.right || r.top >= r.bottom) return;       /* drew nothing */
    if (!g->snap_stale) { g->dirty = r; g->snap_stale = 1; return; }
    if (r.left < g->dirty.left) g->dirty.left = r.left;
    if (r.top < g->dirty.top) g->dirty.top = r.top;
    if (r.right > g->dirty.right) g->dirty.right = r.right;
    if (r.bottom > g->dirty.bottom) g->dirty.bottom = r.bottom;
}

static void fsr_leave(GdTarget *g);
static void taa_gone(GdTarget *g);
static GdTarget *gd_target_new(int W, int H)
{
    int tries = 0;
again:;
    GdTarget *g = need_mem(1, sizeof *g);
    g->W = W; g->H = H;
    if (g_vk) { g->vk = vk_target_new(W, H, 1.0f); if (g_vk == 1) return g; }
    D3D11_TEXTURE2D_DESC d = {(UINT)W, (UINT)H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
                              D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g->color);
    ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)g->color, NULL, &g->rtv);
    ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)g->color, NULL, &g->color_srv);
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g->snap);
    ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)g->snap, NULL, &g->snap_srv);
    d.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (g_fsr) { d.Format = DXGI_FORMAT_R24G8_TYPELESS; d.BindFlags |= D3D11_BIND_SHADER_RESOURCE; }     /* (its depth is read, too) */
    ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g->depth);
    if (g_fsr) {
        D3D11_DEPTH_STENCIL_VIEW_DESC zd; memset(&zd, 0, sizeof zd);
        zd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; zd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC zv; memset(&zv, 0, sizeof zv);
        zv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; zv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; zv.Texture2D.MipLevels = 1;
        ID3D11Device_CreateDepthStencilView(g_dev, (ID3D11Resource *)g->depth, &zd, &g->dsv);
        ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)g->depth, &zv, &g->depth_srv);
    } else
    ID3D11Device_CreateDepthStencilView(g_dev, (ID3D11Resource *)g->depth, NULL, &g->dsv);
    if (!g->rtv || !g->color_srv || !g->snap_srv || !g->dsv) {      /* out of memory: wait for some */
        gd_target_free(g);
        if (++tries > 60) rt_fatal("Windows has no memory left. Close other programs and start the game again.");
        Sleep(250);
        goto again;
    }
    /* The PSP GE uses the conventional 0-near, 1-far depth range. A fresh target must
       start at the far plane so its first LESS/LEQUAL geometry can pass, just like a
       cleared PSP depth buffer. Starting at zero silently hides every 3D mesh. */
    ID3D11DeviceContext_ClearDepthStencilView(g_ctx, g->dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    gd_all_dirty(g);
    return g;
}

#define GD_RELEASE(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)

static void gd_target_free(GdTarget *g)
{
    if (!g) return;
    if (g->vk) vk_target_free(g->vk);
    taa_gone(g);
    GD_RELEASE(g->depth_srv);
    GD_RELEASE(g->rtv); GD_RELEASE(g->dsv); GD_RELEASE(g->snap_srv); GD_RELEASE(g->color_srv);
    GD_RELEASE(g->color); GD_RELEASE(g->depth); GD_RELEASE(g->snap); GD_RELEASE(g->stage);
    free(g);
}

/* As good as new, without making it anew. */
static void gd_target_reset(GdTarget *g)
{
    if (g_vk) { vk_target_reset(g->vk, 1.0f); if (g_vk == 1) return; }
    taa_gone(g);
    g->st_stale = 0;
    ID3D11DeviceContext_ClearDepthStencilView(g_ctx, g->dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    gd_all_dirty(g);
}

static void gd_target_upload(GdTarget *g, const u32 *px)
{
    if (g_vk) { vk_target_upload(g->vk, px); if (g_vk == 1) return; }
    fsr_leave(g);
    g->st_stale = g_fsr;
    ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)g->color, 0, NULL, px, (UINT)g->W * 4, 0);
    gd_all_dirty(g);
}

static void gd_target_download(GdTarget *g, u32 *px)
{
    if (g_vk == 1) { vk_target_download(g->vk, px); return; }
    fsr_leave(g);
    if (!g->stage) {
        D3D11_TEXTURE2D_DESC d = {(UINT)g->W, (UINT)g->H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g->stage);
    }
    ID3D11DeviceContext_CopyResource(g_ctx, (ID3D11Resource *)g->stage, (ID3D11Resource *)g->color);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g->stage, 0, D3D11_MAP_READ, 0, &m))) return;
    for (int y = 0; y < g->H; y++) memcpy(px + (size_t)y * g->W, (u8 *)m.pData + (size_t)y * m.RowPitch, (size_t)g->W * 4);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g->stage, 0);
    if (g_vk) vk_compare(g->vk, px);
}

typedef struct GdTex { ID3D11Texture2D *tex; ID3D11ShaderResourceView *srv; struct VkTex *vk; } GdTex;

static GdTex *gd_tex_new(int w, int h, const u32 *px)
{
    GdTex *t = calloc(1, sizeof *t);
    D3D11_TEXTURE2D_DESC d = {(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA sd = {px, (UINT)w * 4, 0};
    if (g_vk) { t->vk = vk_tex_new(w, h, 1, &sd); if (g_vk == 1) return t; }
    ID3D11Device_CreateTexture2D(g_dev, &d, &sd, &t->tex);
    ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)t->tex, NULL, &t->srv);
    return t;
}

static void gd_tex_free(GdTex *t)
{
    if (!t) return;
    if (t->vk) vk_tex_free(t->vk);
    GD_RELEASE(t->srv); GD_RELEASE(t->tex);
    free(t);
}

/* ------------------------------------------------------------------ state objects (cached) */

typedef struct { D3D11_BLEND_DESC d; ID3D11BlendState *s; } BlendCache;
typedef struct { D3D11_DEPTH_STENCIL_DESC d; ID3D11DepthStencilState *s; } DepthCache;
static BlendCache g_bc[256]; static int g_nbc;
static DepthCache g_dc[256]; static int g_ndc;

static ID3D11BlendState *gd_blend(const D3D11_BLEND_DESC *d)
{
    for (int i = 0; i < g_nbc; i++) if (!memcmp(&g_bc[i].d, d, sizeof *d)) return g_bc[i].s;
    ID3D11BlendState *s = NULL;
    ID3D11Device_CreateBlendState(g_dev, d, &s);
    if (g_nbc < 256) { g_bc[g_nbc].d = *d; g_bc[g_nbc++].s = s; }
    return s;
}

static ID3D11DepthStencilState *gd_depth(const D3D11_DEPTH_STENCIL_DESC *d)
{
    for (int i = 0; i < g_ndc; i++) if (!memcmp(&g_dc[i].d, d, sizeof *d)) return g_dc[i].s;
    ID3D11DepthStencilState *s = NULL;
    ID3D11Device_CreateDepthStencilState(g_dev, d, &s);
    if (g_ndc < 256) { g_dc[g_ndc].d = *d; g_dc[g_ndc++].s = s; }
    return s;
}

static const D3D11_COMPARISON_FUNC k_cmp[8] = {
    D3D11_COMPARISON_NEVER, D3D11_COMPARISON_ALWAYS, D3D11_COMPARISON_EQUAL, D3D11_COMPARISON_NOT_EQUAL,
    D3D11_COMPARISON_LESS, D3D11_COMPARISON_LESS_EQUAL, D3D11_COMPARISON_GREATER, D3D11_COMPARISON_GREATER_EQUAL};
static const D3D11_STENCIL_OP k_sop[8] = {
    D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_ZERO, D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_INVERT,
    D3D11_STENCIL_OP_INCR_SAT, D3D11_STENCIL_OP_DECR_SAT, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP};

/* One PSP blend factor. The doubled ones (2 x alpha) have no Direct3D match: plain alpha. */
static D3D11_BLEND gd_factor(int k, int is_src, u32 fix, u32 other_fix, int other_is_fix, int *use_const)
{
    switch (k) {
    case 0: return is_src ? D3D11_BLEND_DEST_COLOR : D3D11_BLEND_SRC_COLOR;
    case 1: return is_src ? D3D11_BLEND_INV_DEST_COLOR : D3D11_BLEND_INV_SRC_COLOR;
    case 2: case 6: return D3D11_BLEND_SRC1_ALPHA;
    case 3: case 7: return D3D11_BLEND_INV_SRC1_ALPHA;
    case 4: case 8: return D3D11_BLEND_DEST_ALPHA;
    case 5: case 9: return D3D11_BLEND_INV_DEST_ALPHA;
    default:
        fix &= 0xFFFFFF;
        if (fix == 0xFFFFFF) return D3D11_BLEND_ONE;
        if (fix == 0) return D3D11_BLEND_ZERO;
        /* one constant colour per draw: the other factor may already hold it, or its inverse */
        if (other_is_fix && (other_fix & 0xFFFFFF) != 0 && (other_fix & 0xFFFFFF) != 0xFFFFFF && *use_const) {
            if ((fix ^ 0xFFFFFF) == (other_fix & 0xFFFFFF)) return D3D11_BLEND_INV_BLEND_FACTOR;
            return D3D11_BLEND_BLEND_FACTOR;
        }
        *use_const = 1;
        return D3D11_BLEND_BLEND_FACTOR;
    }
}

/* ------------------------------------------------------------------ drawing */

#define GD_BATCH 65536
static GdVert g_gb[GD_BATCH];
static int g_ngb;
static Raster g_gb_state;                 /* the state the batched vertices are drawn with */
static GdTex *g_gb_tex;

static int g_gb_moves;                    /* the batch has 3D things with a last place (TAA) */
#include "ge_taa.inc"
extern u64 g_gd_zout;
static void gd_vertex(GdVert *o, const Vtx *v, const Raster *Q, int through, const Vtx *colsrc)
{
    float W = (float)(Q->t->w * Q->s), H = (float)(Q->t->h * Q->s);
    float iw = through ? 1.0f : v->w, w = iw > 0 ? 1.0f / iw : 1.0f;
    /* Not clamped here: clamping a corner moves the whole triangle's depth plane, so objects
       behind a large wall could win the depth test and show through it. With depth clipping
       off, Direct3D clamps each pixel's depth to 0..1 instead, as the PSP does. */
    /* GE depth clears use a screen-space rectangle whose vertex depth is -1. That is
       a placeholder, not the clear value: the PSP clears depth to the far plane. If
       it reaches D3D unchanged it clamps to zero and rejects every positive-depth
       mesh in the frame. */
    float z = Q->clear && (Q->clear_bits & 4) ? 1.0f : v->z / 65535.0f;
    if (!through && (z < 0 || z > 1)) g_gd_zout++;
    o->x = (v->x / W * 2 - 1) * w;
    o->y = (1 - v->y / H * 2) * w;
    o->z = z * w;
    o->w = w;
    o->r = colsrc->r; o->g = colsrc->g; o->b = colsrc->b; o->a = colsrc->a;
    o->u = through && Q->uv_w ? v->u / Q->uv_w : v->u;
    o->v = through && Q->uv_h ? v->v / Q->uv_h : v->v;
    o->fog = v->fog;
    o->pad = 0;
    if (!g_taa) return;
    float *l = g_gm[o - g_gb];
    if (!through && !g_flat3d && v->pw > 0) {
        float pw = 1.0f / v->pw;
        l[0] = (v->px / W * 2 - 1) * pw; l[1] = (1 - v->py / H * 2) * pw; l[2] = pw;
        g_gb_moves = 1;
    } else { l[0] = o->x; l[1] = o->y; l[2] = w; }
    l[3] = 0;
    if (!through && !g_flat3d && taa_scene(Q)) { o->x += 2 * g_jx / (float)Q->t->gd->W * w; o->y -= 2 * g_jy / (float)Q->t->gd->H * w; }
}

static void gd_submit(void);
/* pixels drawn per render target (PSP pixels; times scale^2 on screen), for the speed log */
static struct { u32 addr; double px; } g_area[8];
static void gd_count_area(const Target *t, float a)
{
    for (int i = 0; i < 8; i++) {
        if (g_area[i].addr == t->addr || !g_area[i].addr) { g_area[i].addr = t->addr; g_area[i].px += a * t->s * t->s; return; }
    }
}
void gd_area_report(double sec)
{
    char b[512]; int n = 0;
    for (int i = 0; i < 8 && g_area[i].addr; i++) { n += snprintf(b + n, sizeof b - n, " %08X %.1f Mpx/s", g_area[i].addr, g_area[i].px / sec / 1e6); g_area[i].px = 0; g_area[i].addr = 0; }
    if (n) rt_log("drawn:%s", b);
}

static void gd_add_triangle(const Vtx *a, const Vtx *b, const Vtx *c, int through)
{
    const Raster *Q = &g_gb_state;
    float area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (area == 0) return;
    static int no_cull = -1; if (no_cull < 0) no_cull = getenv("NATIVE_NO_CULL") != NULL;
    if (!through && Q->cull_on && !no_cull) {
        int cw = area < 0;
        if (Q->cull_cw ? !cw : cw) return;
    }
    if (g_ngb + 3 > GD_BATCH) gd_submit();
    gd_count_area(Q->t, area < 0 ? -area / 2 : area / 2);
    const Vtx *col = Q->flat ? c : NULL;
    gd_vertex(&g_gb[g_ngb++], a, Q, through, col ? col : a);
    gd_vertex(&g_gb[g_ngb++], b, Q, through, col ? col : b);
    gd_vertex(&g_gb[g_ngb++], c, Q, through, col ? col : c);
}

static void gd_add_sprite(const Vtx *a, const Vtx *b, int through)
{
    const Raster *Q = &g_gb_state;
    if (g_ngb + 6 > GD_BATCH) gd_submit();
    gd_count_area(Q->t, fabsf((b->x - a->x) * (b->y - a->y)));
    Vtx q[4] = {*b, *b, *b, *b};
    q[0].x = a->x; q[0].y = a->y; q[0].u = a->u; q[0].v = a->v;
    q[1].x = b->x; q[1].y = a->y; q[1].u = b->u; q[1].v = a->v;
    q[2].x = a->x; q[2].y = b->y; q[2].u = a->u; q[2].v = b->v;
    q[3].x = b->x; q[3].y = b->y; q[3].u = b->u; q[3].v = b->v;
    for (int i = 0; i < 4; i++) q[i].w = 1.0f;       /* sprites are flat on the screen: no perspective */
    static const int ix[6] = {0, 1, 2, 1, 3, 2};
    for (int i = 0; i < 6; i++) {
        gd_vertex(&g_gb[g_ngb], &q[ix[i]], Q, through, b);
        if (!through) { g_gb[g_ngb].u = q[ix[i]].u; g_gb[g_ngb].v = q[ix[i]].v; }
        g_ngb++;
    }
}

static void gd_submit_(void);
static void gd_submit(void)
{
    if (!g_ngb) return;
    extern u64 g_perf_submit_us;
    u64 t0 = now_us();
    gd_submit_();
    g_perf_submit_us += now_us() - t0;
}
static void gd_submit_(void)
{
    if (!g_ngb) return;
    const Raster *Q = &g_gb_state;
    Target *t = Q->t;
    GdTarget *g = t->gd;
    int n = g_ngb;
    g_ngb = 0;
    if (!g) return;
    if (g_vk) { vk_submit(Q, g->vk, n); if (g_vk == 1) { t->gpu_dirty = 1; return; } }

    /* vertices */
    UINT bytes = (UINT)n * sizeof(GdVert);
    D3D11_MAP how = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (g_vb_pos + bytes > GD_VB_BYTES) { g_vb_pos = 0; how = D3D11_MAP_WRITE_DISCARD; }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_vb, 0, how, 0, &m))) return;
    memcpy((u8 *)m.pData + g_vb_pos, g_gb, bytes);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_vb, 0);
    UINT first = g_vb_pos / sizeof(GdVert), stride = sizeof(GdVert), off = 0;
    g_vb_pos += bytes;

    /* constants */
    GdConst k = {{0}};
    k.m0[0] = Q->tex_on; k.m0[1] = Q->tfunc; k.m0[2] = Q->talpha; k.m0[3] = Q->tdouble;
    k.m1[0] = Q->fog_on; k.m1[1] = Q->atest_on; k.m1[2] = Q->afunc; k.m1[3] = Q->clear;
    k.m2[0] = Q->aref; k.m2[1] = Q->amask;
    /* the stencil's new value goes into alpha too, where the PSP keeps it (zero or replace on pass) */
    int st_alpha = !Q->clear && Q->stencil_on && (Q->szpass == 1 || Q->szpass == 2) && (Q->amaskw >> 24) != 255;
    if (st_alpha) { k.m2[2] = 1; k.m2[3] = Q->szpass == 2 ? Q->sref : 0; }
    for (int i = 0; i < 3; i++) { k.tenv[i] = Q->tenv[i] / 255.0f; k.fogc[i] = Q->fogc[i] / 255.0f; }
    k.ex[0] = (float)Q->uv_w;
    if (Q->tex_on && (Q->tex_vram || (Q->tex_rt && Q->depal == 2))) { k.fogc[3] = (float)g->W / (float)t->w; k.tenv[3] = 0.05f / (float)(Q->uv_w ? Q->uv_w : 1); }
    if (Q->tex_on && Q->tex_rt && Q->depal) { k.m3[0] = Q->depal; k.m3[1] = Q->dp_shift; k.m3[2] = Q->dp_mask; k.m3[3] = Q->dp_start | Q->tex_rt->fmt << 8; }
    k.uvxf[0] = Q->uvxf[0]; k.uvxf[1] = Q->uvxf[1]; k.uvxf[2] = Q->uvxf[2]; k.uvxf[3] = Q->uvxf[3];
    if (SUCCEEDED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, &k, sizeof k);
        ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_cb, 0);
    }

    /* texture */
    ID3D11ShaderResourceView *srv = NULL;
    if (Q->tex_on) {
        if (Q->tex_rt && Q->tex_rt->gd) {
            GdTarget *src = Q->tex_rt->gd;
            if (src != g && !getenv("NATIVE_SNAP_ALL")) srv = src->color_srv;   /* another target: read it directly, no copy */
            else {                                 /* reading the target being drawn: from a copy */
                if (src->snap_stale) {
                    extern int g_perf_turn; static int mode = -1; if (mode < 0) { const char *e = getenv("NATIVE_WHOLE_SNAP"); mode = e ? atoi(e) : 0; }
                    int whole = mode == 1 || (mode == 2 && (g_perf_turn & 1));     /* to compare: 1 = the old way, 2 = in turn */
                    D3D11_BOX box = {(UINT)src->dirty.left, (UINT)src->dirty.top, 0, (UINT)src->dirty.right, (UINT)src->dirty.bottom, 1};
                    if (whole) ID3D11DeviceContext_CopyResource(g_ctx, (ID3D11Resource *)src->snap, (ID3D11Resource *)src->color);
                    else ID3D11DeviceContext_CopySubresourceRegion(g_ctx, (ID3D11Resource *)src->snap, 0, box.left, box.top, 0, (ID3D11Resource *)src->color, 0, &box);
                    src->snap_stale = 0;
                }
                srv = src->snap_srv;
                g_gd_snaps++;
            }
        } else if (Q->gd_tex) srv = ((GdTex *)Q->gd_tex)->srv;
    }

    /* blending and masks */
    D3D11_BLEND_DESC bd;
    memset(&bd, 0, sizeof bd);
    D3D11_RENDER_TARGET_BLEND_DESC *rb = &bd.RenderTarget[0];
    float bf[4] = {0, 0, 0, 0};
    u8 wm = 0;
    if (Q->clear) {
        if (Q->clear_bits & 1) wm |= D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        if (Q->clear_bits & 2) wm |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
    } else {
        if (((Q->rgbmask >> 16) & 255) != 255) wm |= D3D11_COLOR_WRITE_ENABLE_RED;
        if (((Q->rgbmask >> 8) & 255) != 255) wm |= D3D11_COLOR_WRITE_ENABLE_GREEN;
        if ((Q->rgbmask & 255) != 255) wm |= D3D11_COLOR_WRITE_ENABLE_BLUE;
        /* Alpha is the PSP's stencil: it changes only through stencil operations. With the stencil
           test off nothing is written there (as on the PSP and in PPSSPP). Writing the draw's own
           alpha made blob shadows leave their soft alpha behind, which the game's glow pass then
           looked up in a colour table: coloured speckles under every character's feet. */
        if (k.m2[2]) wm |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
    }
    rb->RenderTargetWriteMask = wm;
    rb->SrcBlendAlpha = D3D11_BLEND_ONE; rb->DestBlendAlpha = D3D11_BLEND_ZERO; rb->BlendOpAlpha = D3D11_BLEND_OP_ADD;
    if (Q->blend_on) {
        int use_const = 0;
        u32 cst;
        rb->BlendEnable = TRUE;
        rb->SrcBlend = gd_factor(Q->bsrc, 1, Q->fixa, Q->fixb, 0, &use_const);
        cst = Q->fixa;
        int had = use_const;
        rb->DestBlend = gd_factor(Q->bdst, 0, Q->fixb, Q->fixa, Q->bsrc == 10, &use_const);
        if (!had && use_const) cst = Q->fixb;
        static const D3D11_BLEND_OP ops[8] = {D3D11_BLEND_OP_ADD, D3D11_BLEND_OP_SUBTRACT, D3D11_BLEND_OP_REV_SUBTRACT,
                                              D3D11_BLEND_OP_MIN, D3D11_BLEND_OP_MAX, D3D11_BLEND_OP_MAX, D3D11_BLEND_OP_ADD, D3D11_BLEND_OP_ADD};
        rb->BlendOp = ops[Q->beq & 7];
        bf[0] = (cst & 255) / 255.0f; bf[1] = ((cst >> 8) & 255) / 255.0f; bf[2] = ((cst >> 16) & 255) / 255.0f; bf[3] = 1;
    } else {
        rb->SrcBlend = D3D11_BLEND_ONE; rb->DestBlend = D3D11_BLEND_ZERO; rb->BlendOp = D3D11_BLEND_OP_ADD;
    }

    /* depth and stencil */
    D3D11_DEPTH_STENCIL_DESC dd;
    memset(&dd, 0, sizeof dd);
    UINT sref = 0;
    dd.FrontFace.StencilFunc = dd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
    dd.BackFace = dd.FrontFace;
    if (Q->clear) {
        dd.DepthEnable = (Q->clear_bits & 4) != 0;
        dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        dd.DepthWriteMask = (Q->clear_bits & 4) ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        if (Q->clear_bits & 2) {              /* the stencil is cleared to the colour's alpha */
            dd.StencilEnable = TRUE; dd.StencilReadMask = dd.StencilWriteMask = 0xFF;
            dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
            dd.BackFace = dd.FrontFace;
            float a = g_gb[0].a;              /* g_gb still holds this batch's vertices */
            sref = (UINT)(a < 0 ? 0 : a > 255 ? 255 : a);
        }
    } else {
        dd.DepthEnable = Q->ztest_on;
        dd.DepthFunc = k_cmp[Q->zfunc & 7];
        dd.DepthWriteMask = Q->ztest_on && Q->zwrite ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        if (Q->stencil_on) {
            dd.StencilEnable = TRUE;
            dd.StencilReadMask = (UINT8)Q->smask; dd.StencilWriteMask = 0xFF;
            dd.FrontFace.StencilFunc = k_cmp[Q->sfunc & 7];
            dd.FrontFace.StencilFailOp = k_sop[Q->sfail & 7];
            dd.FrontFace.StencilDepthFailOp = k_sop[Q->szfail & 7];
            dd.FrontFace.StencilPassOp = k_sop[Q->szpass & 7];
            dd.BackFace = dd.FrontFace;
            sref = (UINT)Q->sref;
        }
    }
    D3D11_VIEWPORT vp = {0, 0, (float)g->W, (float)g->H, 0, 1};
    D3D11_RECT sc = {Q->sx0, Q->sy0, Q->sx1 + 1, Q->sy1 + 1};
    if (g->W != t->w * Q->s) {                /* drawn smaller for FSR 3 */
        float kx = (float)g->W / (float)(t->w * Q->s), ky = (float)g->H / (float)(t->h * Q->s);
        sc.left = (LONG)((float)sc.left * kx); sc.top = (LONG)((float)sc.top * ky); sc.right = (LONG)ceilf((float)sc.right * kx - 0.01f); sc.bottom = (LONG)ceilf((float)sc.bottom * ky - 0.01f);
    }
    if (g->st_stale && !Q->clear && Q->stencil_on && ((Q->sfunc & 7) > 1 || Q->szpass > 2 || Q->szfail > 2 || Q->sfail > 2)) fsr_stencil(g);
    { ID3D11ShaderResourceView *none[2] = {NULL, NULL}; ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 2, none); }
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &g->rtv, g->dsv);
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, gd_blend(&bd), bf, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, gd_depth(&dd), sref);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, g_il);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetVertexBuffers(g_ctx, 0, 1, &g_vb, &stride, &off);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, gd_shader(&k), NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 0, 1, &g_cb);
    ID3D11ShaderResourceView *srvs[2] = {srv, k.m3[0] && Q->gd_pal ? ((GdTex *)Q->gd_pal)->srv : NULL};
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 2, srvs);
    int si = (Q->tex_linear ? 1 : 0) | (Q->clamp_u ? 2 : 0) | (Q->clamp_v ? 4 : 0);
    if (Q->tex_rt) si |= 6;
    if (k.m3[0]) si &= ~1;                    /* indices can't be blended: read single pixels */
    ID3D11DeviceContext_PSSetSamplers(g_ctx, 0, 1, &g_samp[si]);
    ID3D11DeviceContext_Draw(g_ctx, (UINT)n, first);
    if (g_taa) { taa_motion(Q, g, first, (UINT)n); g_gb_moves = 0; }
    g_gd_batches++;
    gd_mark_dirty(g, &sc, g_gb, n);
    t->gpu_dirty = 1;
    g_gd_draws++;
}

/* ------------------------------------------------------------------ speed log: what Direct3D really did */

static ID3D11Query *g_pq;
static int g_pq_frames;
u64 g_pq_ps, g_pq_prims, g_pq_frames_done;      /* pixels shaded and triangles drawn, last measured stretch */
static void gd_stats_tick(void)
{
    if (!getenv("NATIVE_GPU_STATS")) return;
    if (!g_pq) {
        D3D11_QUERY_DESC qd = {D3D11_QUERY_PIPELINE_STATISTICS, 0};
        if (FAILED(ID3D11Device_CreateQuery(g_dev, &qd, &g_pq))) return;
        ID3D11DeviceContext_Begin(g_ctx, (ID3D11Asynchronous *)g_pq);
        g_pq_frames = 0;
        return;
    }
    if (++g_pq_frames < 30) return;
    ID3D11DeviceContext_End(g_ctx, (ID3D11Asynchronous *)g_pq);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS st;
    while (ID3D11DeviceContext_GetData(g_ctx, (ID3D11Asynchronous *)g_pq, &st, sizeof st, 0) == S_FALSE) SwitchToThread();
    rt_log("Direct3D, per picture: %.2f M pixels shaded, %.0f triangles drawn (%.0f after clipping)",
           st.PSInvocations / 30.0 / 1e6, st.CInvocations / 30.0, st.CPrimitives / 30.0);
    ID3D11DeviceContext_Begin(g_ctx, (ID3D11Asynchronous *)g_pq);
    g_pq_frames = 0;
}

/* ------------------------------------------------------------------ the window */

/* F3: how many new pictures a second the game shows, top left. Written with Windows' own text drawing, twice a second. */
static void gd_fps(int ch)
{
    enum { FW = 160, FH = 44 };
    static ID3D11Texture2D *tex; static ID3D11ShaderResourceView *srv;
    static HDC dc; static u32 *px; static u64 since; static int n;
    u64 now = gd_now_us();
    n++;
    if (!since) since = now;
    int due = now - since >= 500000;
    double fps = due ? n * 1e6 / (double)(now - since) : 0;
    if (due) { since = now; n = 0; }
    if (!g_set.fps) return;
    if (!tex) {
        BITMAPINFO bi = {{sizeof bi.bmiHeader, FW, -FH, 1, 32, BI_RGB}};
        D3D11_TEXTURE2D_DESC d = {FW, FH, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        dc = CreateCompatibleDC(NULL);
        HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
        if (!bm || FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &tex))) { g_set.fps = 0; return; }
        ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)tex, NULL, &srv);
        SelectObject(dc, bm);
        SelectObject(dc, CreateFontA(-30, 0, 0, 0, 600, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI"));
        SetTextColor(dc, RGB(120, 230, 120)); SetBkColor(dc, RGB(12, 16, 22));
        due = 1;
    }
    if (due) {
        char s[32]; RECT r = {0, 0, FW, FH};
        snprintf(s, sizeof s, fps > 0 ? " %.0f FPS" : " ... FPS", fps);
        ExtTextOutA(dc, 0, 1, ETO_OPAQUE, &r, s, (UINT)strlen(s), NULL);
        GdiFlush();
        ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)tex, 0, NULL, px, FW * 4, 0);
    }
    D3D11_MAPPED_SUBRESOURCE m;
    float k = ch / 1080.0f < 0.5f ? 0.5f : ch / 1080.0f, c[12] = {-1, 1, 2, 2, 1, 1, 0, 0, 1.0f / FW, 1.0f / FH, 1, 0};
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_cb_blit, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, c, sizeof c);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_cb_blit, 0);
    D3D11_VIEWPORT vp = {12 * k, 12 * k, FW * k, FH * k, 0, 1};
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &srv);
    ID3D11DeviceContext_Draw(g_ctx, 4, 0);
}

static int gd_present(Target *t, HWND hwnd, int widescreen)
{
    GdTarget *g = t->gd;
    if (!g || !hwnd) return 0;
    gd_pace();
    if (g_vk == 1) return vk_present(t, hwnd, widescreen);
    if (g_vk) vk_kick();
    RECT rc;
    GetClientRect(hwnd, &rc);
    int cw = rc.right > 0 ? rc.right : 1, ch = rc.bottom > 0 ? rc.bottom : 1;
    if (!g_swap) {
        IDXGIDevice *dd = NULL; IDXGIAdapter *ad = NULL; IDXGIFactory *fa = NULL;
        ID3D11Device_QueryInterface(g_dev, &IID_IDXGIDevice, (void **)&dd);
        if (dd) IDXGIDevice_GetAdapter(dd, &ad);
        if (ad) IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory, (void **)&fa);
        DXGI_SWAP_CHAIN_DESC sd = {0};
        sd.BufferDesc.Width = (UINT)cw; sd.BufferDesc.Height = (UINT)ch;
        sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.OutputWindow = hwnd;
        sd.Windowed = TRUE;
        /* Flip model: the compositor takes the picture as it is, no extra copy through the
           desktop (the old blit model cost more than drawing the whole frame in Direct3D). */
        sd.SwapEffect = getenv("NATIVE_BLIT_PRESENT") ? DXGI_SWAP_EFFECT_DISCARD : DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (sd.SwapEffect == DXGI_SWAP_EFFECT_DISCARD) sd.BufferCount = 1;
        if (fa) {
            IDXGIFactory_CreateSwapChain(fa, (IUnknown *)g_dev, &sd, &g_swap);
            if (!g_swap && sd.SwapEffect != DXGI_SWAP_EFFECT_DISCARD) {   /* older Windows: blit model */
                sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD; sd.BufferCount = 1;
                IDXGIFactory_CreateSwapChain(fa, (IUnknown *)g_dev, &sd, &g_swap);
            }
            if (g_swap) rt_log("GE: window shown with the %s model", sd.SwapEffect == DXGI_SWAP_EFFECT_DISCARD ? "blit" : "flip");
            IDXGIFactory_MakeWindowAssociation(fa, hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        }
        GD_RELEASE(fa); GD_RELEASE(ad); GD_RELEASE(dd);
        if (!g_swap) { rt_log("GE: no Direct3D swap chain; showing frames the older way"); return 0; }
        g_swap_w = cw; g_swap_h = ch;
    }
    if (cw != g_swap_w || ch != g_swap_h) {
        GD_RELEASE(g_back_rtv);
        ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 0, NULL, NULL);
        IDXGISwapChain_ResizeBuffers(g_swap, 0, (UINT)cw, (UINT)ch, DXGI_FORMAT_UNKNOWN, 0);
        g_swap_w = cw; g_swap_h = ch;
    }
    if (!g_back_rtv) {
        ID3D11Texture2D *bb = NULL;
        IDXGISwapChain_GetBuffer(g_swap, 0, &IID_ID3D11Texture2D, (void **)&bb);
        if (!bb) return 0;
        ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)bb, NULL, &g_back_rtv);
        GD_RELEASE(bb);
    }
    /* keep the PSP's shape (or 16:9), black bars around */
    int dw = cw, dh = ch;
    double aspect = widescreen ? 16.0 / 9.0 : 480.0 / 272.0;
    if ((double)cw / ch > aspect) dw = (int)(ch * aspect); else dh = (int)(cw / aspect);
    int s = t->s;
    float vis_w = (float)((t->w >= 480 ? 480 : t->w) * s), vis_h = (float)((t->h >= 272 ? 272 : t->h) * s);
    float cbuf[12] = {-(float)dw / cw, (float)dh / ch, 2.0f * dw / cw, 2.0f * dh / ch, vis_w / g->W, vis_h / g->H, 0, 0,
                      1.0f / g->W, 1.0f / g->H, vis_h / dh > 1 ? vis_h / dh : 1, g_set.edges && !g_taa ? 1.0f : 0.0f};
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_cb_blit, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, cbuf, sizeof cbuf);
        ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_cb_blit, 0);
    }
    float black[4] = {0, 0, 0, 1};
    ID3D11DeviceContext_ClearRenderTargetView(g_ctx, g_back_rtv, black);
    D3D11_VIEWPORT vp = {0, 0, (float)cw, (float)ch, 0, 1};
    D3D11_RECT sc = {0, 0, cw, ch};
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &g_back_rtv, NULL);
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, NULL, 0);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs_blit, NULL, 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, g_ps_blit, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &g->color_srv);
    ID3D11DeviceContext_PSSetSamplers(g_ctx, 0, 1, &g_samp[1 | 6]);
    ID3D11DeviceContext_Draw(g_ctx, 4, 0);
    gd_fps(ch);
    ID3D11ShaderResourceView *none = NULL;
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &none);
    ID3D11DeviceContext_Flush(g_ctx);
    { u64 t0 = gd_now_us(); HRESULT shown = IDXGISwapChain_Present(g_swap, 0, 0); g_gd_present_us += gd_now_us() - t0; static int told; if (FAILED(shown) && !told++) rt_log("GE: the picture could not be shown (%08lX, the card says %08lX)", (unsigned long)shown, (unsigned long)ID3D11Device_GetDeviceRemovedReason(g_dev)); }
    /* flip model: the back buffer's view must be bound again each frame (kept, D3D11 rotates it) */
    gd_stats_tick();
    return 1;
}

#include "ge_vk.inc"
#include "ge_small.inc"
