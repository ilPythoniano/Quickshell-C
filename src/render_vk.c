// render_vk: the Vulkan backend. libvulkan is dlopen'd; vk_init fails cleanly when there is no usable device.
//
// A frame is encoded on the CPU first: quads, a data buffer the shaders index, and passes in the order they
// run (a layer's pass before the one that composites it). Only then is it uploaded and recorded.
// Shaders read textures, quads and data by buffer address, which nothing bounds-checks: every texel range is
// clipped here. Data layouts are in the comments of shaders/.
#define VK_NO_PROTOTYPES
#include "render_int.h"
#include <dirent.h>
#include <dlfcn.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_wayland.h>

static const uint32_t spv_vert[] = {
#include "quad.vert.spv.h"
};
static const uint32_t spv_quad[] = {
#include "quad.frag.spv.h"
};
static const uint32_t spv_fx[] = {
#include "fx.frag.spv.h"
};

#define INSTANCE_FNS(X) X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceFeatures2) \
	X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties) X(CreateDevice) X(GetDeviceProcAddr) \
	X(EnumerateDeviceExtensionProperties)
#define DEVICE_FNS(X) X(DestroyDevice) X(DeviceWaitIdle) X(GetDeviceQueue) X(QueueSubmit2) X(AllocateMemory) X(FreeMemory) X(MapMemory) \
	X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(GetBufferDeviceAddress) \
	X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
	X(CreateShaderModule) X(DestroyShaderModule) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) \
	X(DestroyPipelineLayout) X(CreateGraphicsPipelines) X(DestroyPipeline) X(CreateDescriptorPool) X(DestroyDescriptorPool) \
	X(AllocateDescriptorSets) X(FreeDescriptorSets) X(UpdateDescriptorSets) X(CreateSemaphore) X(DestroySemaphore) X(WaitSemaphores) \
	X(GetSemaphoreCounterValue) X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) \
	X(CreateQueryPool) X(DestroyQueryPool) X(GetQueryPoolResults) X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier2) \
	X(CmdBeginRendering) X(CmdEndRendering) X(CmdSetViewport) X(CmdSetScissor) X(CmdBindPipeline) X(CmdBindDescriptorSets) \
	X(CmdPushConstants) X(CmdDraw) X(CmdCopyImageToBuffer) X(CmdResetQueryPool) X(CmdWriteTimestamp2)
// Only with a display: drawing offscreen needs no extensions.
#define INSTANCE_WSI(X) X(CreateWaylandSurfaceKHR) X(DestroySurfaceKHR) X(GetPhysicalDeviceWaylandPresentationSupportKHR) \
	X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR) \
	X(GetPhysicalDeviceSurfacePresentModesKHR)
#define DEVICE_WSI(X) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) X(QueueWaitIdle)
#define DECL(n) static PFN_vk##n vk##n;
INSTANCE_FNS(DECL)
DEVICE_FNS(DECL)
INSTANCE_WSI(DECL)
DEVICE_WSI(DECL)
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;

enum { BLOCK = 256, CHUNK_BLOCKS = 1024, SMALL_MAX = 64 << 10, MAX_IMGS = 64, SLOTS = 16, BUCKETS = 512 };
#define FORMAT VK_FORMAT_B8G8R8A8_UNORM // premultiplied, no sRGB conversion: blends like the CPU backend
#define KEEP_MS 5000.
#define TEX_BUDGET ((VkDeviceSize) 192 << 20)

typedef struct { VkBuffer b; VkDeviceMemory m; uint8_t* map; VkDeviceAddress addr; VkDeviceSize size; } Buf_;
typedef struct Chunk { struct Chunk* next; Buf_ buf; u64 used[CHUNK_BLOCKS / 64]; int live; } Chunk;
typedef struct { Chunk* chunk; int at, n; Buf_ own; } Mem; // blocks of a chunk, or a buffer of its own
typedef struct Ent { struct Ent* next; u64 id, serial; uint32_t gen; Mem m; double used; } Ent;
typedef struct { VkImage i; VkDeviceMemory m; VkImageView v; VkDescriptorSet set; int w, h, refs; u64 serial; double used; } Img;
// One submission. `acq` is signalled when the image it draws to is free, and reusable once `serial` is done.
typedef struct { VkCommandPool pool; VkCommandBuffer cb; Buf_ buf; VkSemaphore acq; u64 serial; } Slot;

typedef union { uint32_t u[4]; int32_t i[4]; float f[4]; } W4;
typedef struct { W4 a, b; } Quad;
typedef enum { PIPE_QUAD, PIPE_FX, PIPES } Pipe;
typedef struct { Pipe pipe; int first, n; Img *content, *shade; } Batch;
typedef struct {
	Img* dst;
	RectI r, area;  // device pixels the target holds, and those to redraw
	uint32_t clear; // premultiplied
	bool shown;     // dst belongs to a swapchain
	bool keep;      // what is outside `area` survives
	Vec(Batch) b;
} Pass;
typedef struct { VkDeviceAddress quads, data; int32_t org[2]; uint32_t size[2], clips; } Push;

enum { K_SOLID, K_RRECT, K_ARGB, K_A8, K_MAP, K_A8GRAD, K_BLUR, K_COMP };
enum { RR_AXIS = 1, RR_ROUND = 2, MAP_NEAREST = 1, MAP_A8 = 2, MAP_RR = 4, FX_COLOR = 1, FX_MASK = 2, FX_INVERT = 4, FX_SHADOW = 8, FX_SCALED = 16 };
#define NONE (~0u)

typedef struct { Img im; VkSemaphore drawn; RectI stale; bool used; } Frame; // stale: differs from the last display list
typedef struct { VkSwapchainKHR sc; const VkSurf* of; u64 serial; int w, h, n; Frame f[]; } Chain;
struct VkSurf {
	VkSurfaceKHR s; // NULL after vk_shutdown
	Chain* c;
	int w, h;
	int held; // image acquired but not presented because encoding failed, -1: none
	uint32_t images;
	VkCompositeAlphaFlagBitsKHR alpha;
	bool redo, dead; // redo: the swapchain no longer fits
};

static struct {
	void* lib;
	struct wl_display* dpy; // NULL: offscreen only
	bool regions;           // VK_KHR_incremental_present
	VkInstance inst;
	VkPhysicalDevice phys;
	VkPhysicalDeviceMemoryProperties mem;
	VkDevice dev;
	VkQueue queue;
	uint32_t family;
	float tick_ns; // 0: no timestamps
	bool lost;
	VkDescriptorSetLayout dsl;
	VkPipelineLayout layout;
	VkPipeline pipe[PIPES];
	VkDescriptorPool sets;
	VkQueryPool query;
	VkSemaphore sem; // timeline, counts submissions
	u64 serial;      // last submission
	Slot slot[SLOTS]; // made on demand
	int slots;
	Vec(VkSurf*) surfs;
	Vec(Chain*) old; // replaced swapchains, still in use
	Chunk* chunks;
	Ent* ent[BUCKETS];
	VkDeviceSize tex_bytes;
	Vec(Img*) imgs;
	Vec(struct { Mem m; u64 serial; }) dead;
	Buf_ readback;
	double encode_ms, gpu_ms;
} V;

static struct { // the frame being encoded
	Vec(Quad) q;
	Vec(W4) data;
	Vec(Pass) pass;
	Clips cl;
	float scale;
	double now;
	bool fail;
} F;

