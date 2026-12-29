/* ge_vk.inc: the GE drawn with Vulkan, on the graphics card you chose (included at the end of ge_d3d.inc).

   Chosen with api=vulkan in native_settings.txt, and only with a graphics card (native_gpu.txt, ge_card.inc); Vulkan here
   has no way to draw on the processor. If anything is missing at the start, Direct3D 11 draws as always and the log says why.
   It follows ge_d3d.inc step by step: the same batches, the same programs for the card (ge_vk_code.inc, made from the same
   text), the same rules for textures, masks, stencil and depth. ge_d3d.inc hands its calls over here where it says g_vk.
   vulkan-1.dll is loaded while running and only when Vulkan was chosen.

   The renderer Wastelander121 made for the TFU2 Wii port is the model for this one; how memory, uploads and the pictures'
   states are handled comes from there.

   NATIVE_API=both (test runs) draws everything with Direct3D and Vulkan at once and logs how far the two are apart. */
#include "vk_min.h"
#include "ge_vk_code.inc"

#define VK_FIRST(F) F(vkCreateInstance) F(vkEnumerateInstanceVersion)
#define VK_INST(F) F(vkEnumeratePhysicalDevices) F(vkGetPhysicalDeviceProperties) F(vkGetPhysicalDeviceMemoryProperties) F(vkGetPhysicalDeviceFeatures2) \
    F(vkGetPhysicalDeviceFormatProperties) F(vkGetPhysicalDeviceQueueFamilyProperties) F(vkCreateDevice) F(vkGetDeviceProcAddr) F(vkCreateWin32SurfaceKHR) \
    F(vkGetPhysicalDeviceSurfaceSupportKHR) F(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) F(vkGetPhysicalDeviceSurfaceFormatsKHR) F(vkGetPhysicalDeviceSurfacePresentModesKHR) \
    F(vkGetPhysicalDeviceProperties2) F(vkDestroySurfaceKHR)
#define VK_DEV(F) F(vkGetDeviceQueue) F(vkCreateImage) F(vkDestroyImage) F(vkGetImageMemoryRequirements) F(vkBindImageMemory) F(vkCreateImageView) \
    F(vkDestroyImageView) F(vkCreateBuffer) F(vkDestroyBuffer) F(vkGetBufferMemoryRequirements) F(vkBindBufferMemory) F(vkAllocateMemory) F(vkFreeMemory) \
    F(vkMapMemory) F(vkInvalidateMappedMemoryRanges) F(vkCreateSampler) F(vkCreateShaderModule) F(vkCreateDescriptorSetLayout) F(vkCreatePipelineLayout) \
    F(vkCreatePipelineCache) F(vkCreateGraphicsPipelines) F(vkCreateDescriptorPool) F(vkResetDescriptorPool) F(vkAllocateDescriptorSets) F(vkUpdateDescriptorSets) \
    F(vkCreateCommandPool) F(vkResetCommandPool) F(vkAllocateCommandBuffers) F(vkBeginCommandBuffer) F(vkEndCommandBuffer) F(vkCreateFence) F(vkResetFences) \
    F(vkWaitForFences) F(vkCreateSemaphore) F(vkDestroySemaphore) F(vkQueueSubmit) F(vkQueueWaitIdle) F(vkCmdPipelineBarrier2) F(vkCmdBeginRendering) \
    F(vkCmdEndRendering) F(vkCmdBindPipeline) F(vkCmdBindDescriptorSets) F(vkCmdBindVertexBuffers) F(vkCmdPushConstants) F(vkCmdSetViewport) F(vkCmdSetScissor) \
    F(vkCmdSetBlendConstants) F(vkCmdSetDepthTestEnable) F(vkCmdSetDepthWriteEnable) F(vkCmdSetDepthCompareOp) F(vkCmdSetStencilTestEnable) F(vkCmdSetStencilOp) \
    F(vkCmdSetStencilCompareMask) F(vkCmdSetStencilWriteMask) F(vkCmdSetStencilReference) F(vkCmdDraw) F(vkCmdCopyImage) F(vkCmdCopyBufferToImage) \
    F(vkCmdCopyImageToBuffer) F(vkCmdBlitImage) F(vkCmdClearDepthStencilImage) F(vkCreateSwapchainKHR) F(vkDestroySwapchainKHR) F(vkGetSwapchainImagesKHR) \
    F(vkAcquireNextImageKHR) F(vkQueuePresentKHR) F(vkCreateQueryPool) F(vkCmdResetQueryPool) F(vkCmdWriteTimestamp2) F(vkGetQueryPoolResults) F(vkDestroyDevice)
#define F(n) static PFN_##n n;
VK_FIRST(F) VK_INST(F) VK_DEV(F)
#undef F

typedef struct { VkImage i; VkImageView v; VkDeviceMemory mem; int blk; VkDeviceSize at, len; VkImageLayout now; VkImageAspectFlags asp; int levels, w, h; } VkPic;
typedef struct { VkBuffer b; VkDeviceMemory mem; u8 *p; VkDeviceSize n; int cached; } VkBuf;
typedef struct { VkBuf c[64]; int n, cur; VkDeviceSize off, chunk; int use, kind; } VkArena;    /* memory handed out piece by piece, all of it again later */
struct VkTarget { VkPic color, depth, snap; int stale; RECT dirty; };                         /* stale: drawn to since the copy, and where */
struct VkTex { VkPic pic; };
#define VK_SETS 1024
/* What is recorded goes to the card in portions. Four of them take turns, so that the game can go on while the card draws. */
typedef struct {
    VkCommandPool pool; VkCommandBuffer up, main;       /* up: new textures, before everything else of this portion */
    VkFence fence; VkSemaphore got; int sent; u32 turn;
    VkQueryPool clock;                                  /* when the card began and ended it */
    VkArena verts, stage;
    VkDescriptorPool dp[32]; int ndp, dpi, dpleft;
    struct { u64 key[4]; VkDescriptorSet s; u32 turn; } sets[VK_SETS];
} VkPortion;
#define VK_PORTIONS 4

static VkInstance vk_i; static VkPhysicalDevice vk_pd; static VkDevice vk_d; static VkQueue vk_q; static u32 vk_qf;
static VkPhysicalDeviceMemoryProperties vk_mp; static VkPhysicalDeviceLimits vk_lim;
static VkFormat vk_zf;                                   /* the depth's kind: 24 bits, or (AMD) floats; always with a stencil */
static VkDescriptorSetLayout vk_dsl; static VkPipelineLayout vk_pl; static VkPipelineCache vk_pc;
static VkShaderModule vk_mod[4];
static VkSampler vk_samp[8];
static VkPortion vk_por[VK_PORTIONS]; static VkPortion *vk_l = &vk_por[0]; static int vk_cur;
static VkCommandBuffer vk_c;                             /* the portion's main list */
static u32 vk_turn = 1;
static struct VkTarget *vk_in;                           /* the target being drawn into, NULL: none */
static VkPipeline vk_last_p; static VkDescriptorSet vk_last_s;
static VkPic vk_none;                                    /* one transparent pixel, where a program looks at nothing */
static u32 vk_seen_draws;
static int vk_clock_bits; static double vk_busy_us; static u64 vk_wait_us, vk_win_us;      /* for the log: the card's work, waiting for it, waiting for the window */

/* The card is gone, or its memory is full: nothing can be drawn any more. native_gpu.txt still says "drawing",
   so the next start takes the processor. */
static void vk_check(VkResult r, const char *what)
{
    if (r >= 0) return;
    rt_log("GE: Vulkan: %s failed (%d)", what, (int)r);
    rt_fatal("The graphics card stopped drawing (Vulkan, %s: %d).\nStart the game again, and if this happens more often, choose Direct3D 11 on the Graphics page.", what, (int)r);
}

/* ------------------------------------------------------------------ memory */

