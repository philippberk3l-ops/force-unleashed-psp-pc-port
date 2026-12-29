// fsr3.cpp - between the game's renderer and AMD's FSR 3 upscaler (built into native_fsr3.dll by make_fsr3.py).
//
// By Wastelander121, from the TFU2 Wii port. AMD's own code (ffx_fsr3upscaler.cpp in fsr3-1.1.4-source.tar.xz, unchanged)
// decides what is to be done for a picture and asks a table of functions, FfxInterface, to do it. AMD has such tables for
// Direct3D 12 and Vulkan with its own set-up. This is ours: it turns each request into one of the four calls in Fsr3Host,
// which runtime/ge_fsr.inc (Direct3D 11) answers. The compiled shaders, and what each one reads and writes, come from the
// file make_fsr3.py wrote.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include <FidelityFX/gpu/fsr3upscaler/ffx_fsr3upscaler_resources.h>

extern "C" {
// ---- the same declarations are in runtime/ge_fsr.inc: change FSR3_VERSION in both when one changes
#define FSR3_VERSION 1
enum { FT_RGBA32F, FT_RGBA16F, FT_RG32F, FT_RG16F, FT_R32F, FT_R16F, FT_R8, FT_RGBA8, FT_R32U, FT_R16SN, FT_LOCKS, FT_MIPS };
typedef struct { int kind, slot; char name[56]; } Fsr3Slot;                 // kind: 0 read, 1 written, 2 numbers
typedef struct {
    int version;
    void *(*tex)(int fmt, int w, int h, int mips, const void *init, int bytes);
    int (*program)(const char *name, const void *code, int size, const Fsr3Slot *slots, int n);    // -1: no
    void (*clear)(void *tex, const float *v);
    void (*run)(int program, void *const *tex, const int *mip, const void *const *data, const int *bytes, int x, int y);   // by slot number in the list
} Fsr3Host;
typedef struct {
    void *color, *depth, *move, *react, *out;
    float jx, jy, ms, znear, zfar, fov, sharp;
    int reset;
} Fsr3Frame;
}

