/* ge_taa.inc: TAA, very smooth edges (included into ge_d3d.inc; only with a graphics card and edges=2).

   Every picture is drawn a fraction of a pixel aside, a little differently each time, and added to the ones
   before it, so every edge is looked at in many places. For that each pixel has to know where it was in the
   last picture: the processor works out all points here, so their last places are simply kept (ge.c, taa_match),
   and a second drawing of the solid things writes the way they moved into a picture of its own.
   What is flat (the HUD, menus) comes after the 3D and is left alone: the pictures are added up right before it.
   The idea follows Wastelander121's TAA in the TFU2 Wii port. */
static ID3D11VertexShader *g_vs_mv;
static ID3D11PixelShader *g_ps_mv, *g_ps_taa;
static ID3D11InputLayout *g_il_mv;
static ID3D11Buffer *g_mb;                         /* each point's last place, beside g_vb */
static ID3D11Texture2D *g_hist[2]; static ID3D11RenderTargetView *g_hist_r[2]; static ID3D11ShaderResourceView *g_hist_v[2];
static ID3D11Texture2D *g_vel; static ID3D11RenderTargetView *g_vel_r; static ID3D11ShaderResourceView *g_vel_v;
static int g_hist_w, g_hist_h, g_hist_i, g_hist_ok, g_vel_clear;
static float g_gm[GD_BATCH][4];                    /* the waiting batch's last places: x, y, w */
static GdTarget *g_scene; static int g_scene_tris, g_scene_done; static u32 g_taa_turn;
static float g_jx, g_jy;                           /* this picture's way aside, in pixels */
static u64 g_taa_pics, g_taa_after;
static struct { float a, b, s, c, znear, zfar, fov; } g_cam = {0, 1, 1, 0, 1, 1000, 1};   /* the scene's camera: depth to distance (ge.c, taa_camera) */
static void fsr_start(void); static void fsr_resolve(GdTarget *g);

static const char *g_taa_hlsl =
"cbuffer B : register(b0) { float4 rect; float4 uvr; float4 px; };\n"
"Texture2D cur : register(t0); Texture2D vel : register(t1); Texture2D old : register(t2); SamplerState sm : register(s0);\n"
"struct MO { float4 p : SV_Position; float3 l : TEXCOORD0; };\n"
"MO vs_mv(float4 p : POSITION, float4 l : LAST) { MO o; o.p = p; o.l = l.xyz; return o; }\n"
"float2 ps_mv(MO i) : SV_Target { if (i.l.z <= 0) return 0; float2 n = i.l.xy / i.l.z;\n"
"  return float2(n.x * 0.5 + 0.5, 0.5 - n.y * 0.5) - (i.p.xy - uvr.zw) * px.xy; }\n"
"float3 yc(float3 c) { return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25))); }\n"
"float3 cy(float3 c) { return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }\n"
"float3 last(float2 t) {\n"                         /* a sharp look at the last picture (Catmull-Rom, 5 reads): plain ones blur more with every turn */
"  float2 s = t / px.xy, b = floor(s - 0.5) + 0.5, f = s - b;\n"
"  float2 w0 = f * (-0.5 + f * (1 - 0.5 * f)), w1 = 1 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f), w = w1 + w2;\n"
"  float2 a = (b - 1) * px.xy, m = (b + w2 / w) * px.xy, z = (b + 2) * px.xy;\n"
"  float4 r = float4(old.SampleLevel(sm, float2(m.x, a.y), 0).rgb, 1) * w.x * w0.y + float4(old.SampleLevel(sm, float2(a.x, m.y), 0).rgb, 1) * w0.x * w.y\n"
"    + float4(old.SampleLevel(sm, m, 0).rgb, 1) * w.x * w.y + float4(old.SampleLevel(sm, float2(z.x, m.y), 0).rgb, 1) * w3.x * w.y\n"
"    + float4(old.SampleLevel(sm, float2(m.x, z.y), 0).rgb, 1) * w.x * w3.y;\n"
"  return max(r.rgb / r.a, 0); }\n"
"float4 ps_taa(float4 p : SV_Position, float2 t : TEXCOORD0) : SV_Target {\n"
"  int2 q = (int2)p.xy; float3 c = cur.Load(int3(q, 0)).rgb;\n"
"  if (px.z > 0) return float4(c, 1);\n"
"  float2 v = 0; float3 s = 0, s2 = 0, y = yc(c);\n"
"  for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {\n"
"    float3 n = yc(cur.Load(int3(q + int2(i, j), 0)).rgb); s += n; s2 += n * n;\n"
"    float2 u = vel.Load(int3(q + int2(i, j), 0)).xy; if (dot(u, u) > dot(v, v)) v = u; }\n"
"  float2 h = t + v; if (any(h < 0) || any(h > 1)) return float4(c, 1);\n"
"  s /= 9; float3 d = sqrt(max(s2 / 9 - s * s, 0)) * 1.25 + 0.004, o = yc(last(h)), e = o - s;\n"
"  float3 k = abs(e) / d; float m = max(k.x, max(k.y, k.z)); if (m > 1) o = s + e / m;\n"      /* what was there before may not leave trails */
"  float a = lerp(0.1, 0.25, saturate(length(v / px.xy) / 20)), wc = a / (1 + y.x), wo = (1 - a) / (1 + o.x);\n"
"  return float4(saturate(cy((y * wc + o * wo) / (wc + wo))), 1); }\n";

