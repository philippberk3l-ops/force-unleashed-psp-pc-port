/* ge_fsr.inc: upscaling with AMD's FSR 3 (included into ge_d3d.inc; only with a graphics card and upscale=fsr3).

   The 3D is drawn into a smaller picture, a fraction of a pixel aside each time as with TAA (ge_taa.inc: the
   motion of every pixel comes from there). When the 3D is done, AMD's upscaler makes the full picture out of it
   and the ones before it, and what is flat (the HUD) is drawn on that in full resolution. FSR 3 does the smooth
   edges too, so the edges setting has nothing to do then.

   AMD's code is in native_fsr3.dll and its shaders in native_fsr3_dx.bin; build.py makes both on your PC from
   AMD's source (tools/make_fsr3.py). Without them the game plays with TAA instead.
   All of this follows Wastelander121's FSR 3 in the TFU2 Wii port; tools/fsr3.cpp and the answers to it below
   (f_tex to f_run) are theirs, made to fit here. */

/* ---- the same declarations are in tools/fsr3.cpp: change FSR3_VERSION in both when one changes */
#define FSR3_VERSION 1
enum { FT_RGBA32F, FT_RGBA16F, FT_RG32F, FT_RG16F, FT_R32F, FT_R16F, FT_R8, FT_RGBA8, FT_R32U, FT_R16SN, FT_LOCKS, FT_MIPS };
typedef struct { int kind, slot; char name[56]; } Fsr3Slot;                 /* kind: 0 read, 1 written, 2 numbers */
typedef struct {
    int version;
    void *(*tex)(int fmt, int w, int h, int mips, const void *init, int bytes);
    int (*program)(const char *name, const void *code, int size, const Fsr3Slot *slots, int n);    /* -1: no */
    void (*clear)(void *tex, const float *v);
    void (*run)(int program, void *const *tex, const int *mip, const void *const *data, const int *bytes, int x, int y);
} Fsr3Host;
typedef struct {
    void *color, *depth, *move, *react, *out;
    float jx, jy, ms, znear, zfar, fov, sharp;
    int reset;
} Fsr3Frame;

typedef struct { ID3D11Texture2D *t; ID3D11ShaderResourceView *v; ID3D11UnorderedAccessView *u[16]; ID3D11RenderTargetView *r; int whole, mips; } FTex;   /* whole: written as whole numbers */
typedef struct { ID3D11ComputeShader *p; int n, info; Fsr3Slot s[32]; } FProg;   /* info: which slot is AMD's rw_frame_info, or -1 */
static FProg fprog[16]; static int nfprog;
static FTex *f_move, *f_react, *f_depth, *f_out, *f_info, f_color;
static ID3D11Buffer *f_cb[2], *f_num;
static ID3D11SamplerState *f_near, *f_lin;
static ID3D11PixelShader *g_ps_fin, *g_ps_fdn, *g_ps_fup, *g_ps_fst;
static struct { int rw, rh, ow, oh; int (*frame)(const Fsr3Frame *f); void (*jitter)(unsigned turn, float *x, float *y); } fsr;
static GdTarget *g_small;                          /* while small: the full picture; else the small one, waiting */
static int g_fsr_dead;                             /* it failed in the middle of the game: everything is drawn in full size from then on */
static int g_small_on;                             /* the scene's target is the small one now */
static u64 g_fsr_plain;                            /* times something flat came between the 3D: enlarged the plain way */