// ---- memory ----------------------------------------------------------------
static bool mem_alloc(VkMemoryRequirements rq, VkMemoryPropertyFlags need, VkMemoryPropertyFlags nice, bool addr, VkDeviceMemory* out) {
	VkMemoryAllocateFlagsInfo fl = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
	for (int pass = 0; pass < 2; pass++) {
		VkMemoryPropertyFlags want = pass ? need : need | nice;
		for (uint32_t i = 0; i < V.mem.memoryTypeCount; i++) {
			if (!(rq.memoryTypeBits >> i & 1) || (V.mem.memoryTypes[i].propertyFlags & want) != want) continue;
			VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, addr ? &fl : NULL, rq.size, i};
			if (vkAllocateMemory(V.dev, &ai, NULL, out) == VK_SUCCESS) return true;
		}
	}
	*out = VK_NULL_HANDLE;
	return false;
}
static void buf_kill(Buf_* b) { // unmaps too
	if (b->b) vkDestroyBuffer(V.dev, b->b, NULL);
	if (b->m) vkFreeMemory(V.dev, b->m, NULL);
	*b = (Buf_) {0};
}
static bool buf_make(Buf_* b, VkDeviceSize size, bool readback) {
	*b = (Buf_) {.size = size};
	VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
		.usage = readback ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT};
	VkMemoryRequirements rq;
	void* map;
	if (vkCreateBuffer(V.dev, &ci, NULL, &b->b) != VK_SUCCESS) return b->b = VK_NULL_HANDLE, false;
	vkGetBufferMemoryRequirements(V.dev, b->b, &rq);
	if (!mem_alloc(rq, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		readback ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, !readback, &b->m)
		|| vkBindBufferMemory(V.dev, b->b, b->m, 0) != VK_SUCCESS || vkMapMemory(V.dev, b->m, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS) return buf_kill(b), false;
	b->map = map;
	if (!readback) b->addr = vkGetBufferDeviceAddress(V.dev, &(VkBufferDeviceAddressInfo) {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b->b});
	return true;
}
static bool buf_fit(Buf_* b, VkDeviceSize size, bool readback) { // only while the GPU does not use it
	if (b->size >= size) return true;
	VkDeviceSize n = 64 << 10;
	while (n < size) n *= 2;
	buf_kill(b);
	return buf_make(b, n, readback);
}

static u64 done(void) {
	u64 v = 0;
	if (vkGetSemaphoreCounterValue(V.dev, V.sem, &v) != VK_SUCCESS) V.lost = true;
	return v;
}
static bool wait_for(u64 serial) {
	VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &V.sem, .pValues = &serial};
	if (vkWaitSemaphores(V.dev, &wi, 5000000000ull) == VK_SUCCESS) return true;
	V.lost = true;
	return false;
}

// ---- textures ----------------------------------------------------------------
static VkDeviceAddress mem_addr(const Mem* m) { return m->chunk ? m->chunk->buf.addr + (VkDeviceSize) m->at * BLOCK : m->own.addr; }
static uint8_t* mem_map(const Mem* m) { return m->chunk ? m->chunk->buf.map + m->at * BLOCK : m->own.map; }
static VkDeviceSize mem_size(const Mem* m) { return m->chunk ? (VkDeviceSize) m->n * BLOCK : m->own.size; }

static void chunk_mark(Chunk* c, int at, int n, bool on) {
	for (int i = at; i < at + n; i++) c->used[i / 64] = (c->used[i / 64] & ~(1ull << i % 64)) | (u64) on << i % 64;
	c->live += on ? n : -n;
}
static bool mem_get(Mem* m, size_t size) {
	*m = (Mem) {0};
	if (size > SMALL_MAX) return buf_make(&m->own, size, false);
	m->n = (int) ((size + BLOCK - 1) / BLOCK);
	for (Chunk* c = V.chunks; c; c = c->next) {
		if (CHUNK_BLOCKS - c->live < m->n) continue;
		for (int i = 0, run = 0; i < CHUNK_BLOCKS; i++) {
			if (c->used[i / 64] == ~0ull) { run = 0, i |= 63; continue; }
			run = c->used[i / 64] >> i % 64 & 1 ? 0 : run + 1;
			if (run < m->n) continue;
			m->chunk = c, m->at = i - run + 1;
			chunk_mark(c, m->at, m->n, true);
			return true;
		}
	}
	Chunk* c = xcalloc(1, sizeof(*c));
	if (!buf_make(&c->buf, CHUNK_BLOCKS * BLOCK, false)) return free(c), false;
	c->next = V.chunks, V.chunks = m->chunk = c;
	chunk_mark(c, 0, m->n, true);
	return true;
}
static void mem_drop(Mem* m) {
	Chunk* c = m->chunk;
	if (!c) { buf_kill(&m->own); return; }
	chunk_mark(c, m->at, m->n, false);
	if (c->live || (c == V.chunks && !c->next)) return; // keep the last one
	Chunk** p = &V.chunks;
	while (*p != c) p = &(*p)->next;
	*p = c->next;
	buf_kill(&c->buf);
	free(c);
}

static void ent_free(Ent** p) { // the memory goes once the GPU is done with it
	Ent* e = *p;
	*p = e->next;
	V.tex_bytes -= mem_size(&e->m);
	vec_grow(&V.dead, 1);
	V.dead.d[V.dead.n].m = e->m, V.dead.d[V.dead.n++].serial = e->serial;
	free(e);
}
static void tex_expire(double older_than) {
	for (int i = 0; i < BUCKETS; i++)
		for (Ent** p = &V.ent[i]; *p;) if ((*p)->used < older_than) ent_free(p); else p = &(*p)->next;
}
static void chain_kill(Chain* c) {
	for (int i = 0; i < c->n; i++) {
		if (c->f[i].im.v) vkDestroyImageView(V.dev, c->f[i].im.v, NULL);
		if (c->f[i].drawn) vkDestroySemaphore(V.dev, c->f[i].drawn, NULL);
	}
	vkDestroySwapchainKHR(V.dev, c->sc, NULL);
	free(c);
}
static void collect(void) {
	u64 ids[64], now = done();
	for (int n; (n = tex_dead_take(ids, LEN(ids))) > 0;)
		for (int i = 0; i < n; i++)
			for (Ent** p = &V.ent[ids[i] % BUCKETS]; *p; p = &(*p)->next) if ((*p)->id == ids[i]) { ent_free(p); break; }
	int k = 0;
	for (int i = 0; i < V.dead.n; i++)
		if (V.dead.d[i].serial <= now) mem_drop(&V.dead.d[i].m); else V.dead.d[k++] = V.dead.d[i];
	V.dead.n = k;
	for (int i = V.old.n - 1; i >= 0; i--)
		if (V.old.d[i]->serial <= now) {
			chain_kill(V.old.d[i]);
			vec_del(&V.old, i);
		}
}

typedef struct { VkDeviceAddress addr; uint32_t stride; } TexRef; // stride in words
static bool tex_use(const Tex* t, TexRef* o) {
	size_t row = t->fmt == TEX_A8 ? (size_t) t->w : (size_t) t->w * 4, stride = (row + 3) & ~(size_t) 3;
	Ent** p = &V.ent[t->id % BUCKETS];
	while (*p && (*p)->id != t->id) p = &(*p)->next;
	if (*p && (*p)->gen != t->gen) ent_free(p), p = &V.ent[t->id % BUCKETS]; // a frame in flight may read the old pixels
	Ent* e = *p && (*p)->id == t->id ? *p : NULL;
	if (!e) {
		Mem m;
		if (!mem_get(&m, stride * (size_t) t->h)) return F.fail = true, false;
		uint8_t* d = mem_map(&m);
		if (stride == (size_t) t->stride) memcpy(d, t->px, stride * (size_t) t->h);
		else for (int y = 0; y < t->h; y++) memcpy(d + (size_t) y * stride, t->px + (ptrdiff_t) y * t->stride, row);
		e = xmalloc(sizeof(*e));
		Ent** b = &V.ent[t->id % BUCKETS];
		*e = (Ent) {*b, t->id, 0, t->gen, m, 0};
		*b = e;
		V.tex_bytes += mem_size(&m);
	}
	e->used = F.now, e->serial = V.serial + 1;
	*o = (TexRef) {mem_addr(&e->m), (uint32_t) (stride / 4)};
	return true;
}