static int vk_mem_type(u32 bits, u32 want)
{
    for (u32 i = 0; i < vk_mp.memoryTypeCount; i++) if ((bits >> i & 1) && (vk_mp.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}
/* kind: 0 the card reads it often (its own memory if the processor can write there), 1 on the way to the card, 2 back from it */
static int vk_buf_make(VkDeviceSize n, int use, int kind, VkBuf *b)
{
    VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = (VkBufferUsageFlags)use};
    memset(b, 0, sizeof *b);
    if (vkCreateBuffer(vk_d, &ci, NULL, &b->b) < 0) return 0;
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(vk_d, b->b, &r);
    const u32 vis = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, coh = vis | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const u32 tries[3][3] = {{coh | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, coh, coh}, {coh, coh, coh},
                             {coh | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, vis | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, coh}};
    for (int t = 0; t < 3; t++) {
        int ty = vk_mem_type(r.memoryTypeBits, tries[kind][t]);
        if (ty < 0) continue;
        VkMemoryAllocateInfo a = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = (u32)ty};
        if (vkAllocateMemory(vk_d, &a, NULL, &b->mem) < 0) continue;
        void *p = NULL;
        if (vkBindBufferMemory(vk_d, b->b, b->mem, 0) < 0 || vkMapMemory(vk_d, b->mem, 0, VK_WHOLE_SIZE, 0, &p) < 0) { vkFreeMemory(vk_d, b->mem, NULL); break; }
        b->p = p; b->n = n; b->cached = !(vk_mp.memoryTypes[ty].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        return 1;
    }
    vkDestroyBuffer(vk_d, b->b, NULL);
    memset(b, 0, sizeof *b);
    return 0;
}
static void vk_buf_free(VkBuf *b)
{
    if (b->b) vkDestroyBuffer(vk_d, b->b, NULL);
    if (b->mem) vkFreeMemory(vk_d, b->mem, NULL);
    memset(b, 0, sizeof *b);
}
/* Small pictures share big blocks of the card's memory (a card allows only some 4000 separate pieces). */
#define VK_BLK ((VkDeviceSize)64 << 20)
typedef struct { VkDeviceMemory mem; int type, nf; struct { VkDeviceSize at, len; } f[2048]; } VkBlock;
static VkBlock *vk_blocks[256]; static int vk_nblocks;
static int vk_pic_place(VkPic *m)
{
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(vk_d, m->i, &r);
    int ty = vk_mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ty < 0) ty = vk_mem_type(r.memoryTypeBits, 0);
    if (ty < 0) return 0;
    VkMemoryAllocateInfo a = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = (u32)ty};
    if (r.size > VK_BLK / 4) return vkAllocateMemory(vk_d, &a, NULL, &m->mem) >= 0 && vkBindImageMemory(vk_d, m->i, m->mem, 0) >= 0;
    for (int b = 0; b <= vk_nblocks && b < 256; b++) {
        if (b == vk_nblocks) {
            VkBlock *n = calloc(1, sizeof *n);
            if (!n) return 0;
            a.allocationSize = VK_BLK;
            if (vkAllocateMemory(vk_d, &a, NULL, &n->mem) < 0) { free(n); return 0; }
            n->type = ty; n->nf = 1; n->f[0].at = 0; n->f[0].len = VK_BLK;
            vk_blocks[vk_nblocks++] = n;
        }
        VkBlock *k = vk_blocks[b];
        if (k->type != ty || k->nf > 2040) continue;
        for (int i = 0; i < k->nf; i++) {
            VkDeviceSize from = k->f[i].at, at = (from + r.alignment - 1) & ~(r.alignment - 1), end = from + k->f[i].len;
            if (at + r.size > end) continue;
            m->blk = b; m->at = from; m->len = at + r.size - from;       /* (the lost bytes before it belong to it) */
            k->f[i].at = at + r.size; k->f[i].len = end - (at + r.size);
            if (!k->f[i].len) { memmove(&k->f[i], &k->f[i + 1], (size_t)(k->nf - i - 1) * sizeof k->f[0]); k->nf--; }
            return vkBindImageMemory(vk_d, m->i, k->mem, at) >= 0;
        }
    }
    return 0;
}
static void vk_pic_free(VkPic *m)
{
    if (m->v) vkDestroyImageView(vk_d, m->v, NULL);
    if (m->i) vkDestroyImage(vk_d, m->i, NULL);
    if (m->mem) vkFreeMemory(vk_d, m->mem, NULL);
    if (m->blk >= 0 && m->len) {
        VkBlock *k = vk_blocks[m->blk];
        int i = 0;
        while (i < k->nf && k->f[i].at < m->at) i++;
        int l = i > 0 && k->f[i - 1].at + k->f[i - 1].len == m->at, r = i < k->nf && m->at + m->len == k->f[i].at;
        if (l && r) { k->f[i - 1].len += m->len + k->f[i].len; memmove(&k->f[i], &k->f[i + 1], (size_t)(k->nf - i - 1) * sizeof k->f[0]); k->nf--; }
        else if (l) k->f[i - 1].len += m->len;
        else if (r) { k->f[i].at = m->at; k->f[i].len += m->len; }
        else if (k->nf < 2048) { memmove(&k->f[i + 1], &k->f[i], (size_t)(k->nf - i) * sizeof k->f[0]); k->f[i].at = m->at; k->f[i].len = m->len; k->nf++; }
    }
    memset(m, 0, sizeof *m); m->blk = -1;
}
static int vk_pic_make(int w, int h, int levels, VkFormat f, int use, VkPic *m)
{
    int depth = f == vk_zf;
    memset(m, 0, sizeof *m); m->blk = -1;
    m->w = w; m->h = h; m->levels = levels; m->now = VK_IMAGE_LAYOUT_UNDEFINED;
    m->asp = depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {(u32)w, (u32)h, 1},
        .mipLevels = (u32)levels, .arrayLayers = 1, .samples = 1, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = (VkImageUsageFlags)use};
    if (vkCreateImage(vk_d, &ci, NULL, &m->i) < 0 || !vk_pic_place(m)) { vk_pic_free(m); return 0; }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = m->i, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f,
        .subresourceRange = {m->asp, 0, (u32)levels, 0, 1}};
    if (vkCreateImageView(vk_d, &vi, NULL, &m->v) < 0) { vk_pic_free(m); return 0; }
    return 1;
}
/* What the card may still be reading goes when the portion it was last in is finished. */
static struct { u32 turn; VkPic m; } *vk_trash; static int vk_ntrash, vk_mtrash;
static void vk_drop(VkPic *m)
{
    if (!m->i) return;
    if (vk_ntrash == vk_mtrash) {
        void *t = realloc(vk_trash, (size_t)(vk_mtrash + 256) * sizeof *vk_trash);
        if (!t) return;
        vk_trash = t; vk_mtrash += 256;
    }
    vk_trash[vk_ntrash].turn = vk_turn; vk_trash[vk_ntrash++].m = *m;
    memset(m, 0, sizeof *m); m->blk = -1;
}
static void vk_trash_out(u32 done)
{
    int k = 0;
    for (int i = 0; i < vk_ntrash; i++) if ((s32)(done - vk_trash[i].turn) < 0) vk_trash[k++] = vk_trash[i]; else vk_pic_free(&vk_trash[i].m);
    vk_ntrash = k;
}
static void *vk_take(VkArena *a, VkDeviceSize n, VkDeviceSize align, VkBuffer *b, VkDeviceSize *off)
{
    if (a->n) {
        VkDeviceSize at = (a->off + align - 1) / align * align;
        while (at + n > a->c[a->cur].n) { if (++a->cur >= a->n) break; at = 0; }
        if (a->cur < a->n) { a->off = at + n; *b = a->c[a->cur].b; *off = at; return a->c[a->cur].p + at; }
    }
    if (a->n == 64 || !vk_buf_make(n > a->chunk ? n : a->chunk, a->use, a->kind, &a->c[a->n])) vk_check(-2, "memory for a picture");
    a->cur = a->n++; a->off = n; *b = a->c[a->cur].b; *off = 0;
    return a->c[a->cur].p;
}
static void vk_arena_again(VkArena *a)
{
    int k = 0;
    for (int i = 0; i < a->n; i++) if (a->c[i].n > a->chunk || i >= 8) vk_buf_free(&a->c[i]); else a->c[k++] = a->c[i];
    a->n = k; a->cur = 0; a->off = 0;
}

/* ------------------------------------------------------------------ portions of work */

static void vk_pass_end(void) { if (vk_in) { vkCmdEndRendering(vk_c); vk_in = NULL; } }