static const char *g_fsr_hlsl =
"cbuffer F : register(b1) { float4 a; float4 b; };\n"
"SamplerState L : register(s0); Texture2D A : register(t0); Texture2D<float> Z : register(t1); Texture2D<float2> V : register(t2); Texture2D B : register(t3);\n"
/* what FSR 3 wants to know: the motion in pixels, the depth as a plain camera has it (near 0, far 1) */
"struct I { float2 v : SV_Target0; float z : SV_Target1; float r : SV_Target2; };\n"
"I ps_fin(float4 p : SV_Position) { I o; int3 q = int3((int2)p.xy, 0); o.v = V.Load(q) * a.xy; o.r = 0;\n"
"  float n = (Z.Load(q) * 65535 - b.x) / b.y - b.z, w = n * b.w > 0 ? b.w / n : a.w; w = clamp(w, a.z, a.w);\n"
"  o.z = saturate(a.w / (a.w - a.z) * (1 - a.z / w)); return o; }\n"
"struct D { float4 c : SV_Target; float z : SV_Depth; };\n"
/* a: the size of what is written and of what is read */
"D ps_fdn(float4 p : SV_Position) { D o; float2 u = p.xy / a.xy; int3 s = int3((int2)(u * a.zw), 0); o.c = float4(A.SampleLevel(L, u, 0).rgb, A.Load(s).a); o.z = Z.Load(s); return o; }\n"
"D ps_fup(float4 p : SV_Position) { D o; float2 u = p.xy / a.xy; int3 s = int3((int2)(u * a.zw), 0); o.c = float4(A.SampleLevel(L, u, 0).rgb, B.Load(s).a); o.z = Z.Load(s); return o; }\n"
"void ps_fst(float4 p : SV_Position) { if (!((int)round(A.Load(int3((int2)p.xy, 0)).a * 255) & (int)a.x)) discard; }\n";

static void *f_tex(int fmt, int w, int h, int mips, const void *init, int bytes)
{
    /* what is read back while it is written has to be a plain 32 bit number here: the locks a float, the small brightness
       pictures' two halves one number (make_fsr3.py changes the programs to match) */
    static const DXGI_FORMAT tf[12] = {DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16_FLOAT,
        DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R16_SNORM, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16_TYPELESS};
    FTex *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    D3D11_TEXTURE2D_DESC d;
    memset(&d, 0, sizeof d);
    d.Width = (UINT)w; d.Height = (UINT)h; d.MipLevels = (UINT)mips; d.ArraySize = 1; d.Format = tf[fmt]; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (fmt == FT_R16SN ? 0 : D3D11_BIND_UNORDERED_ACCESS) | (fmt == FT_RG16F || fmt == FT_R8 || fmt == FT_R32F ? D3D11_BIND_RENDER_TARGET : 0);
    const D3D11_SUBRESOURCE_DATA s = {init, (UINT)bytes, 0};
    if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, init ? &s : NULL, &t->t))) { free(t); return NULL; }
    t->whole = fmt == FT_R32U || fmt == FT_MIPS; t->mips = mips;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd;
    memset(&sd, 0, sizeof sd);
    sd.Format = fmt == FT_MIPS ? DXGI_FORMAT_R16G16_FLOAT : tf[fmt]; sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = (UINT)mips;
    int ok = !FAILED(ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)t->t, &sd, &t->v));
    for (int i = 0; ok && i < mips && i < 16 && (d.BindFlags & D3D11_BIND_UNORDERED_ACCESS); i++) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud;
        memset(&ud, 0, sizeof ud);
        ud.Format = fmt == FT_MIPS ? DXGI_FORMAT_R32_UINT : tf[fmt]; ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D; ud.Texture2D.MipSlice = (UINT)i;
        ok = !FAILED(ID3D11Device_CreateUnorderedAccessView(g_dev, (ID3D11Resource *)t->t, &ud, &t->u[i]));
    }
    if (ok && (d.BindFlags & D3D11_BIND_RENDER_TARGET)) ok = !FAILED(ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)t->t, NULL, &t->r));
    return ok ? t : NULL;
}
static int f_program(const char *name, const void *code, int size, const Fsr3Slot *sl, int n)
{
    (void)name;
    FProg *p = &fprog[nfprog];
    if (nfprog == 16 || FAILED(ID3D11Device_CreateComputeShader(g_dev, code, (SIZE_T)size, NULL, &p->p))) return -1;
    p->n = n; p->info = -1; memcpy(p->s, sl, (size_t)n * sizeof *sl);
    for (int i = 0; i < n; i++) if (!strcmp(sl[i].name, "rw_frame_info")) p->info = i;
    return nfprog++;
}
static void f_clear(void *tex, const float *v)
{
    FTex *t = tex;
    UINT whole[4];
    memcpy(whole, v, 16);                                 /* (the same bits: what AMD's own code for Direct3D 12 does) */
    for (int i = 0; i < t->mips && i < 16; i++) {
        if (t->whole) ID3D11DeviceContext_ClearUnorderedAccessViewUint(g_ctx, t->u[i], whole);
        else ID3D11DeviceContext_ClearUnorderedAccessViewFloat(g_ctx, t->u[i], v);
    }
}
static void f_fill(ID3D11Buffer *b, const void *data, size_t n)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, data, n);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)b, 0);
}
static void f_run(int program, void *const *tex, const int *mip, const void *const *data, const int *bytes, int x, int y)
{
    const FProg *p = &fprog[program];
    ID3D11ShaderResourceView *v[16] = {NULL}, *nov[16] = {NULL};
    ID3D11UnorderedAccessView *u[16] = {NULL}, *nou[16] = {NULL};
    int nu = 0, ncb = 0;
    if (p->info >= 0 && tex[p->info]) {                   /* (AMD's program reads the last picture's brightness from what it writes: here from a copy) */
        ID3D11DeviceContext_CopyResource(g_ctx, (ID3D11Resource *)f_info->t, (ID3D11Resource *)((FTex *)tex[p->info])->t);
        v[9] = f_info->v;
    }
    for (int i = 0; i < p->n; i++) {
        const FTex *t = tex[i];
        const int at = p->s[i].slot & 15;
        if (p->s[i].kind == 0) v[at] = t ? t->v : NULL;
        else if (p->s[i].kind == 1) { u[at] = t && mip[i] < t->mips ? t->u[mip[i]] : NULL; if (at >= nu) nu = at + 1; }
        else if (data[i] && ncb < 2) {
            static unsigned char all[512];
            memset(all, 0, sizeof all); memcpy(all, data[i], bytes[i] > 512 ? 512 : (size_t)bytes[i]);
            f_fill(f_cb[ncb], all, sizeof all);
            ID3D11DeviceContext_CSSetConstantBuffers(g_ctx, (UINT)at, 1, &f_cb[ncb]); ncb++;
        }
    }
    ID3D11SamplerState *sm[2] = {f_near, f_lin};
    ID3D11DeviceContext_CSSetShader(g_ctx, p->p, NULL, 0);
    ID3D11DeviceContext_CSSetSamplers(g_ctx, 0, 2, sm);
    if (nu) ID3D11DeviceContext_CSSetUnorderedAccessViews(g_ctx, 0, (UINT)nu, u, NULL);
    ID3D11DeviceContext_CSSetShaderResources(g_ctx, 0, 16, v);
    ID3D11DeviceContext_Dispatch(g_ctx, (UINT)x, (UINT)y, 1);
    ID3D11DeviceContext_CSSetShaderResources(g_ctx, 0, 16, nov);
    if (nu) ID3D11DeviceContext_CSSetUnorderedAccessViews(g_ctx, 0, (UINT)nu, nou, NULL);
}