// ---- layer targets -------------------------------------------------------------
static void img_kill(Img* g) {
	if (g->set) vkFreeDescriptorSets(V.dev, V.sets, 1, &g->set);
	if (g->v) vkDestroyImageView(V.dev, g->v, NULL);
	if (g->i) vkDestroyImage(V.dev, g->i, NULL);
	if (g->m) vkFreeMemory(V.dev, g->m, NULL);
	free(g);
}
static void imgs_expire(double older_than) {
	u64 now = done();
	for (int i = V.imgs.n - 1; i >= 0; i--) {
		Img* g = V.imgs.d[i];
		if (g->refs || g->used >= older_than || g->serial > now) continue;
		img_kill(g);
		vec_del(&V.imgs, i);
	}
}
static Img* img_make(int w, int h) {
	Img* g = xcalloc(1, sizeof(*g));
	g->w = w, g->h = h;
	VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = FORMAT, .extent = {(uint32_t) w, (uint32_t) h, 1},
		.mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
		.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
	VkMemoryRequirements rq;
	if (vkCreateImage(V.dev, &ci, NULL, &g->i) != VK_SUCCESS) goto fail;
	vkGetImageMemoryRequirements(V.dev, g->i, &rq);
	if (!mem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, false, &g->m) || vkBindImageMemory(V.dev, g->i, g->m, 0) != VK_SUCCESS) goto fail;
	VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g->i, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = FORMAT,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (vkCreateImageView(V.dev, &vi, NULL, &g->v) != VK_SUCCESS) goto fail;
	VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = V.sets, .descriptorSetCount = 1, .pSetLayouts = &V.dsl};
	if (vkAllocateDescriptorSets(V.dev, &ai, &g->set) != VK_SUCCESS) { g->set = VK_NULL_HANDLE; goto fail; }
	VkDescriptorImageInfo ii = {.imageView = g->v, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	vkUpdateDescriptorSets(V.dev, 1, &(VkWriteDescriptorSet) {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->set, .descriptorCount = 1,
		.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &ii}, 0, NULL);
	return g;
fail:
	img_kill(g);
	return NULL;
}
// A free target of at least that size, with one reference. Submissions run in order, so one that an earlier
// frame still reads can be reused: the barrier before its pass waits.
static Img* img_get(int w, int h) {
	Img* best = NULL;
	for (int i = 0; i < V.imgs.n; i++) {
		Img* g = V.imgs.d[i];
		if (g->refs || g->w < w || g->h < h || (long) g->w * g->h > 4L * (w + 64) * (h + 64)) continue;
		if (!best || (long) g->w * g->h < (long) best->w * best->h) best = g;
	}
	if (!best) {
		if (V.imgs.n >= MAX_IMGS) imgs_expire(F.now);
		if (V.imgs.n >= MAX_IMGS || w > 16384 || h > 16384 || !(best = img_make(MIN((w + 63) & ~63, 16384), MIN((h + 63) & ~63, 16384)))) return F.fail = true, NULL;
		vec_push(&V.imgs, best);
	}
	best->refs = 1, best->used = F.now, best->serial = V.serial + 1;
	return best;
}

// ---- encoding --------------------------------------------------------------------
static uint32_t put(W4 w) { vec_push(&F.data, w); return (uint32_t) F.data.n - 1; }
static W4 rect4(RectI r) { return (W4) {.i = {r.x, r.y, r.w, r.h}}; }
static uint32_t bits(float f) { return (W4) {.f = {f}}.u[0]; }
static uint32_t put_rr(const RR* o, int next) {
	uint32_t at = put((W4) {.f = {o->inv.a, o->inv.b, o->inv.c, o->inv.d}});
	put((W4) {.u = {bits(o->inv.tx), bits(o->inv.ty), (o->axis ? RR_AXIS : 0) | (o->rounded ? RR_ROUND : 0), (uint32_t) next}});
	put((W4) {.f = {o->x0, o->y0, o->x1, o->y1}});
	put((W4) {.f = {o->rad[0], o->rad[1], o->rad[2], o->rad[3]}});
	return at;
}
static uint32_t put_map(const ImgMap* m, const Tex* t, TexRef x, Filter f, bool edges) {
	uint32_t at = put((W4) {.f = {m->t.a, m->t.b, m->t.c, m->t.d}});
	put((W4) {.u = {bits(m->t.tx), bits(m->t.ty), (uint32_t) x.addr, (uint32_t) (x.addr >> 32)}});
	put((W4) {.f = {m->u0, m->v0, m->u1, m->v1}});
	put((W4) {.u = {(uint32_t) t->w, (uint32_t) t->h, x.stride, (f == FILTER_NEAREST ? MAP_NEAREST : 0) | (t->fmt == TEX_A8 ? MAP_A8 : 0) | (edges ? MAP_RR : 0)}});
	if (edges) put_rr(&m->rr, -1);
	return at;
}
static uint32_t put_grad(const Grad* g, Mat dev) { // NONE when nothing can be drawn
	Mat m;
	if (!mat_invert(dev, &m)) return NONE;
	uint32_t at = put((W4) {.f = {m.a, m.b, m.c, m.d}});
	put((W4) {.u = {bits(m.tx), bits(m.ty), g->kind, (uint32_t) g->n}});
	put((W4) {.f = {g->x0, g->y0, g->x1, g->y1}});
	put((W4) {.f = {g->r0, g->r1}});
	for (int i = 0; i < g->n; i += 2) {
		const GradStop *a = &g->s[i], *b = &g->s[MIN(i + 1, g->n - 1)];
		put((W4) {.u = {bits(a->pos), premul(a->color), bits(b->pos), premul(b->color)}});
	}
	return at;
}

static void emit(Pass* p, Pipe pipe, RectI b, uint32_t kind, int clip, W4 args, Img* content, Img* shade) {
	if (ri_empty(b)) return;
	while (clip >= 0 && rr_covers(&F.cl.s.d[clip].rr, b)) clip = F.cl.s.d[clip].up;
	Batch* t = p->b.n ? &p->b.d[p->b.n - 1] : NULL;
	if (!t || t->pipe != pipe || t->content != content || t->shade != shade || t->first + t->n != F.q.n) {
		vec_push(&p->b, ((Batch) {pipe, F.q.n, 0, content, shade}));
		t = &p->b.d[p->b.n - 1];
		if (content) content->refs++;
		if (shade) shade->refs++;
	}
	t->n++;
	vec_push(&F.q, ((Quad) {{.u = {(uint32_t) (b.x & 0xffff) | (uint32_t) b.y << 16, (uint32_t) b.w | (uint32_t) b.h << 16, kind, (uint32_t) clip}}, args}));
}
static void quad(Pass* p, RectI b, uint32_t kind, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
	emit(p, PIPE_QUAD, b, kind, F.cl.top, (W4) {.u = {a0, a1, a2, a3}}, NULL, NULL);
}
static Pass pass_new(Img* dst, RectI r) { return (Pass) {.dst = dst, .r = r, .area = r}; }
static void pass_end(Pass* p) { // targets it read are free for the passes after it
	for (int i = 0; i < p->b.n; i++) {
		if (p->b.d[i].content) p->b.d[i].content->refs--;
		if (p->b.d[i].shade) p->b.d[i].shade->refs--;
	}
	vec_push(&F.pass, *p);
}

// Texels copied 1:1 with the texture's corner at (x, y). grad: index of a gradient that colours an A8 mask.
static void blit(Pass* p, RectI b, const Tex* t, int x, int y, uint32_t col, uint32_t grad) {
	TexRef r;
	b = ri_and(b, (RectI) {x, y, t->w, t->h});
	if (ri_empty(b) || !tex_use(t, &r)) return;
	int tx = b.x - x, ty = b.y - y;
	bool a8 = t->fmt == TEX_A8;
	VkDeviceAddress at = r.addr + ((VkDeviceSize) ty * r.stride + (VkDeviceSize) (a8 ? tx >> 2 : tx)) * 4;
	uint32_t kind = !a8 ? K_ARGB : grad != NONE ? K_A8GRAD : K_A8;
	quad(p, b, kind | (a8 ? (uint32_t) (tx & 3) << 16 : 0), kind == K_A8GRAD ? (col & 0xff000000) | grad : col, r.stride, (uint32_t) at, (uint32_t) (at >> 32));
}
static void draw_tex(Pass* p, const ImgMap* m, const Tex* t, Filter f, uint32_t col, bool mask) {
	TexRef r;
	RectI b = ri_and(m->b, F.cl.hard);
	if (ri_empty(b)) return;
	bool edges = !rr_covers(&m->rr, b);
	if (m->fetch && !edges && mask == (t->fmt == TEX_A8)) blit(p, b, t, m->ox, m->oy, col, NONE);
	else if (tex_use(t, &r)) quad(p, b, K_MAP, col, put_map(m, t, r, f, edges), mask, 0);
}