static void vk_barrier(VkCommandBuffer c, VkImage i, VkImageAspectFlags asp, int levels, VkImageLayout from, VkImageLayout to)
{
    static const struct { VkImageLayout l; VkPipelineStageFlags2 s; VkAccessFlags2 a; } how[7] = {
        {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0},
        {VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT},
        {VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT},
        {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT},
        {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT},
        {VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
        /* the window's picture: its turn begins with the wait for it, in the stage that writes colours (vk_kick) */
        {VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0}};
    int f = 0, t = 0;
    for (int k = 0; k < 7; k++) { if (how[k].l == from) f = k; if (how[k].l == to) t = k; }
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = how[f].s, .srcAccessMask = how[f].a, .dstStageMask = how[t].s,
        .dstAccessMask = how[t].a, .oldLayout = from == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? VK_IMAGE_LAYOUT_UNDEFINED : from, .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = i, .subresourceRange = {asp, 0, (u32)levels, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(c, &d);
}
/* The card finishes what it did with a picture before it does the next thing with it. (Reading twice needs no wait.) */
static void vk_pic_to(VkCommandBuffer c, VkPic *m, VkImageLayout to)
{
    if (m->now == to && (to == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || to == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)) return;
    vk_barrier(c, m->i, m->asp, m->levels, m->now, to);
    m->now = to;
}

static void vk_wait(VkPortion *l)
{
    if (!l->sent) return;
    u64 t0 = gd_now_us(), c[2];
    vk_check(vkWaitForFences(vk_d, 1, &l->fence, VK_TRUE, UINT64_MAX), "waiting for the card");
    vk_wait_us += gd_now_us() - t0;
    l->sent = 0;
    if (l->clock && vkGetQueryPoolResults(vk_d, l->clock, 0, 2, sizeof c, c, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
        vk_busy_us += (double)((c[1] - c[0]) & (vk_clock_bits >= 64 ? ~0ull : (1ull << vk_clock_bits) - 1)) * vk_lim.timestampPeriod / 1000;
    vk_trash_out(l->turn);
}
static void vk_open(void)                                 /* a new portion: the one used longest ago, once the card is done with it */
{
    VkPortion *l = vk_l = &vk_por[vk_cur];
    vk_wait(l);
    vk_arena_again(&l->verts); vk_arena_again(&l->stage);
    for (int i = 0; i < l->dpi; i++) vkResetDescriptorPool(vk_d, l->dp[i], 0);
    l->dpi = l->dpleft = 0;
    l->turn = ++vk_turn;
    VkCommandBufferBeginInfo b = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vk_check(vkResetCommandPool(vk_d, l->pool, 0), "a new list");
    vk_check(vkBeginCommandBuffer(l->up, &b), "a new list"); vk_check(vkBeginCommandBuffer(l->main, &b), "a new list");
    if (l->clock) { vkCmdResetQueryPool(l->up, l->clock, 0, 2); vkCmdWriteTimestamp2(l->up, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, l->clock, 0); }
    vk_c = l->main; vk_in = NULL; vk_last_p = NULL; vk_last_s = NULL;
    /* All earlier portions come first, whatever they did. (Each picture has its own barriers too, but across portions, read-backs
       and the window's turns the validation layer still found gaps. One of these a portion costs nothing to speak of.) */
    const VkAccessFlags2 rw = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .srcAccessMask = rw,
        .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .dstAccessMask = rw};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(vk_c, &d);
}
static VkPortion *vk_kick_with(VkSemaphore wait, VkSemaphore tell)      /* the card starts on what is recorded */
{
    VkPortion *l = vk_l;
    vk_pass_end();
    if (l->clock) vkCmdWriteTimestamp2(l->main, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, l->clock, 1);
    vk_check(vkEndCommandBuffer(l->up), "a list"); vk_check(vkEndCommandBuffer(l->main), "a list");
    vk_check(vkResetFences(vk_d, 1, &l->fence), "a list");
    VkCommandBuffer c[2] = {l->up, l->main};
    VkPipelineStageFlags at = (VkPipelineStageFlags)VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo s = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = wait != NULL, .pWaitSemaphores = &wait, .pWaitDstStageMask = &at,
        .commandBufferCount = 2, .pCommandBuffers = c, .signalSemaphoreCount = tell != NULL, .pSignalSemaphores = &tell};
    vk_check(vkQueueSubmit(vk_q, 1, &s, l->fence), "drawing");
    l->sent = 1;
    vk_cur = (vk_cur + 1) % VK_PORTIONS;
    return l;
}
static void vk_kick(void) { vk_kick_with(NULL, NULL); vk_open(); }

/* pixels into a picture, all its sizes; c: at this point of the drawing, or before all of it (up) */
static void vk_fill(VkCommandBuffer c, VkPic *m, const D3D11_SUBRESOURCE_DATA *sd)
{
    vk_pic_to(c, m, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    for (int l = 0; l < m->levels; l++) {
        int w = m->w >> l, h = m->h >> l;
        VkBuffer b; VkDeviceSize off;
        u8 *p = vk_take(&vk_l->stage, (VkDeviceSize)w * h * 4, 16, &b, &off);
        for (int y = 0; y < h; y++) memcpy(p + (size_t)y * w * 4, (const u8 *)sd[l].pSysMem + (size_t)y * sd[l].SysMemPitch, (size_t)w * 4);
        VkBufferImageCopy r = {.bufferOffset = off, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, (u32)l, 0, 1}, .imageExtent = {(u32)w, (u32)h, 1}};
        vkCmdCopyBufferToImage(c, b, m->i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    }
    vk_pic_to(c, m, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

/* ------------------------------------------------------------------ targets and textures (as in ge_d3d.inc) */

static void vk_all_dirty(struct VkTarget *t) { t->stale = 1; t->dirty.left = t->dirty.top = 0; t->dirty.right = t->color.w; t->dirty.bottom = t->color.h; }
static void vk_target_reset(struct VkTarget *t, float far_end)
{
    vk_pass_end();
    VkClearDepthStencilValue z = {far_end, 0};
    VkImageSubresourceRange r = {t->depth.asp, 0, 1, 0, 1};
    vk_pic_to(vk_c, &t->depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdClearDepthStencilImage(vk_c, t->depth.i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &r);
    vk_all_dirty(t);
}
static struct VkTarget *vk_target_new(int W, int H, float far_end)
{
    struct VkTarget *t = calloc(1, sizeof *t);
    int both = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!t || !vk_pic_make(W, H, 1, VK_FORMAT_B8G8R8A8_UNORM, both | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &t->color)
        || !vk_pic_make(W, H, 1, VK_FORMAT_B8G8R8A8_UNORM, both, &t->snap)
        || !vk_pic_make(W, H, 1, vk_zf, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &t->depth)) vk_check(-2, "memory for a picture");
    vk_target_reset(t, far_end);
    return t;
}
static void vk_target_free(struct VkTarget *t)
{
    if (!t) return;
    if (vk_in == t) vk_pass_end();
    vk_drop(&t->color); vk_drop(&t->snap); vk_drop(&t->depth);
    free(t);
}
static void vk_target_upload(struct VkTarget *t, const u32 *px)
{
    D3D11_SUBRESOURCE_DATA sd = {px, (UINT)t->color.w * 4, 0};
    vk_pass_end();
    vk_fill(vk_c, &t->color, &sd);
    vk_all_dirty(t);
}
/* any picture's pixels, once the card has made it */
static void vk_pic_read(VkPic *pic, u32 *px)
{
    static VkBuf back;
    VkDeviceSize n = (VkDeviceSize)pic->w * pic->h * 4;
    if (back.n < n) { vk_buf_free(&back); if (!vk_buf_make(n, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 2, &back)) vk_check(-2, "memory for a picture"); }   /* (nothing is on its way: see the wait) */
    vk_pass_end();
    vk_pic_to(vk_c, pic, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {(u32)pic->w, (u32)pic->h, 1}};
    vkCmdCopyImageToBuffer(vk_c, pic->i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.b, 1, &r);
    VkBufferMemoryBarrier2 m = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .buffer = back.b, .size = VK_WHOLE_SIZE};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &m};
    vkCmdPipelineBarrier2(vk_c, &d);
    vk_wait(vk_kick_with(NULL, NULL));
    if (back.cached) {
        VkMappedMemoryRange k = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = back.mem, .size = VK_WHOLE_SIZE};
        vk_check(vkInvalidateMappedMemoryRanges(vk_d, 1, &k), "reading a picture");
    }
    memcpy(px, back.p, (size_t)n);
    vk_open();
}
static void vk_target_download(struct VkTarget *t, u32 *px) { vk_pic_read(&t->color, px); }

/* the game's glow buffer in the PSP's own size (see ge_small.inc) */
static VkPic *vk_small(int w, int h)
{
    static VkPic k[16]; static int n;
    for (int i = 0; i < n; i++) if (k[i].w == w && k[i].h == h) return &k[i];
    if (n == 16 || !vk_pic_make(w, h, 1, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &k[n])) return NULL;
    return &k[n++];
}
static void vk_resize(VkPic *from, VkPic *to)
{
    VkImageBlit r = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {from->w, from->h, 1}},
                     .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {to->w, to->h, 1}}};
    vk_pic_to(vk_c, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); vk_pic_to(vk_c, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdBlitImage(vk_c, from->i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to->i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r, VK_FILTER_NEAREST);
}
static int vk_target_pick(struct VkTarget *t, int s, int w, int h, u32 *px)
{
    VkPic *k = t->color.w == w * s && t->color.h == h * s ? vk_small(w, h) : NULL;
    if (!k) return 0;
    vk_pass_end();
    vk_resize(&t->color, k);
    vk_pic_read(k, px);
    return 1;
}
static int vk_target_spread(struct VkTarget *t, int s, int w, int h, const u32 *px)
{
    VkPic *k = t->color.w == w * s && t->color.h == h * s ? vk_small(w, h) : NULL;
    if (!k) return 0;
    D3D11_SUBRESOURCE_DATA sd = {px, (UINT)w * 4, 0};
    vk_pass_end();
    vk_fill(vk_c, k, &sd);
    vk_resize(k, &t->color);
    vk_all_dirty(t);
    return 1;
}
static struct VkTex *vk_tex_new(int w, int h, int levels, const D3D11_SUBRESOURCE_DATA *sd)
{
    struct VkTex *t = calloc(1, sizeof *t);
    if (!t || !vk_pic_make(w, h, levels, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &t->pic)) vk_check(-2, "memory for a texture");
    vk_fill(vk_l->up, &t->pic, sd);
    return t;
}
static void vk_tex_free(struct VkTex *t) { if (t) { vk_drop(&t->pic); free(t); } }

/* ------------------------------------------------------------------ pipelines: the programs, their numbers and the blending in one */