static ID3D11PixelShader *f_ps(const char *entry)
{
    ID3DBlob *b = NULL, *err = NULL;
    ID3D11PixelShader *p = NULL;
    if (FAILED(D3DCompile(g_fsr_hlsl, strlen(g_fsr_hlsl), "fsr", NULL, NULL, entry, "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &err))) {
        rt_log("GE: FSR 3 shader %s did not compile: %s", entry, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?");
        return NULL;
    }
    ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &p);
    ID3D10Blob_Release(b);
    return p;
}
static int fsr_open(char *why, size_t n)                 /* 1: ready */
{
    static const Fsr3Host host = {FSR3_VERSION, f_tex, f_program, f_clear, f_run};
    static const float by[4] = {1.f, 1.5f, 1.7f, 2.f};
    extern char g_exe_dir[];
    char p[MAX_PATH + 32];
    if (ID3D11Device_GetFeatureLevel(g_dev) < D3D_FEATURE_LEVEL_11_1) { snprintf(why, n, "this card or its driver lacks Direct3D 11.1"); return 0; }
    snprintf(p, sizeof p, "%s\\native_fsr3.dll", g_exe_dir);
    HMODULE m = LoadLibraryA(p);
    if (!m) { snprintf(why, n, "native_fsr3.dll is not there; the launcher makes it"); return 0; }
    int (*open)(const Fsr3Host *, const char *, int, int, int, int, char *, int) = (int (*)(const Fsr3Host *, const char *, int, int, int, int, char *, int))(void *)GetProcAddress(m, "fsr3_open");
    fsr.frame = (int (*)(const Fsr3Frame *))(void *)GetProcAddress(m, "fsr3_frame");
    fsr.jitter = (void (*)(unsigned, float *, float *))(void *)GetProcAddress(m, "fsr3_jitter");
    if (!open || !fsr.frame || !fsr.jitter) { snprintf(why, n, "native_fsr3.dll is damaged"); return 0; }
    int k = (int)lrintf(16.f * (float)g_set.scale / by[g_set.quality & 3]);      /* sixteenths of the PSP's size: whole pixels both ways */
    if (k < 8) k = 8;
    fsr.rw = 480 * k / 16; fsr.rh = 272 * k / 16; fsr.ow = 480 * g_set.scale; fsr.oh = 272 * g_set.scale;
    D3D11_SAMPLER_DESC s = {0};
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; s.MaxLOD = D3D11_FLOAT32_MAX;
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; ID3D11Device_CreateSamplerState(g_dev, &s, &f_near);
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; ID3D11Device_CreateSamplerState(g_dev, &s, &f_lin);
    D3D11_BUFFER_DESC bd = {512, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &f_cb[0]); ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &f_cb[1]);
    bd.ByteWidth = 32;
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &f_num);
    snprintf(p, sizeof p, "%s\\native_fsr3_dx.bin", g_exe_dir);
    if (!open(&host, p, fsr.rw, fsr.rh, fsr.ow, fsr.oh, why, (int)n)) return 0;
    snprintf(why, n, "a part of it could not be set up");
    if (!f_near || !f_lin || !f_cb[0] || !f_cb[1] || !f_num ||
        !(g_ps_fin = f_ps("ps_fin")) || !(g_ps_fdn = f_ps("ps_fdn")) || !(g_ps_fup = f_ps("ps_fup")) || !(g_ps_fst = f_ps("ps_fst")) ||
        !(f_move = f_tex(FT_RG16F, fsr.rw, fsr.rh, 1, NULL, 0)) || !(f_react = f_tex(FT_R8, fsr.rw, fsr.rh, 1, NULL, 0)) || !(f_depth = f_tex(FT_R32F, fsr.rw, fsr.rh, 1, NULL, 0)) ||
        !(f_out = f_tex(FT_RGBA8, fsr.ow, fsr.oh, 1, NULL, 0)) || !(f_info = f_tex(FT_RGBA32F, 1, 1, 1, NULL, 0))) return 0;
    return 1;
}
static void fsr_start(void)
{
    static const char *const name[4] = {"native", "quality", "balanced", "performance"};
    char why[200] = "";
    if (!g_card && (g_set.upscale || g_set.edges == 2)) rt_log("GE: the processor draws: neither FSR 3 nor TAA");
    if (!g_card || !g_set.upscale) return;
    g_fsr = fsr_open(why, sizeof why);
    if (g_fsr) {
        g_small = gd_target_new(fsr.rw, fsr.rh);
        if (!g_small->rtv || !g_small->color_srv || !g_small->dsv || !g_small->depth_srv) { g_fsr = 0; snprintf(why, sizeof why, "no room for its small picture"); }
    }
    if (g_fsr) {
        fsr.jitter(0, &g_jx, &g_jy);
        rt_log("GE: FSR 3 %s: the 3D is drawn at %d x %d and made into %d x %d", name[g_set.quality & 3], fsr.rw, fsr.rh, fsr.ow, fsr.oh);
    } else { rt_log("GE: no FSR 3 (%s): TAA instead", why); g_set.edges = 2; }
}