static void draw(Pass* p, const DList* l, const Cmd* c, float alpha) {
	Mat dev = mat_dev(F.scale, c->m);
	RectI b = ri_and(cmd_bounds(c, dev), F.cl.hard);
	if (ri_empty(b)) return;
	uint32_t grad = NONE, col = premul(mul_alpha(c->grad ? 0xffffffff : c->color, alpha));
	if (c->grad && (grad = put_grad(c->grad, dev)) == NONE) return;
	switch (c->op) {
	case C_RRECT: {
		RR o;
		if (!rr_make(&o, dev, c->r, c->u, c->rounded)) return;
		bool border = c->f > 0;
		if (!border && grad == NONE && rr_covers(&o, b)) { quad(p, b, K_SOLID, col, 0, 0, 0); return; }
		uint32_t at = put_rr(&o, -1);
		if (border) {
			RR in = rr_inset(&o, c->f * mat_scale(dev));
			put_rr(&in, -1);
		}
		quad(p, b, K_RRECT, col, border ? premul(mul_alpha(c->color2, alpha)) : 0, at, grad);
		return;
	}
	case C_IMAGE: case C_MASK: {
		ImgMap m;
		if (cmd_img(&m, c, dev)) draw_tex(p, &m, c->tex, (Filter) c->filter, col, c->op == C_MASK);
		return;
	}
	case C_GLYPHS: {
		const GlyphRun* g = c->run;
		bool direct = run_direct(g, dev);
		Mat rm = run_mat(g, c, dev);
		float ox = dev.a * c->u[0] + dev.c * c->u[1] + dev.tx, oy = dev.b * c->u[0] + dev.d * c->u[1] + dev.ty;
		for (int i = 0; i < g->n; i++) {
			const Tex* t = g->g[i].tex;
			ImgMap m;
			if (!t) continue;
			if (direct) blit(p, b, t, glyph_pos(ox, g->g[i].x), glyph_pos(oy, g->g[i].y), col, NONE);
			else if (img_map(&m, rm, t, (RectF) {0, 0, (float) t->w, (float) t->h}, (RectF) {g->g[i].x, g->g[i].y, (float) t->w, (float) t->h}))
				draw_tex(p, &m, t, FILTER_LINEAR, col, t->fmt == TEX_A8);
		}
		return;
	}
	case C_PATH: {
		RectI at;
		Tex* t = path_mask(l, c, dev, b, &at);
		if (t) blit(p, b, t, at.x, at.y, col, grad);
		tex_unref(t);
		return;
	}
	default: return;
	}
}

// Blurs what `src` holds of `from`, for the pixels of `want`; *got says which ones the result holds.
static Img* blur(Img* src, RectI from, const int r[3], RectI want, RectI* got) {
	static float k[2 * FX_MAX_SPREAD + 1], t[2 * FX_MAX_SPREAD + 1];
	int n = 1, spread = r[0] + r[1] + r[2];
	if (spread > FX_MAX_SPREAD) return F.fail = true, NULL;
	k[0] = 1;
	for (int i = 0; i < 3; i++) { // the three boxes as one kernel
		int w = 2 * r[i] + 1;
		for (int x = 0; x < n + w - 1; x++) {
			t[x] = 0;
			for (int j = MAX(0, x - w + 1); j <= MIN(x, n - 1); j++) t[x] += k[j] / (float) w;
		}
		n += w - 1;
		memcpy(k, t, (size_t) n * sizeof(float));
	}
	RectI v = ri_and(want, ri_grow(from, spread)), h = {v.x, from.y, v.w, from.h};
	h = ri_and(h, (RectI) {v.x, v.y - spread, v.w, v.h + 2 * spread});
	*got = v;
	if (ri_empty(v) || ri_empty(h)) return NULL;
	Img* in = src;
	for (int vert = 0; vert < 2; vert++) {
		uint32_t at = put(rect4(vert ? h : from));
		put((W4) {.i = {spread, vert}});
		for (int i = 0; i <= spread; i += 4) {
			W4 w = {0};
			for (int j = 0; j < 4 && i + j <= spread; j++) w.f[j] = k[spread + i + j];
			put(w);
		}
		RectI to = vert ? v : h;
		Img* out = img_get(to.w, to.h);
		if (!out) { if (vert) in->refs--; return NULL; }
		Pass p = pass_new(out, to);
		emit(&p, PIPE_FX, to, K_BLUR, -1, (W4) {.u = {0, at}}, in, in);
		pass_end(&p);
		if (vert) in->refs--;
		in = out;
	}
	return in;
}

static void run(Pass* p, const DList* l, int i, int end, float alpha);
static void layer(Pass* p, const DList* l, int i, int stop, const LayerInfo* li) {
	const Cmd* c = &l->c.d[i];
	const LayerFx* f = c->x >= 0 ? &l->fx.d[c->x] : NULL;
	const FxDev* d = &li->fx;
	RectI out = ri_and(fx_out(d, li->b), F.cl.hard), in = ri_and(fx_need(d, out), li->b), cr = in, sr = {0};
	if (ri_empty(out) || ri_empty(in)) return;
	Img *img = img_get(in.w, in.h), *con = img, *sh = NULL;
	if (!img) return;
	Pass q = pass_new(img, in);
	clips_push_target(&F.cl, in);
	run(&q, l, i + 1, stop, 1);
	clips_pop(&F.cl);
	bool drawn = q.b.n > 0;
	pass_end(&q);
	if (!drawn || F.fail) goto end;
	uint32_t flags = 0, map = 0;
	RectI mb = {0};
	if (d->mask) {
		ImgMap m;
		TexRef r;
		flags |= FX_MASK | (f->mask_inverted ? FX_INVERT : 0);
		if (img_map(&m, mat_dev(F.scale, c->m), f->mask, (RectF) {0, 0, (float) f->mask->w, (float) f->mask->h}, c->r) && tex_use(f->mask, &r))
			map = put_map(&m, f->mask, r, FILTER_LINEAR, false), mb = m.b;
	}
	if (d->shadow) { // cast by the masked, unblurred content
		Img* from = img;
		from->refs++;
		if (d->mask) {
			Img* m = img_get(in.w, in.h);
			if (!m) { from->refs--; goto end; }
			uint32_t at = put(rect4(in));
			put((W4) {0});
			put((W4) {.u = {flags, bits(1), 0, map}});
			put(rect4(mb));
			Pass t = pass_new(m, in);
			emit(&t, PIPE_FX, in, K_COMP, -1, (W4) {.u = {0, at}}, img, img);
			pass_end(&t);
			from->refs--;
			from = m;
		}
		if (d->sspread) sh = blur(from, in, d->sr, fx_shade(d, out), &sr), from->refs--;
		else sh = from, sr = in;
		if (!d->ss) sr.x += d->dx, sr.y += d->dy;
	}
	if (d->blur && d->spread && !(con = blur(img, in, d->r, out, &cr))) { // none of it in view; its shadow may be
		if (!sh || F.fail) goto end;
		con = img, cr = (RectI) {0};
	}
	flags |= (d->color ? FX_COLOR : 0) | (sh ? FX_SHADOW | (d->ss ? FX_SCALED : 0) : 0);
	uint32_t at = put(rect4(cr));
	put(rect4(sr));
	put((W4) {.u = {flags, bits(li->opacity), sh ? premul(mul_alpha(f->shadow_color, f->shadow_opacity)) : 0, map}});
	put(rect4(mb));
	if (d->color || flags & FX_SCALED) {
		uint32_t t = f->colorize_color;
		put((W4) {.f = {1 + f->contrast, 1 + f->saturation, f->colorize, f->brightness}});
		put((W4) {.f = {(float) (t >> 16 & 255) / 255, (float) (t >> 8 & 255) / 255, (float) (t & 255) / 255}});
	}
	if (flags & FX_SCALED) put((W4) {.f = {d->scx, d->scy, 1 / d->ss}}), put((W4) {.f = {d->scx + (float) d->dx, d->scy + (float) d->dy}});
	emit(p, PIPE_FX, ri_and(out, flags & FX_SCALED ? out : sh ? ri_or(cr, sr) : cr), K_COMP, F.cl.top, (W4) {.u = {0, at}}, con, sh ? sh : con);
end:
	if (con && con != img) con->refs--;
	if (sh) sh->refs--;
	img->refs--;
}