typedef struct { u8 spec[11], blend, src, dst, op, mask, quad, pad[3]; u32 fmt; } VkKey;      /* quad: 1 the window's program, not the game's */
static VkPipeline vk_pipe_make(const VkKey *k)
{
    int32_t num[11];
    VkSpecializationMapEntry me[11];
    for (int i = 0; i < 11; i++) { num[i] = k->spec[i]; me[i].constantID = (u32)i; me[i].offset = (u32)i * 4; me[i].size = 4; }
    VkSpecializationInfo si = {11, me, sizeof num, num};
    VkPipelineShaderStageCreateInfo st[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vk_mod[k->quad ? 2 : 0], .pName = k->quad ? "vs_blit" : "vs"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = vk_mod[k->quad ? 3 : 1], .pName = k->quad ? "ps_blit" : "ps",
         .pSpecializationInfo = k->quad ? NULL : &si}};
    VkVertexInputBindingDescription vb = {0, sizeof(GdVert), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription va[3] = {{0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16}, {2, 0, VK_FORMAT_R32G32B32_SFLOAT, 32}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = k->quad ? 0 : 1,
        .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = k->quad ? 0 : 3, .pVertexAttributeDescriptions = va};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = k->quad ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    /* depthClamp: a depth outside the range is held at its end and nothing is cut there (Direct3D: no depth clipping) */
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .depthClampEnable = VK_TRUE,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_CLOCKWISE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1};
    VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState mix = {.blendEnable = k->blend, .srcColorBlendFactor = k->src, .dstColorBlendFactor = k->dst, .colorBlendOp = k->op,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, .alphaBlendOp = VK_BLEND_OP_ADD, .colorWriteMask = k->mask};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &mix};
    VkDynamicState dy[11] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
        VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP,
        VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE};
    VkPipelineDynamicStateCreateInfo di = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = k->quad ? 2 : 11, .pDynamicStates = dy};
    VkFormat col = (VkFormat)k->fmt, dep = k->quad ? VK_FORMAT_UNDEFINED : vk_zf;
    VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &col,
        .depthAttachmentFormat = dep, .stencilAttachmentFormat = dep};
    VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri, .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
        .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb,
        .pDynamicState = &di, .layout = vk_pl};
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = vkCreateGraphicsPipelines(vk_d, vk_pc, 1, &gi, NULL, &p);
    if (r < 0) { rt_log("GE: Vulkan: a pipeline could not be made (%d)", (int)r); return VK_NULL_HANDLE; }
    return p;
}
static VkPipeline vk_pipe(const VkKey *k)
{
    static struct { VkKey k; VkPipeline p; int used; } had[4096];
    static int n, last;
    static u64 us;
    if (had[last].used && !memcmp(&had[last].k, k, sizeof *k)) return had[last].p;
    u32 h = 2166136261u;
    for (size_t i = 0; i < sizeof *k; i++) { h ^= ((const u8 *)k)[i]; h *= 16777619u; }
    for (u32 t = 0; t < 4096; t++) {
        int i = (int)((h + t) & 4095);
        if (had[i].used) { if (!memcmp(&had[i].k, k, sizeof *k)) { last = i; return had[i].p; } continue; }
        u64 t0 = gd_now_us();
        had[i].k = *k; had[i].used = 1; had[i].p = vk_pipe_make(k); last = i;
        us += gd_now_us() - t0;
        if (++n <= 8 || n % 16 == 0) rt_log("GE: Vulkan: %d pipelines made so far, %.1f ms in all", n, us / 1000.0);
        return had[i].p;
    }
    return VK_NULL_HANDLE;
}
static VkDescriptorSet vk_set(VkImageView a, VkImageView b, VkImageView c, VkSampler s)
{
    VkPortion *l = vk_l;
    u64 key[4] = {(u64)(a ? a : vk_none.v), (u64)(b ? b : vk_none.v), (u64)(c ? c : vk_none.v), (u64)s};
    u64 h = 0;
    for (int i = 0; i < 4; i++) { h = (h ^ key[i]) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    int at = (int)(h % VK_SETS);
    for (int t = 0; t < 8; t++) {
        int i = (int)((h + (u32)t) % VK_SETS);
        if (l->sets[i].turn != l->turn) { at = i; break; }
        if (!memcmp(l->sets[i].key, key, sizeof key)) return l->sets[i].s;
    }
    if (!l->dpleft) {
        if (l->dpi == l->ndp) {
            if (l->ndp == 32) vk_check(-1, "too many textures at once");
            VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1024 * 3}, {VK_DESCRIPTOR_TYPE_SAMPLER, 1024}};
            VkDescriptorPoolCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1024, .poolSizeCount = 2, .pPoolSizes = ps};
            vk_check(vkCreateDescriptorPool(vk_d, &ci, NULL, &l->dp[l->ndp]), "memory");
            l->ndp++;
        }
        l->dpi++; l->dpleft = 1024;
    }
    VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = l->dp[l->dpi - 1], .descriptorSetCount = 1, .pSetLayouts = &vk_dsl};
    VkDescriptorSet r = VK_NULL_HANDLE;
    vk_check(vkAllocateDescriptorSets(vk_d, &ai, &r), "memory");
    l->dpleft--;
    VkDescriptorImageInfo im[4] = {{0}};
    VkWriteDescriptorSet w[4] = {{0}};
    for (int i = 0; i < 4; i++) {
        if (i < 3) { im[i].imageView = (VkImageView)key[i]; im[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; } else im[i].sampler = s;
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = r; w[i].descriptorCount = 1; w[i].pImageInfo = &im[i];
        w[i].dstBinding = i < 3 ? 10 + (u32)i : 20; w[i].descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER;
    }
    vkUpdateDescriptorSets(vk_d, 4, w, 0, NULL);
    memcpy(l->sets[at].key, key, sizeof key); l->sets[at].s = r; l->sets[at].turn = l->turn;
    return r;
}

/* ------------------------------------------------------------------ drawing */