/* a full-size drawing with one of the programs above */
static void f_quad(ID3D11PixelShader *ps, ID3D11RenderTargetView **to, int nto, ID3D11DepthStencilView *z, ID3D11ShaderResourceView **in, const float *num, int w, int h)
{
    ID3D11ShaderResourceView *none[4] = {NULL};
    ID3D11RenderTargetView *no[3] = {NULL, NULL, NULL};
    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    D3D11_RECT sc = {0, 0, w, h};
    D3D11_DEPTH_STENCIL_DESC dd;
    memset(&dd, 0, sizeof dd);
    dd.DepthEnable = z != NULL; dd.DepthWriteMask = z ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO; dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dd.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
    dd.BackFace = dd.FrontFace;
    taa_consts(0, w, h);                             /* (vs_blit: the whole picture) */
    f_fill(f_num, num, 32);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 4, none);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, (UINT)nto, to, z);
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, gd_depth(&dd), 0);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs_blit, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 1, 1, &f_num);
    ID3D11DeviceContext_PSSetSamplers(g_ctx, 0, 1, &f_lin);
    ID3D11DeviceContext_PSSetShader(g_ctx, ps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 4, in);
    ID3D11DeviceContext_Draw(g_ctx, 4, 0);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 4, none);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 3, no, NULL);
}
static void fsr_swap(GdTarget *g)                    /* the target keeps its place, its pictures change */
{
    GdTarget t = *g; *g = *g_small; *g_small = t;
    g_small_on ^= 1; g->st_stale = 1; gd_all_dirty(g);
}
/* The first 3D of a picture: go on in the small one. */
static void fsr_scene_begin(GdTarget *g)
{
    if (g_fsr_dead || g->W != fsr.ow || g->H != fsr.oh) return;
    ID3D11ShaderResourceView *in[4] = {g->color_srv, g->depth_srv, NULL, NULL};
    float num[8] = {(float)fsr.rw, (float)fsr.rh, (float)g->W, (float)g->H};
    f_quad(g_ps_fdn, &g_small->rtv, 1, g_small->dsv, in, num, fsr.rw, fsr.rh);
    fsr_swap(g);
    g_scene = g;
}
/* Back to the full picture: out is what goes into it. The PSP's stencil (alpha) and the depth come along. */
static void fsr_back(GdTarget *g, ID3D11ShaderResourceView *out)
{
    fsr_swap(g);
    ID3D11ShaderResourceView *in[4] = {out ? out : g_small->color_srv, g_small->depth_srv, NULL, g_small->color_srv};
    float num[8] = {(float)g->W, (float)g->H, (float)fsr.rw, (float)fsr.rh};
    f_quad(g_ps_fup, &g->rtv, 1, g->dsv, in, num, g->W, g->H);
}
/* Somebody needs the full picture before the 3D is over (something flat in between, the game reads it back). */
static void fsr_leave(GdTarget *g)
{
    if (!g_small_on || g != g_scene) return;
    fsr_back(g, NULL);
    g_fsr_plain++;
}
static void fsr_still(unsigned turn, float *x, float *y) { (void)turn; *x = *y = 0; }
static void fsr_resolve(GdTarget *g)
{
    static u64 was;
    if (!g_small_on) { g_hist_ok = 0; return; }
    ID3D11ShaderResourceView *in[4] = {NULL, g->depth_srv, g_vel_v, NULL};
    ID3D11RenderTargetView *to[3] = {f_move->r, f_depth->r, f_react->r};
    float zn = g_cam.znear, zf = g_cam.zfar, num[8] = {(float)fsr.rw, (float)fsr.rh, zn, zf, g_cam.c, g_cam.s, g_cam.a, g_cam.b};
    f_quad(g_ps_fin, to, 3, NULL, in, num, fsr.rw, fsr.rh);
    u64 now = gd_now_us();
    float ms = was ? (float)(now - was) / 1000.f : 33.3f;
    was = now;
    f_color.v = g->color_srv; f_color.mips = 1;
    Fsr3Frame f = {&f_color, f_depth, f_move, f_react, f_out, g_jx, g_jy, ms < 1 ? 1 : ms > 100 ? 100 : ms, zn, zf, g_cam.fov, 0.3f, !g_hist_ok};
    if (!fsr.frame(&f)) {
        rt_log("GE: FSR 3 could not make a picture: full size without it from now on");
        g_fsr_dead = 1; fsr.jitter = fsr_still; fsr_leave(g); return;
    }
    fsr_back(g, f_out->v);
    g_hist_ok = 1; g_taa_pics++;
}
/* The picture changed its size: the graphics card's own stencil was left behind. Its values are in the alpha too;
   they are put back when something really asks for them. */