static void run(Pass* p, const DList* l, int i, int end, float alpha) {
	int depth = 0;
	for (; i < end && !F.fail; i++) {
		const Cmd* c = &l->c.d[i];
		if (c->op == C_CLIP) clips_push(&F.cl, c, F.scale), depth++;
		else if (c->op == C_POP_CLIP) clips_pop(&F.cl), depth--;
		else if (c->op == C_LAYER) {
			LayerInfo li = layer_info(l, i, F.scale);
			int stop = c->link ? c->link : end;
			if (li.plain || li.single) { // no need for a target
				int top = F.cl.top;
				clips_push_target(&F.cl, ri_and(li.b, F.cl.hard));
				F.cl.top = top;
				if (li.opacity > 0 && !ri_empty(F.cl.hard)) run(p, l, i + 1, stop, alpha * li.opacity);
				clips_pop(&F.cl);
			} else if (li.opacity > 0) layer(p, l, i, stop, &li);
			i = stop;
		} else if (c->op != C_POP_LAYER) draw(p, l, c, alpha);
	}
	while (depth-- > 0) clips_pop(&F.cl); // clips left open
}

static void frame_begin(float scale) {
	collect();
	for (int i = 0; i < F.pass.n; i++) vec_free(&F.pass.d[i].b);
	F.q.n = F.data.n = F.pass.n = 0;
	F.scale = scale, F.now = now_ms(), F.fail = false;
}

// ---- submission ------------------------------------------------------------------
static void barrier(VkCommandBuffer cb, VkImage i, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
	VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa, .dstStageMask = ds, .dstAccessMask = da,
		.oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = i, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	vkCmdPipelineBarrier2(cb, &(VkDependencyInfo) {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
}

static void record_pass(VkCommandBuffer cb, const Pass* p, Push pc) {
	const VkPipelineStageFlags2 frag = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, color = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	const VkAccessFlags2 rw = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
	VkExtent2D ext = {(uint32_t) p->r.w, (uint32_t) p->r.h};
	VkRect2D area = {{p->area.x - p->r.x, p->area.y - p->r.y}, {(uint32_t) p->area.w, (uint32_t) p->area.h}};
	barrier(cb, p->dst->i, p->keep ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		frag | color | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, color, rw);
	VkRenderingAttachmentInfo at = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = p->dst->v, .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
	for (int i = 0; i < 4; i++) at.clearValue.color.float32[i] = (float) (p->clear >> (i == 3 ? 24 : 16 - 8 * i) & 255) / 255;
	vkCmdBeginRendering(cb, &(VkRenderingInfo) {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = area, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &at});
	vkCmdSetViewport(cb, 0, 1, &(VkViewport) {0, 0, (float) ext.width, (float) ext.height, 0, 1});
	vkCmdSetScissor(cb, 0, 1, &area);
	pc.org[0] = p->r.x, pc.org[1] = p->r.y, pc.size[0] = ext.width, pc.size[1] = ext.height;
	vkCmdPushConstants(cb, V.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
	for (int i = 0, bound = -1; i < p->b.n; i++) {
		const Batch* b = &p->b.d[i];
		if (bound != (int) b->pipe) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, V.pipe[bound = (int) b->pipe]);
		if (b->content) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, V.layout, 0, 2, (VkDescriptorSet[]) {b->content->set, b->shade->set}, 0, NULL);
		vkCmdDraw(cb, 4, (uint32_t) b->n, 0, (uint32_t) b->first);
	}
	vkCmdEndRendering(cb);
	if (p->shown) barrier(cb, p->dst->i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, color, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
	else barrier(cb, p->dst->i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		color, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, frag, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static VkSemaphore sem_make(void) {
	VkSemaphore s = VK_NULL_HANDLE;
	return vkCreateSemaphore(V.dev, &(VkSemaphoreCreateInfo) {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}, NULL, &s) == VK_SUCCESS ? s : VK_NULL_HANDLE;
}
static void slot_kill(Slot* s) {
	buf_kill(&s->buf);
	if (s->pool) vkDestroyCommandPool(V.dev, s->pool, NULL);
	if (s->acq) vkDestroySemaphore(V.dev, s->acq, NULL);
	*s = (Slot) {0};
}
static Slot* slot_get(void) { // one the GPU is done with, NULL when it is far behind
	u64 now = done();
	if (V.lost) return NULL;
	for (int i = 0; i < V.slots; i++) if (V.slot[i].serial <= now) return &V.slot[i];
	if (V.slots == SLOTS) return NULL;
	Slot* s = &V.slot[V.slots];
	if (vkCreateCommandPool(V.dev, &(VkCommandPoolCreateInfo) {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = V.family}, NULL, &s->pool) != VK_SUCCESS
		|| vkAllocateCommandBuffers(V.dev, &(VkCommandBufferAllocateInfo) {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = s->pool, .commandBufferCount = 1}, &s->cb) != VK_SUCCESS
		|| (V.dpy && !(s->acq = sem_make()))) return slot_kill(s), NULL;
	V.slots++;
	return s;
}

// Uploads the encoded frame and records its passes. The caller adds what follows them, then calls submit.
static bool record(Slot* s) {
	size_t qn = (size_t) F.q.n * sizeof(Quad), clips = (size_t) F.data.n;
	for (int i = 0; i < F.cl.s.n; i++) put_rr(&F.cl.s.d[i].rr, F.cl.s.d[i].up);
	size_t dn = (size_t) F.data.n * sizeof(W4);
	if (clips >= 1 << 24 || !buf_fit(&s->buf, qn + dn + 16, false)) return false; // 24 bits: gradient indices
	if (qn) memcpy(s->buf.map, F.q.d, qn);
	if (dn) memcpy(s->buf.map + qn, F.data.d, dn);
	if (vkResetCommandPool(V.dev, s->pool, 0) != VK_SUCCESS || vkBeginCommandBuffer(s->cb, &(VkCommandBufferBeginInfo) {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT}) != VK_SUCCESS) return false;
	if (V.tick_ns > 0) {
		uint32_t q = (uint32_t) (s - V.slot) * 2;
		vkCmdResetQueryPool(s->cb, V.query, q, 2);
		vkCmdWriteTimestamp2(s->cb, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, V.query, q);
	}
	for (int i = 0; i < F.pass.n; i++) record_pass(s->cb, &F.pass.d[i], (Push) {s->buf.addr, s->buf.addr + qn, .clips = (uint32_t) clips});
	if (V.tick_ns > 0) vkCmdWriteTimestamp2(s->cb, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, V.query, (uint32_t) (s - V.slot) * 2 + 1);
	return true;
}
// cb may be NULL, to only wait. `wait` and `drawn` are for presentation.
static bool submit(Slot* s, VkCommandBuffer cb, VkSemaphore wait, VkSemaphore drawn) {
	VkCommandBufferSubmitInfo ci = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
	VkSemaphoreSubmitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = wait, .stageMask = cb ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
	VkSemaphoreSubmitInfo si[] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = V.sem, .value = V.serial + 1, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT},
		{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = drawn, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT}};
	VkSubmitInfo2 su = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = wait != VK_NULL_HANDLE, .pWaitSemaphoreInfos = &wi,
		.commandBufferInfoCount = cb != NULL, .pCommandBufferInfos = &ci, .signalSemaphoreInfoCount = drawn ? 2 : 1, .pSignalSemaphoreInfos = si};
	if (vkQueueSubmit2(V.queue, 1, &su, VK_NULL_HANDLE) != VK_SUCCESS) return V.lost = true, false;
	s->serial = ++V.serial;
	return true;
}

Tex* vk_render_tex(const DList* l, int w, int h, float scale) {
	if (!V.dev || V.lost || w <= 0 || h <= 0) return NULL;
	double t0 = now_ms();
	RectI all = {0, 0, w, h};
	size_t row = (size_t) w * 4;
	frame_begin(scale);
	Img* dst = img_get(w, h);
	if (!dst || !buf_fit(&V.readback, row * (size_t) h, true)) { if (dst) dst->refs--; return NULL; }
	Pass p = pass_new(dst, all);
	clips_reset(&F.cl, all);
	run(&p, l, 0, l->c.n, 1);
	pass_end(&p);
	dst->refs--;
	Slot* s = F.fail ? NULL : slot_get();
	if (!s || !record(s)) return NULL;
	barrier(s->cb, dst->i, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
		VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
	vkCmdCopyImageToBuffer(s->cb, dst->i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, V.readback.b, 1,
		&(VkBufferImageCopy) {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {(uint32_t) w, (uint32_t) h, 1}});
	VkMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
		.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
	vkCmdPipelineBarrier2(s->cb, &(VkDependencyInfo) {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb});
	if (vkEndCommandBuffer(s->cb) != VK_SUCCESS || !submit(s, s->cb, VK_NULL_HANDLE, VK_NULL_HANDLE)) return NULL;
	V.encode_ms = now_ms() - t0;
	if (!wait_for(V.serial)) return NULL;
	u64 t[2];
	V.gpu_ms = V.tick_ns > 0 && vkGetQueryPoolResults(V.dev, V.query, (uint32_t) (s - V.slot) * 2, 2, sizeof(t), t, sizeof(*t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS
		? (double) (t[1] - t[0]) * (double) V.tick_ns / 1e6 : -1;
	Tex* o = tex_new(w, h, TEX_ARGB);
	if (o) for (int y = 0; y < h; y++) memcpy(o->px + (ptrdiff_t) y * o->stride, V.readback.map + (size_t) y * row, row);
	return o;
}
void vk_times(double* encode_ms, double* gpu_ms) { *encode_ms = V.encode_ms, *gpu_ms = V.gpu_ms; }

void vk_trim(void) {
	if (!V.dev) return;
	double now = now_ms();
	tex_expire(now - KEEP_MS);
	if (V.tex_bytes > TEX_BUDGET) tex_expire(F.now); // all but the last frame's
	imgs_expire(now - KEEP_MS);
	collect();
}

// ---- setup -----------------------------------------------------------------------
static bool pick_device(void) {
	VkPhysicalDevice d[16];
	uint32_t n = LEN(d);
	int best = 0;
	VkResult r = vkEnumeratePhysicalDevices(V.inst, &n, d);
	if (r != VK_SUCCESS && r != VK_INCOMPLETE) return false;
	for (uint32_t i = 0; i < n; i++) {
		VkPhysicalDeviceProperties p;
		vkGetPhysicalDeviceProperties(d[i], &p);
		// The compositor usually runs on the integrated GPU, and it costs the least power.
		int rank = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2
			: p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU ? 1 : 0;
		if (rank <= best || p.apiVersion < VK_API_VERSION_1_3) continue;
		VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
		VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &f13};
		vkGetPhysicalDeviceFeatures2(d[i], &(VkPhysicalDeviceFeatures2) {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12});
		if (!f13.dynamicRendering || !f13.synchronization2 || !f12.timelineSemaphore || !f12.bufferDeviceAddress) continue;
		VkQueueFamilyProperties q[16];
		uint32_t nq = LEN(q), k = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(d[i], &nq, q);
		while (k < nq && (!(q[k].queueFlags & VK_QUEUE_GRAPHICS_BIT) || (V.dpy && !vkGetPhysicalDeviceWaylandPresentationSupportKHR(d[i], k, V.dpy)))) k++;
		if (k == nq) continue;
		best = rank, V.phys = d[i], V.family = k;
		V.tick_ns = q[k].timestampValidBits ? p.limits.timestampPeriod : 0;
		dbg("vulkan: %s", p.deviceName);
	}
	return best > 0;
}
static VkShaderModule shader(const uint32_t* code, size_t size) {
	VkShaderModule m = VK_NULL_HANDLE;
	vkCreateShaderModule(V.dev, &(VkShaderModuleCreateInfo) {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code}, NULL, &m);
	return m;
}
static bool make_pipes(void) {
	VkShaderModule vert = shader(spv_vert, sizeof(spv_vert)), frag[PIPES] = {shader(spv_quad, sizeof(spv_quad)), shader(spv_fx, sizeof(spv_fx))};
	VkPipelineVertexInputStateCreateInfo in = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	VkPipelineInputAssemblyStateCreateInfo as = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
	VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
	VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
	VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
	VkPipelineColorBlendAttachmentState over = {true, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
		VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 15};
	VkPipelineColorBlendStateCreateInfo bl = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &over};
	VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2,
		.pDynamicStates = (VkDynamicState[]) {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR}};
	VkPipelineRenderingCreateInfo rd = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = (VkFormat[]) {FORMAT}};
	bool ok = vert && frag[0] && frag[1];
	for (int i = 0; i < PIPES && ok; i++) {
		VkPipelineShaderStageCreateInfo st[] = {
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main"},
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag[i], .pName = "main"}};
		VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rd, .stageCount = 2, .pStages = st, .pVertexInputState = &in,
			.pInputAssemblyState = &as, .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &bl,
			.pDynamicState = &dy, .layout = V.layout};
		ok = vkCreateGraphicsPipelines(V.dev, VK_NULL_HANDLE, 1, &ci, NULL, &V.pipe[i]) == VK_SUCCESS;
	}
	vkDestroyShaderModule(V.dev, vert, NULL);
	for (int i = 0; i < PIPES; i++) vkDestroyShaderModule(V.dev, frag[i], NULL);
	return ok;
}
static bool device_has(const char* ext) {
	VkExtensionProperties* e = NULL;
	uint32_t n = 0;
	bool has = false;
	if (vkEnumerateDeviceExtensionProperties(V.phys, NULL, &n, NULL) != VK_SUCCESS || !n) return false;
	e = xcalloc(n, sizeof(*e));
	if (vkEnumerateDeviceExtensionProperties(V.phys, NULL, &n, e) == VK_SUCCESS)
		for (uint32_t i = 0; i < n && !has; i++) has = !strcmp(e[i].extensionName, ext);
	free(e);
	return has;
}