static void vk_pass(struct VkTarget *t)                    /* from here on, draw into this target */
{
    if (vk_in == t) return;
    vk_pass_end();
    vk_pic_to(vk_c, &t->color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    vk_pic_to(vk_c, &t->depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo c = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = t->color.v, .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE}, z = c;
    z.imageView = t->depth.v; z.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkRenderingInfo r = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {(u32)t->color.w, (u32)t->color.h}}, .layerCount = 1,
        .colorAttachmentCount = 1, .pColorAttachments = &c, .pDepthAttachment = &z, .pStencilAttachment = &z};
    vkCmdBeginRendering(vk_c, &r);
    /* upside down: Direct3D's y points up, Vulkan's down */
    VkViewport vp = {0, (float)t->color.h, (float)t->color.w, -(float)t->color.h, 0, 1};
    vkCmdSetViewport(vk_c, 0, 1, &vp);
    vk_in = t;
}
/* Remember where this batch draws (never more than its scissor rectangle): a copy for reading only needs that part. */
static void vk_mark_dirty(struct VkTarget *t, RECT r, const GdVert *v, int n)
{
    if (n <= 192) {
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        int ok = 1;
        for (int i = 0; i < n && ok; i++) {
            float x = (v[i].x / v[i].w + 1) * 0.5f * (float)t->color.w, y = (1 - v[i].y / v[i].w) * 0.5f * (float)t->color.h;
            if (!(v[i].w > 0) || !(x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f)) { ok = 0; break; }
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
        if (ok) {
            LONG a = (LONG)floorf(x0) - 1, b = (LONG)floorf(y0) - 1, c = (LONG)ceilf(x1) + 1, d = (LONG)ceilf(y1) + 1;
            if (a > r.left) r.left = a;
            if (b > r.top) r.top = b;
            if (c < r.right) r.right = c;
            if (d < r.bottom) r.bottom = d;
        }
    }
    if (r.left >= r.right || r.top >= r.bottom) return;    /* drew nothing */
    if (!t->stale) { t->dirty = r; t->stale = 1; return; }
    if (r.left < t->dirty.left) t->dirty.left = r.left;
    if (r.top < t->dirty.top) t->dirty.top = r.top;
    if (r.right > t->dirty.right) t->dirty.right = r.right;
    if (r.bottom > t->dirty.bottom) t->dirty.bottom = r.bottom;
}
static int vk_factor(D3D11_BLEND b)                        /* Direct3D's number for a blend factor into Vulkan's */
{
    static const u8 to[20] = {0, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA,
        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
        VK_BLEND_FACTOR_ONE, 0, 0, VK_BLEND_FACTOR_CONSTANT_COLOR, VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR, VK_BLEND_FACTOR_SRC1_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR,
        VK_BLEND_FACTOR_SRC1_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA};
    return to[(int)b < 20 ? (int)b : 0];
}
/* A batch: gd_submit_ in ge_d3d.inc explains each rule, and the two must stay the same. */
static void vk_submit(const Raster *Q, struct VkTarget *g, int n)
{
    GdConst k = {{0}};
    k.m0[0] = Q->tex_on; k.m0[1] = Q->tfunc; k.m0[2] = Q->talpha; k.m0[3] = Q->tdouble;
    k.m1[0] = Q->fog_on; k.m1[1] = Q->atest_on; k.m1[2] = Q->afunc; k.m1[3] = Q->clear;
    k.m2[0] = Q->aref; k.m2[1] = Q->amask;
    if (!Q->clear && Q->stencil_on && (Q->szpass == 1 || Q->szpass == 2) && (Q->amaskw >> 24) != 255) { k.m2[2] = 1; k.m2[3] = Q->szpass == 2 ? Q->sref : 0; }
    for (int i = 0; i < 3; i++) { k.tenv[i] = Q->tenv[i] / 255.0f; k.fogc[i] = Q->fogc[i] / 255.0f; }
    k.ex[0] = (float)Q->uv_w;
    if (Q->tex_on && (Q->tex_vram || (Q->tex_rt && Q->depal == 2))) { k.fogc[3] = (float)Q->s; k.tenv[3] = 0.05f / (float)(Q->uv_w ? Q->uv_w : 1); }
    if (Q->tex_on && Q->tex_rt && Q->depal) { k.m3[0] = Q->depal; k.m3[1] = Q->dp_shift; k.m3[2] = Q->dp_mask; k.m3[3] = Q->dp_start | Q->tex_rt->fmt << 8; }
    memcpy(k.uvxf, Q->uvxf, sizeof k.uvxf);

    /* the program's numbers (the order: MODES in tools/make_vk_shaders.py) */
    VkKey key;
    memset(&key, 0, sizeof key);
    int tex = !Q->clear && Q->tex_on, atest = !Q->clear && Q->atest_on && Q->afunc != 1;     /* (1: always passes) */
    key.spec[0] = tex;
    if (tex) { key.spec[1] = Q->tfunc > 4 ? 4 : Q->tfunc; key.spec[2] = Q->talpha != 0; key.spec[3] = Q->tdouble != 0; key.spec[8] = (u8)k.m3[0]; key.spec[9] = k.fogc[3] > 0; }
    key.spec[4] = !Q->clear && Q->fog_on; key.spec[5] = atest; key.spec[6] = atest ? Q->afunc & 7 : 0; key.spec[7] = Q->clear != 0; key.spec[10] = k.m2[2] != 0;

    /* blending and masks */
    float bf[4] = {0, 0, 0, 0};
    key.fmt = VK_FORMAT_B8G8R8A8_UNORM; key.dst = VK_BLEND_FACTOR_ZERO; key.src = VK_BLEND_FACTOR_ONE;
    if (Q->clear) key.mask = (u8)((Q->clear_bits & 1 ? 7 : 0) | (Q->clear_bits & 2 ? 8 : 0));
    else key.mask = (u8)((((Q->rgbmask >> 16) & 255) != 255 ? 1 : 0) | (((Q->rgbmask >> 8) & 255) != 255 ? 2 : 0) | ((Q->rgbmask & 255) != 255 ? 4 : 0) | (k.m2[2] ? 8 : 0));
    if (Q->blend_on) {
        static const u8 ops[8] = {0, 1, 2, 3, 4, 4, 0, 0};      /* add, subtract, the other way round, min, max */
        int use_const = 0;
        key.blend = 1;
        key.src = (u8)vk_factor(gd_factor(Q->bsrc, 1, Q->fixa, Q->fixb, 0, &use_const));
        u32 cst = Q->fixa;
        int had = use_const;
        key.dst = (u8)vk_factor(gd_factor(Q->bdst, 0, Q->fixb, Q->fixa, Q->bsrc == 10, &use_const));
        if (!had && use_const) cst = Q->fixb;
        key.op = ops[Q->beq & 7];
        bf[0] = (cst & 255) / 255.0f; bf[1] = ((cst >> 8) & 255) / 255.0f; bf[2] = ((cst >> 16) & 255) / 255.0f; bf[3] = 1;
    }
    VkPipeline p = vk_pipe(&key);
    if (!p) return;

    /* textures: another target is read directly, the one being drawn from a copy */
    VkImageView v0 = VK_NULL_HANDLE, v1 = VK_NULL_HANDLE;
    if (Q->tex_on) {
        struct VkTarget *src = Q->tex_rt && Q->tex_rt->gd ? Q->tex_rt->gd->vk : NULL;
        if (src && src != g) {
            if (src->color.now != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) { vk_pass_end(); vk_pic_to(vk_c, &src->color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); }
            v0 = src->color.v;
        } else if (src) {
            if (src->stale) {
                RECT r = src->dirty;
                vk_pass_end();
                vk_pic_to(vk_c, &src->color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); vk_pic_to(vk_c, &src->snap, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkImageCopy ic = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {r.left, r.top, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {r.left, r.top, 0}, {(u32)(r.right - r.left), (u32)(r.bottom - r.top), 1}};
                vkCmdCopyImage(vk_c, src->color.i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, src->snap.i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
                vk_pic_to(vk_c, &src->snap, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                src->stale = 0;
            }
            v0 = src->snap.v;
            if (g_vk == 1) g_gd_snaps++;
        } else if (Q->gd_tex && ((GdTex *)Q->gd_tex)->vk) v0 = ((GdTex *)Q->gd_tex)->vk->pic.v;
    }
    if (k.m3[0] && Q->gd_pal && ((GdTex *)Q->gd_pal)->vk) v1 = ((GdTex *)Q->gd_pal)->vk->pic.v;
    int smp = (Q->tex_linear ? 1 : 0) | (Q->clamp_u ? 2 : 0) | (Q->clamp_v ? 4 : 0);
    if (Q->tex_rt) smp |= 6;
    if (k.m3[0]) smp &= ~1;

    vk_pass(g);
    if (p != vk_last_p) { vkCmdBindPipeline(vk_c, VK_PIPELINE_BIND_POINT_GRAPHICS, p); vk_last_p = p; }
    VkDescriptorSet s = vk_set(v0, v1, VK_NULL_HANDLE, vk_samp[smp]);
    if (s != vk_last_s) { vkCmdBindDescriptorSets(vk_c, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_pl, 0, 1, &s, 0, NULL); vk_last_s = s; }
    vkCmdPushConstants(vk_c, vk_pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof k, &k);

    /* depth and stencil (Direct3D counts both kinds of numbers from 1, Vulkan from 0) */
    int zt = Q->clear ? (Q->clear_bits & 4) != 0 : Q->ztest_on, zw = Q->clear ? zt : Q->ztest_on && Q->zwrite;
    vkCmdSetDepthTestEnable(vk_c, zt != 0); vkCmdSetDepthWriteEnable(vk_c, zw != 0);
    vkCmdSetDepthCompareOp(vk_c, Q->clear ? VK_COMPARE_OP_ALWAYS : (VkCompareOp)k_cmp[Q->zfunc & 7] - 1);
    int sf = 0, szf = 0, szp = 0, sc = VK_COMPARE_OP_ALWAYS, on = 0; u32 rd = 255, ref = 0;
    if (Q->clear && (Q->clear_bits & 2)) { float a = g_gb[0].a; on = 1; szp = D3D11_STENCIL_OP_REPLACE - 1; ref = (u32)(a < 0 ? 0 : a > 255 ? 255 : a); }
    else if (!Q->clear && Q->stencil_on) {
        on = 1; rd = (u8)Q->smask; ref = (u32)Q->sref; sc = (int)k_cmp[Q->sfunc & 7] - 1;
        sf = (int)k_sop[Q->sfail & 7] - 1; szf = (int)k_sop[Q->szfail & 7] - 1; szp = (int)k_sop[Q->szpass & 7] - 1;
    }
    vkCmdSetStencilTestEnable(vk_c, on != 0);
    vkCmdSetStencilOp(vk_c, VK_STENCIL_FACE_FRONT_AND_BACK, sf, szp, szf, sc);
    vkCmdSetStencilCompareMask(vk_c, VK_STENCIL_FACE_FRONT_AND_BACK, rd); vkCmdSetStencilWriteMask(vk_c, VK_STENCIL_FACE_FRONT_AND_BACK, 255);
    vkCmdSetStencilReference(vk_c, VK_STENCIL_FACE_FRONT_AND_BACK, ref);
    vkCmdSetBlendConstants(vk_c, bf);

    RECT r = {Q->sx0 < 0 ? 0 : Q->sx0, Q->sy0 < 0 ? 0 : Q->sy0, Q->sx1 + 1 > g->color.w ? g->color.w : Q->sx1 + 1, Q->sy1 + 1 > g->color.h ? g->color.h : Q->sy1 + 1};
    if (r.right > r.left && r.bottom > r.top) {
        VkRect2D box = {{r.left, r.top}, {(u32)(r.right - r.left), (u32)(r.bottom - r.top)}};
        VkBuffer b; VkDeviceSize off;
        memcpy(vk_take(&vk_l->verts, (VkDeviceSize)n * sizeof(GdVert), 16, &b, &off), g_gb, (size_t)n * sizeof(GdVert));
        vkCmdSetScissor(vk_c, 0, 1, &box);
        vkCmdBindVertexBuffers(vk_c, 0, 1, &b, &off);
        vkCmdDraw(vk_c, (u32)n, 1, 0, 0);
        vk_mark_dirty(g, r, g_gb, n);
    }
    if (g_vk == 1) { g_gd_batches++; g_gd_draws++; }
    vk_seen_draws++;
}

/* ------------------------------------------------------------------ the window */

static VkSurfaceKHR vk_surf; static VkSwapchainKHR vk_swap;
static struct { VkImage i; VkImageView v; VkSemaphore done; } vk_back[8]; static u32 vk_nback;
static int vk_sw, vk_sh, vk_no_window; static VkFormat vk_sf;
static void vk_swap_drop(int surface)
{
    vk_check(vkQueueWaitIdle(vk_q), "a new window size");
    for (u32 i = 0; i < vk_nback; i++) { vkDestroyImageView(vk_d, vk_back[i].v, NULL); vkDestroySemaphore(vk_d, vk_back[i].done, NULL); }
    vk_nback = 0;
    if (!surface) return;
    if (vk_swap) vkDestroySwapchainKHR(vk_d, vk_swap, NULL);
    if (vk_surf) vkDestroySurfaceKHR(vk_i, vk_surf, NULL);
    vk_swap = VK_NULL_HANDLE; vk_surf = VK_NULL_HANDLE; vk_sf = VK_FORMAT_UNDEFINED;
}
static int vk_swap_make(HWND hwnd)                         /* 1: there is one, 0: not now (the window is closed up), -1: never */
{
    VkSurfaceCapabilitiesKHR cap;
    if (!vk_surf) {
        VkWin32SurfaceCreateInfoKHR ci = {.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, .hinstance = GetModuleHandleA(NULL), .hwnd = hwnd};
        VkBool32 ok = 0;
        if (vkCreateWin32SurfaceKHR(vk_i, &ci, NULL, &vk_surf) < 0) { vk_surf = VK_NULL_HANDLE; return -1; }
        if (vkGetPhysicalDeviceSurfaceSupportKHR(vk_pd, vk_qf, vk_surf, &ok) < 0 || !ok) return -1;
        VkSurfaceFormatKHR f[64]; u32 n = 64;
        if (vkGetPhysicalDeviceSurfaceFormatsKHR(vk_pd, vk_surf, &n, f) < 0) return -1;
        for (u32 i = 0; i < n && !vk_sf; i++)
            if ((f[i].format == VK_FORMAT_B8G8R8A8_UNORM || f[i].format == VK_FORMAT_R8G8B8A8_UNORM) && f[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) vk_sf = f[i].format;
        if (!vk_sf) return -1;
    }
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk_pd, vk_surf, &cap) < 0) return -1;
    u32 w = cap.currentExtent.width, h = cap.currentExtent.height;
    if (w == 0xFFFFFFFFu) { RECT rc; GetClientRect(hwnd, &rc); w = (u32)rc.right; h = (u32)rc.bottom; }
    vk_swap_drop(0);
    if (!w || !h) { if (vk_swap) vkDestroySwapchainKHR(vk_d, vk_swap, NULL); vk_swap = VK_NULL_HANDLE; return 0; }
    /* like Direct3D's window: the newest picture, whole, without waiting for the screen (the game paces itself). Where that
       isn't on offer (Intel): one after the other, or with vsync=0 at once, which can tear */
    VkPresentModeKHR m[16], mode = VK_PRESENT_MODE_FIFO_KHR; u32 nm = 16;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(vk_pd, vk_surf, &nm, m) < 0) nm = 0;
    for (u32 i = 0; i < nm; i++) if (m[i] == VK_PRESENT_MODE_IMMEDIATE_KHR && !g_set.vsync) mode = m[i];
    for (u32 i = 0; i < nm; i++) if (m[i] == VK_PRESENT_MODE_MAILBOX_KHR) mode = m[i];
    u32 want = cap.minImageCount < 3 ? 3 : cap.minImageCount;
    if (cap.maxImageCount && want > cap.maxImageCount) want = cap.maxImageCount;
    VkSwapchainKHR old = vk_swap;
    VkSwapchainCreateInfoKHR ci = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = vk_surf, .minImageCount = want, .imageFormat = vk_sf,
        .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageExtent = {w, h}, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .preTransform = cap.currentTransform, .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = mode, .clipped = VK_TRUE, .oldSwapchain = old};
    vk_swap = VK_NULL_HANDLE;
    VkResult r = vkCreateSwapchainKHR(vk_d, &ci, NULL, &vk_swap);
    if (old) vkDestroySwapchainKHR(vk_d, old, NULL);
    static int bad;
    if (r == VK_ERROR_DEVICE_LOST) vk_check(r, "the window");
    if (r < 0) { vk_swap = VK_NULL_HANDLE; rt_log("GE: Vulkan: no picture for the window (%d)", (int)r); return ++bad < 20 ? 0 : -1; }      /* (its size may just be changing) */
    bad = 0;
    VkImage im[8]; u32 n = 8;
    r = vkGetSwapchainImagesKHR(vk_d, vk_swap, &n, im);
    if (r < 0 || r > 0) return -1;                         /* (more than eight never happens) */
    for (u32 i = 0; i < n; i++) {
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = vk_sf,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vk_back[i].i = im[i];
        vk_check(vkCreateImageView(vk_d, &vi, NULL, &vk_back[i].v), "the window"); vk_check(vkCreateSemaphore(vk_d, &si, NULL, &vk_back[i].done), "the window");
    }
    vk_nback = n; vk_sw = (int)w; vk_sh = (int)h;
    rt_log("GE: Vulkan: window %ux%u, %u pictures, %s", w, h, n, mode == VK_PRESENT_MODE_MAILBOX_KHR ? "the newest one is shown (mailbox)" : mode == VK_PRESENT_MODE_FIFO_KHR ? "one after the other (FIFO)" : "shown at once (immediate)");
    return 1;
}
static void vk_quad(VkImageView v, const float c[12], const VkViewport *vp)
{
    VkKey k;
    memset(&k, 0, sizeof k);
    k.quad = 1; k.mask = 15; k.src = VK_BLEND_FACTOR_ONE; k.fmt = (u32)vk_sf;
    VkPipeline p = vk_pipe(&k);
    if (!p) return;
    VkDescriptorSet s = vk_set(v, VK_NULL_HANDLE, VK_NULL_HANDLE, vk_samp[1 | 6]);
    vkCmdBindPipeline(vk_c, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    vkCmdBindDescriptorSets(vk_c, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_pl, 0, 1, &s, 0, NULL);
    vkCmdPushConstants(vk_c, vk_pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48, c);
    vkCmdSetViewport(vk_c, 0, 1, vp);
    vkCmdDraw(vk_c, 4, 1, 0, 0);
}
/* F3, as gd_fps in ge_d3d.inc. The text is made before the window's pass begins; NULL: nothing to show. */
enum { VK_FW = 160, VK_FH = 44 };
static VkPic *vk_fps(void)
{
    static VkPic pic; static HDC dc; static u32 *px; static u64 since; static int n;
    u64 now = gd_now_us();
    n++;
    if (!since) since = now;
    int due = now - since >= 500000;
    double fps = due ? n * 1e6 / (double)(now - since) : 0;
    if (due) { since = now; n = 0; }
    if (!g_set.fps) return NULL;
    if (!pic.i) {
        BITMAPINFO bi = {{sizeof bi.bmiHeader, VK_FW, -VK_FH, 1, 32, BI_RGB}};
        dc = CreateCompatibleDC(NULL);
        HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
        if (!bm || !vk_pic_make(VK_FW, VK_FH, 1, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &pic)) { g_set.fps = 0; return NULL; }
        SelectObject(dc, bm);
        SelectObject(dc, CreateFontA(-30, 0, 0, 0, 600, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI"));
        SetTextColor(dc, RGB(120, 230, 120)); SetBkColor(dc, RGB(12, 16, 22));
        due = 1;
    }
    if (due) {
        char s[32]; RECT r = {0, 0, VK_FW, VK_FH};
        snprintf(s, sizeof s, fps > 0 ? " %.0f FPS" : " ... FPS", fps);
        ExtTextOutA(dc, 0, 1, ETO_OPAQUE, &r, s, (UINT)strlen(s), NULL);
        GdiFlush();
        D3D11_SUBRESOURCE_DATA sd = {px, VK_FW * 4, 0};
        vk_fill(vk_c, &pic, &sd);
    }
    return &pic;
}
static int vk_present(Target *t, HWND hwnd, int widescreen)
{
    struct VkTarget *g = t->gd ? t->gd->vk : NULL;
    if (!g || !hwnd || vk_no_window) return 0;
    RECT rc;
    GetClientRect(hwnd, &rc);
    u64 t0 = gd_now_us();
    u32 at = 0;
    for (int turn = 0; ; turn++) {
        VkResult r = VK_ERROR_OUT_OF_DATE_KHR;
        if (vk_swap && (rc.right <= 0 || rc.right == vk_sw) && (rc.bottom <= 0 || rc.bottom == vk_sh))
            r = vkAcquireNextImageKHR(vk_d, vk_swap, 1000000000ull, vk_l->got, VK_NULL_HANDLE, &at);
        if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) break;
        if (r == VK_TIMEOUT || r == VK_NOT_READY) return 1;                     /* the window takes nothing now: the next picture */
        if (r == VK_ERROR_SURFACE_LOST_KHR) { rt_log("GE: Vulkan: the window's surface was lost; making a new one"); vk_swap_drop(1); }
        else if (r != VK_ERROR_OUT_OF_DATE_KHR && r != VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) {
            if (r == VK_ERROR_DEVICE_LOST) vk_check(r, "the window");
            rt_log("GE: Vulkan: no picture from the window (%d)", (int)r);
            vk_no_window = 1;
        }
        int ok = vk_no_window || turn == 3 ? 0 : vk_swap_make(hwnd);
        if (ok < 0) vk_no_window = 1;
        if (vk_no_window) { rt_log("GE: Vulkan can't show pictures in this window; showing them the older way"); return 0; }
        if (!ok) { vk_kick(); return 1; }                                      /* closed up: draw on, show nothing */
    }
    vk_win_us += gd_now_us() - t0;
    int cw = vk_sw, ch = vk_sh, dw = cw, dh = ch, s = t->s;
    double aspect = widescreen ? 16.0 / 9.0 : 480.0 / 272.0;
    if ((double)cw / ch > aspect) dw = (int)(ch * aspect); else dh = (int)(cw / aspect);
    float vis_w = (float)((t->w >= 480 ? 480 : t->w) * s), vis_h = (float)((t->h >= 272 ? 272 : t->h) * s), W = (float)g->color.w, H = (float)g->color.h;
    float c[12] = {-(float)dw / cw, (float)dh / ch, 2.0f * dw / cw, 2.0f * dh / ch, vis_w / W, vis_h / H, 0, 0,
                   1.0f / W, 1.0f / H, vis_h / dh > 1 ? vis_h / dh : 1, g_set.edges ? 1.0f : 0.0f};
    vk_pass_end();
    VkPic *fps = vk_fps();
    vk_pic_to(vk_c, &g->color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk_barrier(vk_c, vk_back[at].i, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = vk_back[at].v, .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = {{{0, 0, 0, 1}}}};
    VkRect2D all = {{0, 0}, {(u32)cw, (u32)ch}};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = all, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(vk_c, &ri);
    vkCmdSetScissor(vk_c, 0, 1, &all);
    VkViewport vp = {0, (float)ch, (float)cw, -(float)ch, 0, 1};
    vk_quad(g->color.v, c, &vp);
    if (fps) {
        float k = ch / 1080.0f < 0.5f ? 0.5f : ch / 1080.0f, c2[12] = {-1, 1, 2, 2, 1, 1, 0, 0, 1.0f / VK_FW, 1.0f / VK_FH, 1, 0};
        VkViewport v2 = {12 * k, 12 * k + VK_FH * k, VK_FW * k, -VK_FH * k, 0, 1};
        vk_quad(fps->v, c2, &v2);
    }
    vkCmdEndRendering(vk_c);
    vk_barrier(vk_c, vk_back[at].i, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    vk_kick_with(vk_l->got, vk_back[at].done);
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &vk_back[at].done, .swapchainCount = 1, .pSwapchains = &vk_swap, .pImageIndices = &at};
    VkResult r = vkQueuePresentKHR(vk_q, &pi);
    if (r == VK_ERROR_DEVICE_LOST) vk_check(r, "the window");      /* (a new size: the next picture sees to it) */
    static int told;
    if (r < 0 && r != VK_ERROR_OUT_OF_DATE_KHR && told++ < 5) rt_log("GE: Vulkan: the window did not take a picture (%d)", (int)r);
    vk_open();
    g_gd_present_us += gd_now_us() - t0;
    return 1;
}

/* ------------------------------------------------------------------ the start */

static int vk_no(const char *why)
{
    if (vk_d && vkDestroyDevice) vkDestroyDevice(vk_d, NULL);      /* (with all that was made on it) */
    vk_d = NULL;
    rt_log("GE: Vulkan can't draw here: %s. Direct3D 11 draws.", why);
    return 0;
}
static int vk_parts(void)                                  /* everything that stays */
{
    static const struct { const uint32_t *p; size_t n; } code[4] = {{vk_code_draw_vs, sizeof vk_code_draw_vs}, {vk_code_draw_ps, sizeof vk_code_draw_ps},
        {vk_code_blit_vs, sizeof vk_code_blit_vs}, {vk_code_blit_ps, sizeof vk_code_blit_ps}};
    for (int i = 0; i < 4; i++) {
        VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = code[i].n, .pCode = code[i].p};
        if (vkCreateShaderModule(vk_d, &ci, NULL, &vk_mod[i]) < 0) return 0;
    }
    VkDescriptorSetLayoutBinding b[4] = {{0}};
    for (int i = 0; i < 4; i++) {
        b[i].binding = i < 3 ? 10 + (u32)i : 20; b[i].descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER;
        b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 4, .pBindings = b};
    if (vkCreateDescriptorSetLayout(vk_d, &li, NULL, &vk_dsl) < 0) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GdConst)};     /* 128 bytes: every card has room for that */
    VkPipelineLayoutCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &vk_dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkPipelineCacheCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    if (vkCreatePipelineLayout(vk_d, &pi, NULL, &vk_pl) < 0 || vkCreatePipelineCache(vk_d, &ci, NULL, &vk_pc) < 0) return 0;
    for (int i = 0; i < 8; i++) {                          /* the same eight as g_samp */
        float an = (float)(g_set.aniso < 1 ? 1 : g_set.aniso);
        if (an > vk_lim.maxSamplerAnisotropy) an = vk_lim.maxSamplerAnisotropy;
        VkSamplerCreateInfo s = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = i & 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, .minFilter = i & 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
            .mipmapMode = i & 1 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = i & 2 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .addressModeV = i & 4 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .anisotropyEnable = (i & 1) && an > 1, .maxAnisotropy = an, .maxLod = 1000};
        if (vkCreateSampler(vk_d, &s, NULL, &vk_samp[i]) < 0) return 0;
    }
    for (int i = 0; i < VK_PORTIONS; i++) {
        VkPortion *l = &vk_por[i];
        VkCommandPoolCreateInfo ci2 = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = vk_qf};
        VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (vkCreateCommandPool(vk_d, &ci2, NULL, &l->pool) < 0 || vkCreateFence(vk_d, &fi, NULL, &l->fence) < 0 || vkCreateSemaphore(vk_d, &si, NULL, &l->got) < 0) return 0;
        VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = l->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        if (vkAllocateCommandBuffers(vk_d, &ai, &l->up) < 0 || vkAllocateCommandBuffers(vk_d, &ai, &l->main) < 0) return 0;
        VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2};
        if (vk_clock_bits && vkCreateQueryPool(vk_d, &qi, NULL, &l->clock) < 0) l->clock = NULL;
        l->verts.use = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT; l->verts.kind = 0; l->verts.chunk = 4u << 20;
        l->stage.use = VK_BUFFER_USAGE_TRANSFER_SRC_BIT; l->stage.kind = 1; l->stage.chunk = 16u << 20;
    }
    if (!vk_pic_make(1, 1, 1, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &vk_none)) return 0;
    vk_open();
    static const u32 clear;
    D3D11_SUBRESOURCE_DATA sd = {&clear, 4, 0};
    vk_fill(vk_l->up, &vk_none, &sd);
    return 1;
}
static int vk_start(int want)
{
    /* Intel chosen: the other card's driver isn't even loaded */
    if (want == 1 && !getenv("VK_LOADER_DRIVERS_SELECT")) SetEnvironmentVariableA("VK_LOADER_DRIVERS_SELECT", "*igvk*");
    HMODULE m = LoadLibraryA("vulkan-1.dll");
    PFN_vkGetInstanceProcAddr gip = m ? (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(m, "vkGetInstanceProcAddr") : NULL;
    if (!gip) return vk_no("it is not installed on this PC");
#define F(f) f = (PFN_##f)gip(VK_NULL_HANDLE, #f);
    VK_FIRST(F)
#undef F
    u32 ver = 0;
    if (!vkCreateInstance || !vkEnumerateInstanceVersion || vkEnumerateInstanceVersion(&ver) < 0 || ver < VK_API_VERSION_1_3) return vk_no("Vulkan on this PC is older than 1.3 (a newer graphics driver may help)");
    const char *iex[2] = {"VK_KHR_surface", "VK_KHR_win32_surface"}, *dex[1] = {"VK_KHR_swapchain"};
    VkApplicationInfo ai = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "PSP port", .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai, .enabledExtensionCount = 2, .ppEnabledExtensionNames = iex};
    if (vkCreateInstance(&ii, NULL, &vk_i) < 0) return vk_no("it did not start");
#define F(f) if (!(f = (PFN_##f)gip(vk_i, #f))) return vk_no("it lacks " #f);
    VK_INST(F)
#undef F
    VkPhysicalDevice pd[16]; u32 npd = 16;
    VkPhysicalDeviceProperties pr, bp;
    VkPhysicalDeviceDriverProperties bd = {0};
    int best = 0, old = 0;
    if (vkEnumeratePhysicalDevices(vk_i, &npd, pd) < 0) npd = 0;
    for (u32 i = 0; i < npd; i++) {
        VkPhysicalDeviceDriverProperties dp = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &dp};
        vkGetPhysicalDeviceProperties(pd[i], &pr);
        if (pr.apiVersion >= VK_API_VERSION_1_3) vkGetPhysicalDeviceProperties2(pd[i], &p2);
        u32 v = pr.driverVersion;
        char dv[40];
        if (pr.vendorID == 0x10DE) snprintf(dv, sizeof dv, "%u.%02u", v >> 22, v >> 14 & 255);      /* NVIDIA's own way of writing it */
        else if (pr.vendorID == 0x8086) snprintf(dv, sizeof dv, "%u.%u", v >> 14, v & 16383);
        else snprintf(dv, sizeof dv, "%u.%u.%u", v >> 22, v >> 12 & 1023, v & 4095);
        rt_log("GE: Vulkan sees %s (%04X:%04X, kind %d), Vulkan %u.%u.%u, driver %s %s %s", pr.deviceName, pr.vendorID, pr.deviceID, (int)pr.deviceType,
               pr.apiVersion >> 22 & 127, pr.apiVersion >> 12 & 1023, pr.apiVersion & 4095, dv, dp.driverName, dp.driverInfo);
        int fits = want == 1 ? pr.vendorID == 0x8086 : pr.vendorID == 0x10DE || pr.vendorID == 0x1002;
        /* Microsoft's Vulkan on top of Direct3D 12 carries the same card's number: not that one */
        if (!fits || pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU || dp.driverID == VK_DRIVER_ID_MESA_DOZEN || !strncmp(pr.deviceName, "Microsoft", 9)) continue;
        if (pr.apiVersion < VK_API_VERSION_1_3) { old = 1; continue; }
        int good = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
        if (good > best) { best = good; vk_pd = pd[i]; bp = pr; bd = dp; }
    }
    if (!best) return vk_no(old ? "the card's Vulkan is older than 1.3 (a newer graphics driver may help)" :
                            want == 1 ? "no Intel graphics chip that can do Vulkan was found" : "no NVIDIA or AMD card that can do Vulkan was found");
    vk_lim = bp.limits;
    vkGetPhysicalDeviceMemoryProperties(vk_pd, &vk_mp);
    VkPhysicalDeviceVulkan13Features f13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f13};
    vkGetPhysicalDeviceFeatures2(vk_pd, &f2);
    if (!f2.features.dualSrcBlend || !f2.features.depthClamp || !f2.features.samplerAnisotropy || !f13.dynamicRendering || !f13.synchronization2) return vk_no("the card lacks a part the game needs");
    VkPhysicalDeviceVulkan13Features g13 = {.sType = f13.sType, .dynamicRendering = VK_TRUE, .synchronization2 = VK_TRUE};
    VkPhysicalDeviceFeatures2 g2 = {.sType = f2.sType, .pNext = &g13};
    g2.features.dualSrcBlend = g2.features.depthClamp = g2.features.samplerAnisotropy = VK_TRUE;
    const VkFormat zk[2] = {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT};
    vk_zf = VK_FORMAT_UNDEFINED;
    for (int i = getenv("NATIVE_VK_D32") ? 1 : 0; i < 2 && !vk_zf; i++) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(vk_pd, zk[i], &fp);
        if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) && (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_DST_BIT)) vk_zf = zk[i];
    }
    VkQueueFamilyProperties qp[32]; u32 nq = 32; int q = -1;
    vkGetPhysicalDeviceQueueFamilyProperties(vk_pd, &nq, qp);
    for (u32 i = 0; i < nq && q < 0; i++) if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) q = (int)i;
    if (q < 0 || !vk_zf) return vk_no("the card can't draw this game");
    vk_qf = (u32)q; vk_clock_bits = (int)qp[q].timestampValidBits;
    float one = 1;
    VkDeviceQueueCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = vk_qf, .queueCount = 1, .pQueuePriorities = &one};
    VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &g2, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .enabledExtensionCount = 1, .ppEnabledExtensionNames = dex};
    if (vkCreateDevice(vk_pd, &di, NULL, &vk_d) < 0) return vk_no("the card did not start");