static void *taa_shader(const char *entry, const char *model)
{
    ID3DBlob *b = NULL, *err = NULL;
    if (FAILED(D3DCompile(g_taa_hlsl, strlen(g_taa_hlsl), "taa", NULL, NULL, entry, model, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &err))) {
        rt_log("GE: TAA shader %s did not compile: %s", entry, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?");
        return NULL;
    }
    return b;
}
static void taa_start(void)
{
    fsr_start();
    if (!g_card || (!g_fsr && g_set.edges != 2)) return;
    ID3DBlob *v = taa_shader("vs_mv", "vs_4_0"), *p = taa_shader("ps_mv", "ps_4_0"), *t = taa_shader("ps_taa", "ps_4_0");
    if (!v || !p || !t) return;
    ID3D11Device_CreateVertexShader(g_dev, ID3D10Blob_GetBufferPointer(v), ID3D10Blob_GetBufferSize(v), NULL, &g_vs_mv);
    ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(p), ID3D10Blob_GetBufferSize(p), NULL, &g_ps_mv);
    ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(t), ID3D10Blob_GetBufferSize(t), NULL, &g_ps_taa);
    D3D11_INPUT_ELEMENT_DESC el[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                     {"LAST", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    ID3D11Device_CreateInputLayout(g_dev, el, 2, ID3D10Blob_GetBufferPointer(v), ID3D10Blob_GetBufferSize(v), &g_il_mv);
    D3D11_BUFFER_DESC bd = {GD_VB_BYTES / sizeof(GdVert) * 16, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &g_mb);
    g_taa = g_vs_mv && g_ps_mv && g_ps_taa && g_il_mv && g_mb;
    if (g_fsr && !g_taa) { g_fsr = 0; rt_log("GE: no FSR 3 either"); }
    if (!g_fsr) rt_log("GE: TAA %s", g_taa ? "on" : "could not be started");
}
static int taa_pictures(GdTarget *g)                /* the pictures it needs, as big as the game's */
{
    if (g_vel && g_hist_w == g->W && g_hist_h == g->H) return 1;
    for (int i = 0; i < 2; i++) { GD_RELEASE(g_hist_v[i]); GD_RELEASE(g_hist_r[i]); GD_RELEASE(g_hist[i]); }
    GD_RELEASE(g_vel_v); GD_RELEASE(g_vel_r); GD_RELEASE(g_vel);
    D3D11_TEXTURE2D_DESC d = {(UINT)g->W, (UINT)g->H, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    for (int i = g_fsr ? 2 : 0; i < 3; i++) {       /* (FSR 3 keeps its own older pictures) */
        ID3D11Texture2D **t = i < 2 ? &g_hist[i] : &g_vel;
        if (i == 2) d.Format = DXGI_FORMAT_R16G16_FLOAT;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, t))) { g_taa = 0; rt_log("GE: no room for TAA"); return 0; }
        ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)*t, NULL, i < 2 ? &g_hist_r[i] : &g_vel_r);
        ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)*t, NULL, i < 2 ? &g_hist_v[i] : &g_vel_v);
    }
    g_hist_w = g->W; g_hist_h = g->H; g_hist_ok = 0; g_vel_clear = 1;
    return 1;
}
static void taa_consts(float reset, int W, int H)
{
    float c[12] = {-1, 1, 2, 2, 1, 1, g_jx, g_jy, 1.0f / W, 1.0f / H, reset, 0};
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_cb_blit, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, c, sizeof c);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_cb_blit, 0);
}
/* A target goes away. */
static void taa_gone(GdTarget *g) { fsr_leave(g); if (g == g_scene) { g_scene = NULL; g_scene_tris = 0; } }
/* Is this drawing part of the 3D scene that is being smoothed? */
static int taa_scene(const Raster *Q) { return g_taa && !g_scene_done && Q->t->gd && Q->t->w >= 480 && Q->t->h >= 272 && (!g_scene || g_scene == Q->t->gd); }