// The loader opens every installed driver to ask it for devices, and each costs megabytes. When the kernel
// drivers of all the GPUs here are known, only the matching libraries are opened and handed to the loader
// directly (VK_LUNARG_direct_driver_loading; no environment variable that child processes would inherit).
enum { DRIVERS = 4 };
static void* drv[DRIVERS]; // like the loader, never closed once used
static int own_drivers(VkDirectDriverLoadingInfoLUNARG* o) { // 0: let the loader search
	static const struct { const char *kernel, *lib; } known[] = {{"i915", "libvulkan_intel.so"}, {"xe", "libvulkan_intel.so"},
		{"amdgpu", "libvulkan_radeon.so"}, {"nouveau", "libvulkan_nouveau.so"}};
	static const char* const user[] = {"VK_DRIVER_FILES", "VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES", "VK_LOADER_DRIVERS_SELECT", "VK_LOADER_DRIVERS_DISABLE"};
	for (int i = 0; i < LEN(user); i++) if (getenv(user[i])) return 0;
	DIR* d = opendir("/sys/class/drm");
	if (!d) return 0;
	bool use[LEN(known)] = {0}, all = true;
	for (struct dirent* e; all && (e = readdir(d));) {
		if (strncmp(e->d_name, "renderD", 7)) continue;
		char path[300], to[300];
		snprintf(path, sizeof(path), "/sys/class/drm/%s/device/driver", e->d_name);
		ssize_t n = readlink(path, to, sizeof(to) - 1);
		to[MAX(n, 0)] = 0;
		const char* name = strrchr(to, '/');
		all = false;
		for (int i = 0; name && i < LEN(known) && !all; i++)
			if (!strcmp(name + 1, known[i].kernel)) all = use[i] = true;
	}
	closedir(d);
	if (use[0]) use[1] = false; // the same library
	int n = 0;
	for (int i = 0; all && i < LEN(known); i++) {
		if (!use[i]) continue;
		void* f = NULL;
		if (!drv[n] && !(drv[n] = dlopen(known[i].lib, RTLD_NOW | RTLD_LOCAL))) return 0;
		if (!(f = dlsym(drv[n], "vk_icdGetInstanceProcAddr"))) return 0;
		o[n] = (VkDirectDriverLoadingInfoLUNARG) {VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_INFO_LUNARG};
		*(void**) &o[n++].pfnGetInstanceProcAddr = f;
	}
	return all ? n : 0;
}
#define LOAD_I(n) if (!(vk##n = (PFN_vk##n) vkGetInstanceProcAddr(V.inst, "vk" #n))) return false;
#define LOAD_D(n) if (!(vk##n = (PFN_vk##n) vkGetDeviceProcAddr(V.dev, "vk" #n))) return false;
static bool open_instance(const VkDirectDriverLoadingInfoLUNARG* only, int n) {
	PFN_vkCreateInstance create = (PFN_vkCreateInstance) vkGetInstanceProcAddr(NULL, "vkCreateInstance");
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "quickshell", .apiVersion = VK_API_VERSION_1_3};
	VkDirectDriverLoadingListLUNARG list = {VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_LIST_LUNARG, .mode = VK_DIRECT_DRIVER_LOADING_MODE_EXCLUSIVE_LUNARG, .driverCount = (uint32_t) n, .pDrivers = only};
	const char* ext[3];
	uint32_t ne = 0;
	if (V.dpy) ext[ne++] = VK_KHR_SURFACE_EXTENSION_NAME, ext[ne++] = VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
	if (n) ext[ne++] = VK_LUNARG_DIRECT_DRIVER_LOADING_EXTENSION_NAME;
	VkInstanceCreateInfo ci = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, n ? &list : NULL, .pApplicationInfo = &app, .enabledExtensionCount = ne, .ppEnabledExtensionNames = ext};
	if (!create || create(&ci, NULL, &V.inst) != VK_SUCCESS) return V.inst = NULL, false;
	INSTANCE_FNS(LOAD_I)
	if (V.dpy) { INSTANCE_WSI(LOAD_I) }
	return pick_device();
}
static bool start(void) {
	if (!V.lib && !(V.lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL))) return false;
	*(void**) &vkGetInstanceProcAddr = dlsym(V.lib, "vkGetInstanceProcAddr");
	if (!vkGetInstanceProcAddr) return false;
	VkDirectDriverLoadingInfoLUNARG only[DRIVERS];
	int n = own_drivers(only);
	bool ok = n && open_instance(only, n);
	if (!ok) {
		if (V.inst && vkDestroyInstance) vkDestroyInstance(V.inst, NULL);
		V.inst = NULL;
		for (int i = 0; i < DRIVERS; i++) if (drv[i]) dlclose(drv[i]), drv[i] = NULL;
		if (!open_instance(NULL, 0)) return false;
	}
	dbg("vulkan: drivers %s", ok ? "chosen by GPU" : "found by the loader");
	vkGetPhysicalDeviceMemoryProperties(V.phys, &V.mem);
	VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = true, .synchronization2 = true};
	VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &f13, .timelineSemaphore = true, .bufferDeviceAddress = true};
	VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = V.family, .queueCount = 1, .pQueuePriorities = (float[]) {1}};
	const char* ext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME};
	if (V.dpy && !device_has(ext[0])) return false;
	V.regions = V.dpy && device_has(ext[1]);
	VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f12, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
		.enabledExtensionCount = V.dpy ? 1 + V.regions : 0, .ppEnabledExtensionNames = ext};
	if (vkCreateDevice(V.phys, &di, NULL, &V.dev) != VK_SUCCESS) return V.dev = NULL, false;
	DEVICE_FNS(LOAD_D)
	if (V.dpy) { DEVICE_WSI(LOAD_D) }
	vkGetDeviceQueue(V.dev, V.family, 0, &V.queue);
	VkSemaphoreTypeCreateInfo ti = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
	if (vkCreateSemaphore(V.dev, &(VkSemaphoreCreateInfo) {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &ti}, NULL, &V.sem) != VK_SUCCESS) return false;
	VkDescriptorSetLayoutBinding bi = {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
	if (vkCreateDescriptorSetLayout(V.dev, &(VkDescriptorSetLayoutCreateInfo) {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &bi}, NULL, &V.dsl) != VK_SUCCESS) return false;
	VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, MAX_IMGS};
	if (vkCreateDescriptorPool(V.dev, &(VkDescriptorPoolCreateInfo) {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
		.maxSets = MAX_IMGS, .poolSizeCount = 1, .pPoolSizes = &ps}, NULL, &V.sets) != VK_SUCCESS) return false;
	VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
	if (vkCreatePipelineLayout(V.dev, &(VkPipelineLayoutCreateInfo) {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2,
		.pSetLayouts = (VkDescriptorSetLayout[]) {V.dsl, V.dsl}, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr}, NULL, &V.layout) != VK_SUCCESS) return false;
	if (vkCreateQueryPool(V.dev, &(VkQueryPoolCreateInfo) {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = SLOTS * 2}, NULL, &V.query) != VK_SUCCESS) return false;
	return make_pipes();
}