#define F(f) if (!(f = (PFN_##f)vkGetDeviceProcAddr(vk_d, #f))) return vk_no("it lacks " #f);
    VK_DEV(F)
#undef F
    vkGetDeviceQueue(vk_d, vk_qf, 0, &vk_q);
    if (getenv("NATIVE_VK_FAIL") || !vk_parts()) return vk_no("its programs or memory could not be set up");
    snprintf(g_card_name, sizeof g_card_name, "Vulkan, %s", bp.deviceName);
    rt_log("GE: drawing with Vulkan %u.%u on %s (%s %s; depth kind %d, queues %u, clock %d bits)", bp.apiVersion >> 22 & 127, bp.apiVersion >> 12 & 1023, bp.deviceName,
           bd.driverName, bd.driverInfo, (int)vk_zf, vk_qf, vk_clock_bits);
    return 1;
}
/* 0: Direct3D 11 draws, 1: Vulkan does, 2: both (test runs) */
static int vk_init(void)
{
    const char *e = getenv("NATIVE_API");                  /* test runs */
    int api = e ? !strcmp(e, "both") ? 2 : !strcmp(e, "vulkan") : g_set.api;
    if (!api) return 0;
    int want = card_choice();
    if (!want) return vk_no("it needs a graphics card, and the processor was chosen");
    if (!getenv("NATIVE_GPU")) card_write("drawing");      /* as in card_device: stays in the file if this run ends badly */
    g_card = want;
    if (!vk_start(want)) { card_ended_well(); g_card = 0; return 0; }
    u32 c = 0xFFFFFFFFu;                                   /* CRC-32 of the programs' text */
    for (const char *p = g_gd_hlsl; *p; p++) { c ^= (u8)*p; for (int i = 0; i < 8; i++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
    if (~c != VK_CODE_SUM) rt_log("GE: Vulkan's programs are older than Direct3D's: run tools/make_vk_shaders.py");
    if (api == 1 && g_set.edges == 2) rt_log("GE: TAA is not there with Vulkan yet: smoothed edges instead");
    return api;
}

/* For the log, with either: how evenly the pictures come (called for each one shown). */
static void gd_pace(void)
{
    static u64 last, from; static u32 ms4[401]; static u32 n; static double sum, worst;      /* counted in quarters of a millisecond, up to 100 */
    u64 now = gd_now_us();
    if (last) {
        double ms = (double)(now - last) / 1000;
        int k = (int)(ms * 4);
        ms4[k > 400 ? 400 : k]++; n++; sum += ms;
        if (ms > worst) worst = ms;
    } else from = now;
    last = now;
    if (now - from < 10000000 || !n) return;
    u32 c = 0; int half = -1, most = 400;
    for (int k = 0; k <= 400; k++) { c += ms4[k]; if (half < 0 && c * 2 >= n) half = k; if ((u64)c * 100 >= (u64)n * 99) { most = k; break; } }
    char more[160] = "";
    if (g_vk) snprintf(more, sizeof more, "; the card worked %.2f ms a picture, waited for it %.2f, for the window %.2f", vk_busy_us / 1000 / n, (double)vk_wait_us / 1000 / n, (double)vk_win_us / 1000 / n);
    rt_log("frame times (%s, %s): %u pictures, mean %.2f ms, half under %.2f, 99%% under %.2f%s, worst %.1f%s", g_vk == 2 ? "both" : g_vk ? "Vulkan" : "Direct3D 11", card_word(g_card), n, sum / n,
           (half + 1) / 4.0, (most + 1) / 4.0, most == 400 ? " or more" : "", worst, more);
    memset(ms4, 0, sizeof ms4); n = 0; sum = worst = 0; vk_busy_us = 0; vk_wait_us = vk_win_us = 0; from = now;
}

/* NATIVE_API=both: whenever a picture is read, compare the two. The first pairs of big pictures are kept as native_vk_*.bmp. */
static void vk_compare(struct VkTarget *t, const u32 *px)
{
    static u64 pics, same; static double worst; static int kept; static u64 kept_at;
    int W = t->color.w, H = t->color.h;
    u32 *b = malloc((size_t)W * H * 4);
    if (!b) return;
    vk_target_download(t, b);
    u64 sum = 0, off = 0, alpha = 0, any = 0; int max = 0;
    for (size_t i = 0; i < (size_t)W * H; i++) {
        if (px[i] == b[i]) continue;
        int m = 0;
        for (int s = 0; s < 24; s += 8) { int d = abs((int)(px[i] >> s & 255) - (int)(b[i] >> s & 255)); sum += (u64)d; if (d > m) m = d; }
        any++; if (m > 8) off++; if (m > max) max = m; if (px[i] >> 24 != b[i] >> 24) alpha++;
    }
    double n = (double)W * H, mean = (double)sum / n / 3;
    pics++; if (!any) same++; if (mean > worst) worst = mean;
    if (any || pics % 64 == 0)
        rt_log("both: picture %llu, %dx%d: %.4f%% of the pixels differ, %.5f%% by more than 8 of 255, mean %.5f, most %d, alpha %.4f%% (so far %llu of %llu the same, worst mean %.5f; %u batches)", (unsigned long long)pics, W, H,
               100.0 * any / n, 100.0 * off / n, mean, max, 100.0 * alpha / n, (unsigned long long)same, (unsigned long long)pics, worst, vk_seen_draws);
    if (kept < 40 && W >= 960 && now_us() - kept_at > 1500000) {
        for (int i = 0; i < 2; i++) {
            char name[64]; u8 h[54] = {'B', 'M'}; u32 size = 54 + (u32)W * H * 4; s32 nh = -H;
            snprintf(name, sizeof name, "native_vk_%02d_%s.bmp", kept, i ? "vulkan" : "d3d11");
            memcpy(h + 2, &size, 4); h[10] = 54; h[14] = 40; memcpy(h + 18, &W, 4); memcpy(h + 22, &nh, 4); h[26] = 1; h[28] = 32;
            FILE *f = fopen(name, "wb");
            if (f) { fwrite(h, 1, 54, f); fwrite(i ? b : px, 4, (size_t)W * H, f); fclose(f); }
        }
        kept++; kept_at = now_us();
    }
    free(b);
}