namespace {
const Fsr3Host *H;
struct Tex { void *t; FfxResourceDescription d; };
Tex texs[256];                                   // 0: none. Up to `own` the upscaler's, after that this picture's
int own = 1, last = 1;
struct Prog { char name[32]; int id, n; Fsr3Slot s[32]; };
Prog progs[16];
int nprogs;
FfxGpuJobDescription jobs[64];
int njobs;
alignas(16) unsigned char ring[64][512];         // the numbers, until the picture is done
int ringi;
FfxFsr3UpscalerContext ctx;
FfxInterface face;
void *shared_tex[3];
int rw, rh, ow, oh, dead;
char *why; int why_n;

int fmt_of(FfxSurfaceFormat f)
{
    switch (f) {
    case FFX_SURFACE_FORMAT_R32G32B32A32_FLOAT: return FT_RGBA32F;
    case FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT: return FT_RGBA16F;
    case FFX_SURFACE_FORMAT_R32G32_FLOAT: return FT_RG32F;
    case FFX_SURFACE_FORMAT_R16G16_FLOAT: return FT_RG16F;
    case FFX_SURFACE_FORMAT_R32_FLOAT: return FT_R32F;
    case FFX_SURFACE_FORMAT_R16_FLOAT: return FT_R16F;
    case FFX_SURFACE_FORMAT_R8_UNORM: return FT_R8;
    case FFX_SURFACE_FORMAT_R8G8B8A8_UNORM: return FT_RGBA8;
    case FFX_SURFACE_FORMAT_R32_UINT: return FT_R32U;
    case FFX_SURFACE_FORMAT_R16_SNORM: return FT_R16SN;
    default: return -1;
    }
}
FfxVersionNumber version(FfxInterface *) { return FFX_SDK_MAKE_VERSION(1, 1, 4); }
FfxErrorCode memory(FfxInterface *, FfxUInt32, FfxEffectMemoryUsage *u) { memset(u, 0, sizeof *u); return FFX_OK; }
FfxErrorCode context_new(FfxInterface *, FfxEffect, FfxEffectBindlessConfig *, FfxUInt32 *id) { *id = 0; return FFX_OK; }
FfxErrorCode context_end(FfxInterface *, FfxUInt32) { return FFX_OK; }
FfxErrorCode able(FfxInterface *, FfxDeviceCapabilities *c)
{   // (nothing beyond the plain programs: no 16 bit numbers, no wave sizes)
    memset(c, 0, sizeof *c);
    c->maximumSupportedShaderModel = FFX_SHADER_MODEL_5_1;
    return FFX_OK;
}
FfxErrorCode res_new(FfxInterface *, const FfxCreateResourceDescription *r, FfxUInt32, FfxResourceInternal *o)
{
    const FfxResourceDescription &d = r->resourceDescription;
    int f = fmt_of(d.format), mips = (int)d.mipCount;
    if (r->id == FFX_FSR3UPSCALER_RESOURCE_IDENTIFIER_NEW_LOCKS) f = FT_LOCKS;    // (read and written in one program: Direct3D 11 wants
    if (r->id == FFX_FSR3UPSCALER_RESOURCE_IDENTIFIER_SPD_MIPS) f = FT_MIPS;      //  special kinds for that)
    if (f < 0 || own >= 200) return FFX_ERROR_INVALID_ARGUMENT;
    if (!mips) { mips = 1; for (uint32_t m = d.width > d.height ? d.width : d.height; m > 1; m >>= 1) mips++; }
    unsigned char fill[64];
    const void *init = nullptr;
    if (r->initData.type == FFX_RESOURCE_INIT_DATA_TYPE_BUFFER) init = r->initData.buffer;
    else if (r->initData.type == FFX_RESOURCE_INIT_DATA_TYPE_VALUE && r->initData.size <= sizeof fill) { memset(fill, r->initData.value, sizeof fill); init = fill; }
    void *t = H->tex(f, (int)d.width, (int)d.height, mips, init, (int)r->initData.size);
    if (!t) return FFX_ERROR_OUT_OF_MEMORY;
    texs[own].t = t; texs[own].d = d; texs[own].d.mipCount = (uint32_t)mips;
    o->internalIndex = own++; last = own;
    return FFX_OK;
}
FfxErrorCode res_in(FfxInterface *, const FfxResource *r, FfxUInt32, FfxResourceInternal *o)
{
    o->internalIndex = 0;
    if (!r->resource) return FFX_OK;
    if (last >= 256) return FFX_ERROR_OUT_OF_RANGE;
    texs[last].t = r->resource; texs[last].d = r->description;
    o->internalIndex = last++;
    return FFX_OK;
}
FfxResource res_get(FfxInterface *, FfxResourceInternal i) { FfxResource r = {}; r.resource = texs[i.internalIndex].t; r.description = texs[i.internalIndex].d; return r; }
FfxErrorCode res_out(FfxInterface *, FfxCommandList, FfxUInt32) { last = own; return FFX_OK; }
FfxErrorCode res_static(FfxInterface *, const FfxStaticResourceDescription *, FfxUInt32) { return FFX_OK; }
FfxResourceDescription res_desc(FfxInterface *, FfxResourceInternal i) { return texs[i.internalIndex].d; }
FfxErrorCode res_free(FfxInterface *, FfxResourceInternal, FfxUInt32) { return FFX_OK; }
FfxErrorCode map(FfxInterface *, FfxResourceInternal, void **) { return FFX_ERROR_INVALID_ARGUMENT; }
FfxErrorCode unmap(FfxInterface *, FfxResourceInternal) { return FFX_OK; }
FfxErrorCode numbers(FfxInterface *, void *data, FfxUInt32 size, FfxConstantBuffer *c)
{
    unsigned char *to = ring[ringi++ & 63];
    if (size > sizeof ring[0]) return FFX_ERROR_OUT_OF_RANGE;
    memset(to, 0, sizeof ring[0]);
    memcpy(to, data, size);
    c->num32BitEntries = size / 4; c->data = (uint32_t *)to;
    return FFX_OK;
}
const char *pass_name(FfxPass p)
{
    switch (p) {
    case FFX_FSR3UPSCALER_PASS_PREPARE_INPUTS: return "prepare_inputs";
    case FFX_FSR3UPSCALER_PASS_LUMA_PYRAMID: return "luma_pyramid";
    case FFX_FSR3UPSCALER_PASS_SHADING_CHANGE_PYRAMID: return "shading_change_pyramid";
    case FFX_FSR3UPSCALER_PASS_SHADING_CHANGE: return "shading_change";
    case FFX_FSR3UPSCALER_PASS_PREPARE_REACTIVITY: return "prepare_reactivity";
    case FFX_FSR3UPSCALER_PASS_LUMA_INSTABILITY: return "luma_instability";
    case FFX_FSR3UPSCALER_PASS_ACCUMULATE_SHARPEN: return "accumulate";
    case FFX_FSR3UPSCALER_PASS_RCAS: return "rcas";
    default: return nullptr;                     // (not used here: no sharpening, reactive mask, debug view)
    }
}
FfxErrorCode pipe_new(FfxInterface *, FfxEffect, FfxPass pass, uint32_t, const FfxPipelineDescription *, FfxUInt32, FfxPipelineState *o)
{
    memset(o, 0, sizeof *o);
    const char *n = pass_name(pass);
    if (!n) return FFX_OK;
    for (int i = 0; i < nprogs; i++) if (!strcmp(progs[i].name, n)) {
        o->passId = (uint32_t)i;
        for (int k = 0; k < progs[i].n; k++) {
            const Fsr3Slot &s = progs[i].s[k];
            FfxResourceBinding *b = s.kind == 0 ? &o->srvTextureBindings[o->srvTextureCount++] : s.kind == 1 ? &o->uavTextureBindings[o->uavTextureCount++] : &o->constantBufferBindings[o->constCount++];
            b->slotIndex = (uint32_t)k;
            for (int c = 0; c < 56; c++) b->name[c] = (wchar_t)s.name[c];
        }
        return FFX_OK;
    }
    snprintf(why, (size_t)why_n, "no program for %s", n);
    return FFX_ERROR_INVALID_ARGUMENT;
}
FfxErrorCode pipe_free(FfxInterface *, FfxPipelineState *, FfxUInt32) { return FFX_OK; }
FfxErrorCode job(FfxInterface *, const FfxGpuJobDescription *j)
{
    if (j->jobType == FFX_GPU_JOB_DISCARD) return FFX_OK;
    if (njobs >= 64) return FFX_ERROR_OUT_OF_RANGE;
    jobs[njobs++] = *j;
    return FFX_OK;
}
FfxErrorCode go(FfxInterface *, FfxCommandList, FfxUInt32)
{
    for (int i = 0; i < njobs; i++) {
        const FfxGpuJobDescription &j = jobs[i];
        if (j.jobType == FFX_GPU_JOB_CLEAR_FLOAT) H->clear(texs[j.clearJobDescriptor.target.internalIndex].t, j.clearJobDescriptor.color);
        else if (j.jobType == FFX_GPU_JOB_COMPUTE) {
            const FfxComputeJobDescription &c = j.computeJobDescriptor;
            const FfxPipelineState &p = c.pipeline;
            void *t[32] = {}; int mip[32] = {}, bytes[32] = {}; const void *data[32] = {};
            for (uint32_t k = 0; k < p.srvTextureCount; k++) t[p.srvTextureBindings[k].slotIndex] = texs[c.srvTextures[k].resource.internalIndex].t;
            for (uint32_t k = 0; k < p.uavTextureCount; k++) { t[p.uavTextureBindings[k].slotIndex] = texs[c.uavTextures[k].resource.internalIndex].t; mip[p.uavTextureBindings[k].slotIndex] = (int)c.uavTextures[k].mip; }
            for (uint32_t k = 0; k < p.constCount; k++) { data[p.constantBufferBindings[k].slotIndex] = c.cbs[k].data; bytes[p.constantBufferBindings[k].slotIndex] = (int)c.cbs[k].num32BitEntries * 4; }
            H->run(progs[p.passId].id, t, mip, data, bytes, (int)c.dimensions[0], (int)c.dimensions[1]);
        }
    }
    njobs = 0;
    return FFX_OK;
}
FfxResource given(void *t, FfxSurfaceFormat f, int w, int h)
{
    FfxResource r = {};
    r.resource = t; r.description.type = FFX_RESOURCE_TYPE_TEXTURE2D; r.description.format = f;
    r.description.width = (uint32_t)w; r.description.height = (uint32_t)h; r.description.depth = 1; r.description.mipCount = 1;
    r.state = FFX_RESOURCE_STATE_COMPUTE_READ;
    return r;
}
int programs(const char *file)                   // what make_fsr3.py wrote: "TFU2FS1\n", sum, count; each: name, slots, code
{
    FILE *f = fopen(file, "rb");
    if (!f) { snprintf(why, (size_t)why_n, "its shaders aren't there"); return 0; }
    char head[8]; uint32_t n[2];
    int ok = fread(head, 1, 8, f) == 8 && !memcmp(head, "TFU2FS1\n", 8) && fread(n, 4, 2, f) == 2 && n[1] <= 16;
    for (uint32_t i = 0; ok && i < n[1]; i++) {
        Prog &p = progs[nprogs];
        uint32_t k, size;
        ok = fread(p.name, 1, 32, f) == 32 && !p.name[31] && fread(&k, 4, 1, f) == 1 && k <= 32 && fread(p.s, sizeof(Fsr3Slot), k, f) == k && fread(&size, 4, 1, f) == 1 && size < 4u << 20;
        void *code = ok ? malloc(size) : nullptr;
        ok = code && fread(code, 1, size, f) == size;
        if (ok) {
            p.n = (int)k; p.id = H->program(p.name, code, (int)size, p.s, (int)k);
            if (p.id < 0) { snprintf(why, (size_t)why_n, "the card doesn't take its shader %s", p.name); ok = 0; }
            nprogs++;
        } else snprintf(why, (size_t)why_n, "its shaders are damaged");
        free(code);
    }
    fclose(f);
    return ok;
}
}