bool vk_init(struct wl_display* d) {
	if (V.dev && (!d || d == V.dpy)) return !V.lost;
	if (V.surfs.n) return false;
	if (V.dev) vk_shutdown(); // was offscreen only
	V.dpy = d;
	if (start()) return tex_dead_enable(true), true;
	dbg("vulkan: no usable device");
	vk_shutdown();
	return false;
}
static void surf_drop(VkSurf* s) { // all of it: the wl_surface goes next, or gets shared memory buffers
	if (!s->s) return;
	if (V.queue) vkQueueWaitIdle(V.queue); // the GPU may still draw to the images
	for (int i = V.old.n - 1; i >= 0; i--)
		if (V.old.d[i]->of == s) {
			chain_kill(V.old.d[i]);
			vec_del(&V.old, i);
		}
	if (s->c) chain_kill(s->c);
	vkDestroySurfaceKHR(V.inst, s->s, NULL);
	s->c = NULL, s->s = VK_NULL_HANDLE;
}
void vk_shutdown(void) { // surfaces still open stay valid, but no longer draw
	if (V.dev && vkDestroyDevice) {
		for (int i = 0; i < V.surfs.n; i++) surf_drop(V.surfs.d[i]);
		if (vkDeviceWaitIdle) vkDeviceWaitIdle(V.dev);
		if (V.sem) { // everything below was created after it, with all functions loaded
			tex_dead_enable(false);
			tex_expire(1e300);
			for (int i = 0; i < V.dead.n; i++) mem_drop(&V.dead.d[i].m);
			while (V.chunks) {
				Chunk* c = V.chunks;
				V.chunks = c->next;
				buf_kill(&c->buf);
				free(c);
			}
			for (int i = 0; i < V.imgs.n; i++) img_kill(V.imgs.d[i]);
			buf_kill(&V.readback);
			for (int i = 0; i < V.slots; i++) slot_kill(&V.slot[i]);
			for (int i = 0; i < PIPES; i++) vkDestroyPipeline(V.dev, V.pipe[i], NULL);
			vkDestroyQueryPool(V.dev, V.query, NULL);
			vkDestroyPipelineLayout(V.dev, V.layout, NULL);
			vkDestroyDescriptorPool(V.dev, V.sets, NULL);
			vkDestroyDescriptorSetLayout(V.dev, V.dsl, NULL);
			vkDestroySemaphore(V.dev, V.sem, NULL);
		}
		vkDestroyDevice(V.dev, NULL);
	}
	if (V.inst && vkDestroyInstance) vkDestroyInstance(V.inst, NULL);
	void* lib = V.lib; // kept: the loader is small and unloading it is what drivers get wrong
	vec_free(&V.imgs);
	vec_free(&V.dead);
	vec_free(&V.surfs);
	vec_free(&V.old);
	for (int i = 0; i < F.pass.n; i++) vec_free(&F.pass.d[i].b);
	vec_free(&F.pass);
	vec_free(&F.q);
	vec_free(&F.data);
	vec_free(&F.cl.s);
	vec_free(&F.cl.save);
	memset(&V, 0, sizeof(V));
	V.lib = lib;
}