static void fsr_stencil(GdTarget *g)
{
    g->st_stale = 0;
    ID3D11DeviceContext_ClearDepthStencilView(g_ctx, g->dsv, D3D11_CLEAR_STENCIL, 0, 0);
    ID3D11ShaderResourceView *in[4] = {g->color_srv, NULL, NULL, NULL}, *none[4] = {NULL};
    D3D11_VIEWPORT vp = {0, 0, (float)g->W, (float)g->H, 0, 1};
    D3D11_RECT sc = {0, 0, g->W, g->H};
    D3D11_DEPTH_STENCIL_DESC dd;
    memset(&dd, 0, sizeof dd);
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS; dd.StencilEnable = TRUE; dd.StencilReadMask = 0xFF;
    dd.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
    dd.BackFace = dd.FrontFace;
    taa_consts(0, g->W, g->H);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 4, none);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 0, NULL, g->dsv);
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs_blit, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_PSSetShader(g_ctx, g_ps_fst, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 4, in);
    for (int bit = 0; bit < 8; bit++) {
        float num[8] = {(float)(1 << bit)};
        dd.StencilWriteMask = (UINT8)(1 << bit);
        f_fill(f_num, num, 32);
        ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 1, 1, &f_num);
        ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, gd_depth(&dd), 0xFF);
        ID3D11DeviceContext_Draw(g_ctx, 4, 0);
    }
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 4, none);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 0, NULL, NULL);
}

