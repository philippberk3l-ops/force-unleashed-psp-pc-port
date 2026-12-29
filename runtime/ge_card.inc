/* ge_card.inc: which chip draws the Direct3D picture, chosen in native_gpu.txt (included into ge_d3d.inc).

   off = the processor (WARP), as always and unless you choose otherwise. intel = the Intel graphics chip only.
   on = the NVIDIA or AMD card. A bad graphics driver can stop the whole PC, so nothing but WARP is ever used
   without being asked for. While a card draws, the file says "drawing": if it still does at the next start, the
   last run ended in a crash, and the processor draws again until you choose the card anew.
   The idea and the words of the file come from the TFU2 Wii port. */
#include <io.h>

static int g_card;                                  /* what draws: 0 the processor, 1 Intel, 2 NVIDIA or AMD */
static char g_card_name[200] = "the processor (WARP)";
static const char *card_word(int c) { return c == 2 ? "on" : c == 1 ? "intel" : "off"; }
static void card_path(char *p, size_t n) { extern char g_exe_dir[]; snprintf(p, n, "%s\\native_gpu.txt", g_exe_dir); }
static void card_write(const char *word)
{
    char p[MAX_PATH + 32]; card_path(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "%s\n\nThis file says what draws the game.\noff = the processor.\nintel = the Intel graphics chip.\n"
               "on = the NVIDIA or AMD card: only with a stable graphics driver.\n", word);
    fflush(f); _commit(_fileno(f));                 /* really on the disk, even if the PC stops a moment later */
    fclose(f);
}
static int card_choice(void)
{
    char p[MAX_PATH + 32], w[32] = ""; card_path(p, sizeof p);
    const char *e = getenv("NATIVE_GPU");           /* test runs: leaves the file alone */
    if (e) return !strcmp(e, "intel") ? 1 : !strcmp(e, "on") ? 2 : 0;
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    if (!fgets(w, sizeof w, f)) w[0] = 0;
    fclose(f);
    if (!strncmp(w, "drawing", 7)) {
        card_write("off (the game or the PC stopped while the card was drawing)");
        rt_log("GE: the last run stopped while the graphics card was drawing: the processor draws now");
        return 0;
    }
    return !strncmp(w, "intel", 5) ? 1 : !strncmp(w, "on", 2) ? 2 : 0;
}
void card_ended_well(void)                          /* the game ends in an orderly way */
{
    char p[MAX_PATH + 32], w[16] = ""; card_path(p, sizeof p);
    FILE *f = g_card && !getenv("NATIVE_GPU") ? fopen(p, "r") : NULL;
    if (!f) return;
    if (!fgets(w, sizeof w, f)) w[0] = 0;
    fclose(f);
    if (!strncmp(w, "drawing", 7)) card_write(card_word(g_card));      /* (else you chose anew meanwhile) */
}
static HRESULT card_device(void)                    /* the device of the chosen chip, or WARP */
{
    D3D_FEATURE_LEVEL fl;
    static const D3D_FEATURE_LEVEL ask[4] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};   /* (11.1: only FSR 3 needs it) */
    int want = card_choice();
    if (want) {
        IDXGIFactory1 *fa = NULL; IDXGIAdapter1 *ad = NULL;
        HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&fa);
        UINT best = 0xFFFFFFFFu; SIZE_T most = 0;   /* two that fit (a small AMD chip beside a big card): the one with more memory of its own */
        for (UINT i = 0; SUCCEEDED(hr) && IDXGIFactory1_EnumAdapters1(fa, i, &ad) == S_OK; i++) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(IDXGIAdapter1_GetDesc1(ad, &d))) {
                rt_log("GE: graphics chip %u: %ls (%04X:%04X), %llu MB of its own%s", i, d.Description, d.VendorId, d.DeviceId, (unsigned long long)(d.DedicatedVideoMemory >> 20), d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE ? ", software" : "");
                if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (want == 1 ? d.VendorId == 0x8086 : d.VendorId == 0x10DE || d.VendorId == 0x1002)
                    && (best == 0xFFFFFFFFu || d.DedicatedVideoMemory > most)) { best = i; most = d.DedicatedVideoMemory; }
            }
            IDXGIAdapter1_Release(ad); ad = NULL;
        }
        for (UINT i = 0; SUCCEEDED(hr) && !g_dev && IDXGIFactory1_EnumAdapters1(fa, i, &ad) == S_OK; i++) {
            DXGI_ADAPTER_DESC1 d;
            if (i == best && SUCCEEDED(IDXGIAdapter1_GetDesc1(ad, &d))) {
                if (!getenv("NATIVE_GPU")) card_write("drawing");      /* stays in the file if this run ends badly */
                g_card = want;
                hr = D3D11CreateDevice((IDXGIAdapter *)ad, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, ask, 4,
                                       D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx);
                if (FAILED(hr) || fl < D3D_FEATURE_LEVEL_10_0) {
                    if (g_ctx) { ID3D11DeviceContext_Release(g_ctx); g_ctx = NULL; }
                    if (g_dev) { ID3D11Device_Release(g_dev); g_dev = NULL; }
                    rt_log("GE: %ls did not start (%08lX)", d.Description, (unsigned long)hr);
                    card_ended_well(); g_card = 0; hr = S_OK;
                } else {
                    LARGE_INTEGER v = {{0}};
                    IDXGIAdapter1_CheckInterfaceSupport(ad, &IID_IDXGIDevice, &v);
                    snprintf(g_card_name, sizeof g_card_name, "%ls", d.Description);
                    rt_log("GE: drawing with Direct3D 11 on %s, feature level %u.%u, driver %u.%u.%u.%u", g_card_name, fl >> 12, fl >> 8 & 15,
                           HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart));
                }
            }
            IDXGIAdapter1_Release(ad); ad = NULL;
        }
        if (fa) IDXGIFactory1_Release(fa);
        if (g_dev) return S_OK;
        rt_log("GE: the chosen graphics card (%s) was not found: the processor draws", card_word(want));
    }
    if (g_set.scale > 4) g_set.scale = 4;           /* more is too much for the processor */
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                                   D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx);
    if (SUCCEEDED(hr)) rt_log("GE: drawing with Direct3D 11 on the processor (WARP)");
    return hr;
}
