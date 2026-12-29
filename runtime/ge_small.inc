/* The game changes the format of its glow buffer several times a picture. Each time the PSP's video memory has to
   be right, and that needs one pixel of every block only. The card picks those out (or spreads them) itself, so a
   small picture crosses over instead of one that is scale x scale times as big.
   NATIVE_FULL_COPIES=1: the whole pictures, as before. =2: both, compared (test runs). */
static int gd_full_copies(void) { static int v = -1; if (v < 0) { const char *e = getenv("NATIVE_FULL_COPIES"); v = e ? atoi(e) : 0; } return v; }

typedef struct { int w, h; ID3D11Texture2D *t, *stage; ID3D11RenderTargetView *r; ID3D11ShaderResourceView *v; } GdSmall;
static ID3D11PixelShader *g_ps_pick, *g_ps_spread;
static ID3D11PixelShader *small_ps(const char *entry)
{
    static const char hlsl[] =
        "cbuffer B : register(b0) { float4 a, b, c; };\nTexture2D t : register(t0);\n"
        "float4 pick(float4 p : SV_Position) : SV_Target { int s = (int)c.z; return t.Load(int3(int2(p.xy) * s + s / 2, 0)); }\n"
        "float4 spread(float4 p : SV_Position) : SV_Target { return t.Load(int3(int2(p.xy) / (int)c.z, 0)); }\n";
    ID3DBlob *b = NULL, *err = NULL;
    ID3D11PixelShader *p = NULL;
    if (SUCCEEDED(D3DCompile(hlsl, sizeof hlsl - 1, "small", NULL, NULL, entry, "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &err)))
        ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &p);
    if (!p) rt_log("GE: small copies are off: %s", err ? (char *)ID3D10Blob_GetBufferPointer(err) : "no shader");
    GD_RELEASE(b); GD_RELEASE(err);
    return p;
}
static GdSmall *gd_small(int w, int h)
{
    static GdSmall k[16]; static int n, dead;
    if (dead) return NULL;
    if (!g_ps_pick) {
        g_ps_pick = small_ps("pick"); g_ps_spread = small_ps("spread");
        if (!g_ps_pick || !g_ps_spread) { dead = 1; return NULL; }
    }
    for (int i = 0; i < n; i++) if (k[i].w == w && k[i].h == h) return &k[i];
    if (n == 16) return NULL;
    GdSmall m = {.w = w, .h = h};
    D3D11_TEXTURE2D_DESC d = {(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &m.t);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &m.stage);
    if (m.t) {
        ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)m.t, NULL, &m.r);
        ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)m.t, NULL, &m.v);
    }
    if (!m.stage || !m.r || !m.v) { GD_RELEASE(m.v); GD_RELEASE(m.r); GD_RELEASE(m.stage); GD_RELEASE(m.t); return NULL; }
    k[n] = m;
    return &k[n++];
}
static int gd_small_draw(ID3D11PixelShader *ps, ID3D11ShaderResourceView *from, ID3D11RenderTargetView *to, int w, int h, int s)
{
    float c[12] = {-1, 1, 2, 2, 1, 1, 0, 0, 0, 0, (float)s, 0};
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_cb_blit, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return 0;
    memcpy(m.pData, c, sizeof c);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_cb_blit, 0);
    ID3D11ShaderResourceView *none[4] = {NULL};
    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    D3D11_RECT sc = {0, 0, w, h};
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 4, none);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &to, NULL);
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, NULL, 0);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs_blit, NULL, 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, ps, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 0, 1, &g_cb_blit);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &from);
    ID3D11DeviceContext_Draw(g_ctx, 4, 0);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 4, none);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 0, NULL, NULL);
    return 1;
}

/* The middle pixel of every s x s block, w x h of them. 0: not done, take the whole picture. */
static int gd_target_pick(GdTarget *g, int s, int w, int h, u32 *px)
{
    if (s < 2 || g_vk == 2 || gd_full_copies() == 1) return 0;
    if (g_vk == 1) return vk_target_pick(g->vk, s, w, h, px);
    fsr_leave(g);
    GdSmall *k = g->W == w * s && g->H == h * s ? gd_small(w, h) : NULL;
    if (!k || !gd_small_draw(g_ps_pick, g->color_srv, k->r, w, h, s)) return 0;
    ID3D11DeviceContext_CopyResource(g_ctx, (ID3D11Resource *)k->stage, (ID3D11Resource *)k->t);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)k->stage, 0, D3D11_MAP_READ, 0, &m))) return 0;
    for (int y = 0; y < h; y++) memcpy(px + (size_t)y * w, (u8 *)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)k->stage, 0);
    return 1;
}
/* The other way round: every pixel becomes an s x s block. */
static int gd_target_spread(GdTarget *g, int s, int w, int h, const u32 *px)
{
    if (s < 2 || g_vk == 2 || gd_full_copies() == 1) return 0;
    if (g_vk == 1) return vk_target_spread(g->vk, s, w, h, px);
    fsr_leave(g);
    GdSmall *k = g->W == w * s && g->H == h * s ? gd_small(w, h) : NULL;
    if (!k) return 0;
    ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)k->t, 0, NULL, px, (UINT)w * 4, 0);
    if (!gd_small_draw(g_ps_spread, k->v, g->rtv, g->W, g->H, s)) return 0;
    g->st_stale = g_fsr;
    gd_all_dirty(g);
    return 1;
}