// ---- surfaces ---------------------------------------------------------------------
// Presentation is MAILBOX only: FIFO may block in vkQueuePresentKHR until the compositor asks for a frame, which
// for a hidden surface is never. Frames are paced by the caller, so nothing is drawn in vain.
static bool chain_make(VkSurf* s) { // replaces s->c
	VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = s->s, .minImageCount = s->images, .imageFormat = FORMAT,
		.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageExtent = {(uint32_t) s->w, (uint32_t) s->h}, .imageArrayLayers = 1,
		.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, .compositeAlpha = s->alpha,
		.presentMode = VK_PRESENT_MODE_MAILBOX_KHR, .clipped = false /* pixels are kept between frames */, .oldSwapchain = s->c ? s->c->sc : VK_NULL_HANDLE};
	VkSwapchainKHR sc;
	VkImage im[16];
	uint32_t n = LEN(im);
	VkResult r = vkCreateSwapchainKHR(V.dev, &ci, NULL, &sc);
	if (s->c) { // retired even on failure. A submission after its last present tells when that is over
		s->c->serial = V.serial + 1;
		vec_push(&V.old, s->c);
		s->c = NULL;
	}
	s->held = -1;
	if (r == VK_ERROR_DEVICE_LOST) V.lost = true;
	if (r == VK_ERROR_SURFACE_LOST_KHR) s->dead = true;
	if (r != VK_SUCCESS) {
		dbg("vulkan: no swapchain (%d)", r);
		return false;
	}
	if (vkGetSwapchainImagesKHR(V.dev, sc, &n, im) != VK_SUCCESS) return vkDestroySwapchainKHR(V.dev, sc, NULL), false;
	Chain* c = xcalloc(1, sizeof(*c) + n * sizeof(Frame));
	*c = (Chain) {.sc = sc, .of = s, .w = s->w, .h = s->h, .n = (int) n};
	bool ok = true;
	for (uint32_t i = 0; i < n; i++) {
		Frame* f = &c->f[i];
		f->im.i = im[i], f->im.w = s->w, f->im.h = s->h;
		f->stale = (RectI) {0, 0, s->w, s->h};
		VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = FORMAT,
			.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
		if (vkCreateImageView(V.dev, &vi, NULL, &f->im.v) != VK_SUCCESS) f->im.v = VK_NULL_HANDLE;
		f->drawn = sem_make();
		ok = ok && f->im.v && f->drawn;
	}
	if (!ok) return chain_kill(c), false;
	s->c = c;
	s->redo = false;
	return true;
}

static bool surf_open(VkSurf* s, struct wl_surface* wl, bool transparent) {
	VkWaylandSurfaceCreateInfoKHR ci = {VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR, .display = V.dpy, .surface = wl};
	if (vkCreateWaylandSurfaceKHR(V.inst, &ci, NULL, &s->s) != VK_SUCCESS) return s->s = VK_NULL_HANDLE, false;
	VkBool32 can = false;
	VkSurfaceCapabilitiesKHR cap;
	VkPresentModeKHR m[16];
	uint32_t nm = LEN(m), nf = 0;
	bool mailbox = false, format = false;
	if (vkGetPhysicalDeviceSurfaceSupportKHR(V.phys, V.family, s->s, &can) != VK_SUCCESS || !can) return false;
	if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(V.phys, s->s, &cap) != VK_SUCCESS) return false;
	VkResult r = vkGetPhysicalDeviceSurfacePresentModesKHR(V.phys, s->s, &nm, m);
	if (r != VK_SUCCESS && r != VK_INCOMPLETE) return false;
	for (uint32_t i = 0; i < nm; i++) mailbox |= m[i] == VK_PRESENT_MODE_MAILBOX_KHR;
	if (vkGetPhysicalDeviceSurfaceFormatsKHR(V.phys, s->s, &nf, NULL) != VK_SUCCESS || !nf) return false;
	VkSurfaceFormatKHR* f = xcalloc(nf, sizeof(*f));
	if (vkGetPhysicalDeviceSurfaceFormatsKHR(V.phys, s->s, &nf, f) == VK_SUCCESS)
		for (uint32_t i = 0; i < nf; i++) format |= f[i].format == FORMAT && f[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	free(f);
	s->alpha = transparent ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR : VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	s->images = cap.minImageCount;
	if (!mailbox || !format || !(cap.supportedCompositeAlpha & s->alpha)
		|| (uint32_t) s->w > cap.maxImageExtent.width || (uint32_t) s->h > cap.maxImageExtent.height) return false;
	return chain_make(s);
}
VkSurf* vk_surface_new(struct wl_surface* wl, int w, int h, bool transparent) {
	if (!V.dev || !V.dpy || V.lost || w <= 0 || h <= 0) return NULL;
	VkSurf* s = xcalloc(1, sizeof(*s));
	s->w = w, s->h = h, s->held = -1;
	vec_push(&V.surfs, s);
	if (surf_open(s, wl, transparent)) return s;
	dbg("vulkan: cannot present to this surface");
	vk_surface_free(s);
	return NULL;
}
void vk_surface_free(VkSurf* s) {
	if (!s) return;
	surf_drop(s);
	for (int i = V.surfs.n - 1; i >= 0; i--) if (V.surfs.d[i] == s) vec_del(&V.surfs, i);
	free(s);
	if (V.lost && !V.surfs.n) vk_shutdown(); // useless from now on
}
void vk_surface_resize(VkSurf* s, int w, int h) { // the next frame replaces the swapchain
	if (s && w > 0 && h > 0) s->w = w, s->h = h;
}

bool vk_surface_render(VkSurf* s, const DList* l, float scale, RectI damage, uint32_t clear) {
	if (!s || !s->s || s->dead || V.lost) return false;
	double t0 = now_ms();
	if ((!s->c || s->redo || s->c->w != s->w || s->c->h != s->h) && !chain_make(s)) return false;
	Chain* c = s->c;
	RectI all = {0, 0, c->w, c->h};
	damage = ri_and(damage, all);
	for (int i = 0; i < c->n; i++) c->f[i].stale = ri_or(c->f[i].stale, damage);
	frame_begin(scale);
	Slot* slot = slot_get();
	if (!slot) return false;
	VkSemaphore wait = VK_NULL_HANDLE;
	if (s->held < 0) {
		uint32_t i = 0;
		VkResult r = vkAcquireNextImageKHR(V.dev, c->sc, 0, slot->acq, VK_NULL_HANDLE, &i);
		if (r == VK_ERROR_DEVICE_LOST) V.lost = true;
		if (r == VK_ERROR_SURFACE_LOST_KHR) s->dead = true;
		if (r != VK_SUCCESS && r != VK_NOT_READY && r != VK_TIMEOUT) s->redo = true;
		if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return false;
		s->held = (int) i, wait = slot->acq;
	}
	Frame* f = &c->f[s->held];
	Pass p = pass_new(&f->im, all);
	if (!ri_empty(f->stale)) p.area = f->stale;
	p.clear = premul(clear), p.shown = true, p.keep = f->used;
	clips_reset(&F.cl, p.area);
	run(&p, l, 0, l->c.n, 1);
	pass_end(&p);
	if (F.fail || !record(slot) || vkEndCommandBuffer(slot->cb) != VK_SUCCESS) {
		if (wait) submit(slot, NULL, wait, VK_NULL_HANDLE); // so that the semaphore can be used again
		return false;
	}
	if (!submit(slot, slot->cb, wait, f->drawn)) return false;
	f->used = true;
	f->stale = (RectI) {0};
	uint32_t i = (uint32_t) s->held;
	s->held = -1;
	VkRectLayerKHR rect = {{damage.x, damage.y}, {(uint32_t) damage.w, (uint32_t) damage.h}, 0};
	VkPresentRegionsKHR regions = {VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR, .swapchainCount = 1, .pRegions = &(VkPresentRegionKHR) {1, &rect}};
	VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, V.regions && !ri_empty(damage) ? &regions : NULL, .waitSemaphoreCount = 1, .pWaitSemaphores = &f->drawn,
		.swapchainCount = 1, .pSwapchains = &c->sc, .pImageIndices = &i};
	VkResult r = vkQueuePresentKHR(V.queue, &pi);
	V.encode_ms = now_ms() - t0;
	if (r != VK_SUCCESS) s->redo = true;
	if (r == VK_ERROR_DEVICE_LOST) V.lost = true;
	if (r == VK_ERROR_SURFACE_LOST_KHR) s->dead = true;
	return r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR;
}