/* "<game>.exe --fsr3-shaders <folder>": Windows' own compiler makes AMD's programs (*.hlsl to *.out; make_fsr3.py asks for it). */
int ge_fsr_shaders(const char *folder)
{
    WIN32_FIND_DATAA fd;
    char at[1200];
    int all = 0;
    snprintf(at, sizeof at, "%s\\*.hlsl", folder);
    HANDLE h = FindFirstFileA(at, &fd);
    if (h == INVALID_HANDLE_VALUE) { printf("nothing to compile in %s\n", folder); return 0; }
    do {
        snprintf(at, sizeof at, "%s\\%s", folder, fd.cFileName);
        FILE *f = fopen(at, "rb");
        char *text = f ? malloc((size_t)fd.nFileSizeLow + 1) : NULL;
        const size_t n = text ? fread(text, 1, fd.nFileSizeLow, f) : 0;
        if (f) fclose(f);
        ID3DBlob *b = NULL, *e = NULL;
        const HRESULT r = text ? D3DCompile(text, n, NULL, NULL, NULL, "CS", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e) : E_FAIL;
        free(text);
        if (FAILED(r)) {
            const char *m = e ? ID3D10Blob_GetBufferPointer(e) : "?", *q = strstr(m, "error");
            printf("%s: %.900s\n", fd.cFileName, q ? q : m);
            FindClose(h);
            return 0;
        }
        snprintf(at + strlen(at) - 5, 8, ".out");
        f = fopen(at, "wb");
        const int ok = f && fwrite(ID3D10Blob_GetBufferPointer(b), 1, ID3D10Blob_GetBufferSize(b), f) == ID3D10Blob_GetBufferSize(b);
        if (f) fclose(f);
        ID3D10Blob_Release(b);
        if (!ok) { printf("%s could not be written\n", at); FindClose(h); return 0; }
        all++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return all > 0;
}

/* For the log: what draws, and how. */
void ge_mode(char *to, size_t n)
{
    static const char *const name[4] = {"native", "quality", "balanced", "performance"};
    if (g_fsr && !g_fsr_dead) snprintf(to, n, "%s, FSR 3 %s, %d x %d to %d x %d", g_card_name, name[g_set.quality & 3], fsr.rw, fsr.rh, fsr.ow, fsr.oh);
    else snprintf(to, n, "%s, %s, %d x %d", g_card_name, g_fsr ? "FSR 3 failed" : g_taa ? "TAA" : g_set.edges ? "smoothed edges" : "plain edges", 480 * g_set.scale, 272 * g_set.scale);
}