extern "C" __declspec(dllexport) int fsr3_open(const Fsr3Host *host, const char *file, int render_w, int render_h, int out_w, int out_h, char *note, int n)
{
    H = host; why = note; why_n = n; note[0] = 0;
    rw = render_w; rh = render_h; ow = out_w; oh = out_h;
    if (host->version != FSR3_VERSION) { snprintf(note, (size_t)n, "native_fsr3.dll is from another version"); return 0; }
    if (!programs(file)) return 0;
    face.fpGetSDKVersion = version; face.fpGetEffectGpuMemoryUsage = memory; face.fpCreateBackendContext = context_new; face.fpGetDeviceCapabilities = able;
    face.fpDestroyBackendContext = context_end; face.fpCreateResource = res_new; face.fpRegisterResource = res_in; face.fpGetResource = res_get;
    face.fpUnregisterResources = res_out; face.fpRegisterStaticResource = res_static; face.fpGetResourceDescription = res_desc; face.fpDestroyResource = res_free;
    face.fpMapResource = map; face.fpUnmapResource = unmap; face.fpStageConstantBufferDataFunc = numbers; face.fpCreatePipeline = pipe_new;
    face.fpDestroyPipeline = pipe_free; face.fpScheduleGpuJob = job; face.fpExecuteGpuJobs = go;
    face.device = (FfxDevice)host;               // (only looked at for being there)
    static const int kind[3] = {FT_R32F, FT_RG16F, FT_R32U};
    for (int i = 0; i < 3; i++) if (!(shared_tex[i] = H->tex(kind[i], rw, rh, 1, nullptr, 0))) { snprintf(note, (size_t)n, "not enough memory on the card"); return 0; }
    FfxFsr3UpscalerContextDescription d = {};
    d.maxRenderSize.width = (uint32_t)rw; d.maxRenderSize.height = (uint32_t)rh; d.maxUpscaleSize.width = (uint32_t)ow; d.maxUpscaleSize.height = (uint32_t)oh;
    d.backendInterface = face;
    const FfxErrorCode e = ffxFsr3UpscalerContextCreate(&ctx, &d);
    if (e != FFX_OK && !note[0]) snprintf(note, (size_t)n, "it did not start (%08X)", (unsigned)e);
    return e == FFX_OK;
}
extern "C" __declspec(dllexport) void fsr3_jitter(unsigned turn, float *x, float *y)     // in rendered pixels
{
    const int32_t n = ffxFsr3UpscalerGetJitterPhaseCount(rw, ow);
    *x = *y = 0;
    ffxFsr3UpscalerGetJitterOffset(x, y, (int32_t)(turn % (unsigned)n), n);
}
extern "C" __declspec(dllexport) int fsr3_frame(const Fsr3Frame *f)
{
    static int dummy;
    FfxFsr3UpscalerDispatchDescription d = {};
    d.commandList = (FfxCommandList)&dummy;
    d.color = given(f->color, FFX_SURFACE_FORMAT_B8G8R8A8_UNORM, rw, rh);
    d.depth = given(f->depth, FFX_SURFACE_FORMAT_R32_FLOAT, rw, rh);
    d.motionVectors = given(f->move, FFX_SURFACE_FORMAT_R16G16_FLOAT, rw, rh);
    d.reactive = given(f->react, FFX_SURFACE_FORMAT_R8_UNORM, rw, rh);
    d.dilatedDepth = given(shared_tex[0], FFX_SURFACE_FORMAT_R32_FLOAT, rw, rh);
    d.dilatedMotionVectors = given(shared_tex[1], FFX_SURFACE_FORMAT_R16G16_FLOAT, rw, rh);
    d.reconstructedPrevNearestDepth = given(shared_tex[2], FFX_SURFACE_FORMAT_R32_UINT, rw, rh);
    d.output = given(f->out, FFX_SURFACE_FORMAT_R8G8B8A8_UNORM, ow, oh);
    d.jitterOffset.x = f->jx; d.jitterOffset.y = f->jy;
    d.motionVectorScale.x = d.motionVectorScale.y = 1;
    d.renderSize.width = (uint32_t)rw; d.renderSize.height = (uint32_t)rh; d.upscaleSize.width = (uint32_t)ow; d.upscaleSize.height = (uint32_t)oh;
    d.enableSharpening = true; d.sharpness = f->sharp;
    d.frameTimeDelta = f->ms; d.preExposure = 1; d.reset = f->reset != 0;
    d.cameraNear = f->znear; d.cameraFar = f->zfar; d.cameraFovAngleVertical = f->fov; d.viewSpaceToMetersFactor = 1;
    last = own; njobs = 0; ringi = 0;
    return ffxFsr3UpscalerContextDispatch(&ctx, &d) == FFX_OK;
}