/* Right after a solid 3D batch: the same triangles once more, where they are the ones in front. */
static void taa_motion(const Raster *Q, GdTarget *g, UINT first, UINT n)
{
    if (!g_gb_moves || !taa_scene(Q)) return;
    g_scene = g; g_scene_tris += (int)n / 3;
    if (Q->clear || !Q->ztest_on || !Q->zwrite || !taa_pictures(g)) return;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_mb, 0, first ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy((u8 *)m.pData + (size_t)first * 16, g_gm, (size_t)n * 16);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_mb, 0);
    ID3D11RenderTargetView *none = NULL;
    if (g_vel_clear) { float z[4] = {0}; ID3D11DeviceContext_ClearRenderTargetView(g_ctx, g_vel_r, z); g_vel_clear = 0; }
    D3D11_DEPTH_STENCIL_DESC dd;
    memset(&dd, 0, sizeof dd);
    dd.DepthEnable = TRUE; dd.DepthFunc = D3D11_COMPARISON_EQUAL;
    dd.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
    dd.BackFace = dd.FrontFace;
    ID3D11Buffer *vb[2] = {g_vb, g_mb}; UINT st[2] = {sizeof(GdVert), 16}, off[2] = {0, 0};
    taa_consts(0, g->W, g->H);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &g_vel_r, g->dsv);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, gd_depth(&dd), 0);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, g_il_mv);
    ID3D11DeviceContext_IASetVertexBuffers(g_ctx, 0, 2, vb, st, off);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs_mv, NULL, 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, g_ps_mv, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_Draw(g_ctx, n, first);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &none, NULL);
}
/* The 3D is finished: add this picture to the ones before it and put the result in its place. */
static void taa_resolve(void)
{
    GdTarget *g = g_scene;
    if (!g || g_scene_done) return;
    g_scene_done = 1;
    if (!taa_pictures(g)) return;
    if (g_vel_clear) { float z[4] = {0}; ID3D11DeviceContext_ClearRenderTargetView(g_ctx, g_vel_r, z); g_vel_clear = 0; }
    if (g_fsr) { fsr_resolve(g); return; }
    int to = g_hist_i ^ 1;
    ID3D11ShaderResourceView *none[3] = {NULL, NULL, NULL}, *in[3] = {g->color_srv, g_vel_v, g_hist_v[g_hist_i]};
    D3D11_VIEWPORT vp = {0, 0, (float)g->W, (float)g->H, 0, 1};
    D3D11_RECT sc = {0, 0, g->W, g->H};
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 3, none);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &g_hist_r[to], NULL);
    taa_consts(g_hist_ok ? 0.0f : 1.0f, g->W, g->H);
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, NULL, 0);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs_blit, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_PSSetSamplers(g_ctx, 0, 1, &g_samp[1 | 6]);
    ID3D11DeviceContext_PSSetShader(g_ctx, g_ps_taa, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 3, in);
    ID3D11DeviceContext_Draw(g_ctx, 4, 0);
    /* back into the game's picture; its alpha stays, because that is the PSP's stencil */
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 3, none);
    D3D11_BLEND_DESC bd;
    memset(&bd, 0, sizeof bd);
    bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = 7;
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &g->rtv, NULL);
    taa_consts(1, g->W, g->H);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, gd_blend(&bd), NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &g_hist_v[to]);
    ID3D11DeviceContext_Draw(g_ctx, 4, 0);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, none);
    g_hist_i = to; g_hist_ok = 1; gd_all_dirty(g);
    g_taa_pics++;
}

#include "ge_fsr.inc"
