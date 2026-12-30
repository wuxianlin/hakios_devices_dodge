/*
 * Textures over a caller's buffer, and views of a texture, included into air_metal.c.
 *
 * A buffer texture keeps its own resource. The buffer's bytes are copied into it when it is
 * made and before each batch of work (rwa_buffer_textures_refresh); once the texture has been
 * written, its bytes are copied back into the buffer instead, at the next refresh or when the
 * caller has waited for the work (rwa_buffer_textures_writeback). A buffer the caller made over
 * its own memory (-newBufferWithBytesNoCopy:, which this library holds as a copy) has that
 * memory as its mirror: what the caller writes there reaches the copy before the textures are
 * refreshed (buffer_mirror_pull), and the results go into both.
 *
 * A view shares the texture's resource and differs in the pixel format it is sampled, written
 * and rendered as.
 */

/* The memory a no-copy buffer was made over. The driver copies it into the buffer once, at
 * creation, and the caller keeps reading and writing it afterwards; NULL turns the mirror off. */
void rwa_buffer_set_mirror(struct rwa_buffer *buffer, void *mirror);

/*
 * The hash that tells a texture's or a mirror's bytes changed: FNV-1a, a 64-bit word at a time, in
 * eight lanes at once.  One lane is a chain of multiplies that each wait for the one before --
 * eight bytes in four or five clocks -- and every -commit hashed every byte of every texture over a
 * buffer with it: with the compositor's home screen standing still that loop was two thirds of the
 * samples of backboardd's display thread, a commit took 105 ms and nine frames a second came of it
 * (the OnePlus 13, 2026-11-27).  Eight lanes whose words interleave are eight chains for one core's
 * multiplier to take in turn, folded into one value at the end.  A hash lives from one refresh to
 * the next of the same process, so a change of it is nothing to carry over.
 */
#define RWA_HASH_LANES 8

static inline uint64_t
fnv_word(uint64_t h, uint64_t word)
{
   return (h ^ word) * 0x100000001b3ull;
}

static inline void
fnv_lanes_start(uint64_t lane[RWA_HASH_LANES])
{
   for (unsigned k = 0; k < RWA_HASH_LANES; k++)
      lane[k] = 0xcbf29ce484222325ull + 0x9e3779b97f4a7c15ull * (k + 1);
}

static inline uint64_t
fnv_lanes_fold(const uint64_t lane[RWA_HASH_LANES])
{
   uint64_t h = 0xcbf29ce484222325ull;

   for (unsigned k = 0; k < RWA_HASH_LANES; k++)
      h = fnv_word(h, lane[k]);
   return h;
}

/* The words of a buffer at BASE (a multiple of 8) hashed into their lanes: the Ith word of it into lane (BASE / 8 + I) % 8. */
static inline void
fnv_lanes_words(uint64_t lane[RWA_HASH_LANES], const uint64_t *words, size_t count, size_t base)
{
   for (size_t i = 0; i < count; i++)
      lane[(base / 8 + i) % RWA_HASH_LANES] = fnv_word(lane[(base / 8 + i) % RWA_HASH_LANES], words[i]);
}

/*
 * The caller's memory is read with vm_read_overwrite, never by load: a caller may free it while the
 * buffer is still alive (backboardd does), and in render53 a plain read of such memory killed
 * backboardd. An unmapped page fails the call and the read is given up.
 *
 * A piece of 256 KB at a time: each call takes the task's map lock and works the map, and a 16 KB
 * piece -- four pages -- paid that for four pages' worth of reading (30 % of the display thread's
 * samples, beside the hash).  A piece the kernel does not read whole has an unmapped page somewhere
 * in it: it is asked for in 16 KB pieces, so that the read goes as far as that page and no further,
 * as it did before.
 */
#define RWA_MIRROR_PIECE  (256u * 1024u)
#define RWA_MIRROR_SMALL  (16u * 1024u)

static uint64_t mirror_bounce[RWA_MIRROR_PIECE / 8];    /* (the device's lock holds every reader to one: RWA_LOCKED) */

/* SIZE bytes at FROM into the bounce, hashed and copied to INTO where asked: false when the kernel did not read them all. */
static bool
mirror_piece(const char *from, size_t size, uint64_t lane[RWA_HASH_LANES], size_t base, char *into)
{
   vm_size_t got = 0;

   if (vm_read_overwrite(mach_task_self(), (vm_address_t)(uintptr_t)from, size,
                         (vm_address_t)(uintptr_t)mirror_bounce, &got) != KERN_SUCCESS || got != size)
      return false;
   if (size % 8)
      memset((char *)mirror_bounce + size, 0, 8 - size % 8);
   fnv_lanes_words(lane, mirror_bounce, DIV_ROUND_UP(size, 8), base);
   if (into)
      memcpy(into, mirror_bounce, size);
   return true;
}

/* What the mirrors cost, for the "rwa buffer textures" line: the bytes read and the ticks spent reading them. */
static struct {
   uint64_t bytes, ticks;
} mirror_count;

static bool
mirror_read(const char *from, size_t size, uint64_t *hash, char *into, bool plain)
{
   uint64_t lane[RWA_HASH_LANES], began = mach_absolute_time();

   mirror_count.bytes += size;
   fnv_lanes_start(lane);
   if (plain) {
      /* the second mapping: by load, straight from the pages (a last word that is not whole: its bytes, and zeroes) */
      typedef uint64_t rwa_u64 __attribute__((aligned(1)));
      size_t words = size / 8;

      fnv_lanes_words(lane, (const rwa_u64 *)from, words, 0);
      if (size % 8 != 0) {
         rwa_u64 last = 0;

         memcpy(&last, from + words * 8, size % 8);
         fnv_lanes_words(lane, &last, 1, words * 8);
      }
      if (into)
         memcpy(into, from, size);
      *hash = fnv_lanes_fold(lane);
      mirror_count.ticks += mach_absolute_time() - began;
      return true;
   }
   for (size_t done = 0; done < size;) {
      size_t n = MIN2(RWA_MIRROR_PIECE, size - done);

      if (!mirror_piece(from + done, n, lane, done, into ? into + done : NULL)) {
         for (size_t at = 0; at < n; at += RWA_MIRROR_SMALL) {
            size_t m = MIN2(RWA_MIRROR_SMALL, n - at);

            if (!mirror_piece(from + done + at, m, lane, done + at, into ? into + done + at : NULL))
               return false;
         }
      }
      done += n;
   }
   *hash = fnv_lanes_fold(lane);
   mirror_count.ticks += mach_absolute_time() - began;
   return true;
}

/*
 * The mirror's second mapping: the pages the caller's memory is on, mapped into this task again and shared (no copy),
 * at rwa_buffer_set_mirror.  (mirror_alias_release is not rwa_*: the library's contract is 65 names.) Read by load, several gigabytes a second where vm_read_overwrite gave 0.7; and no page of
 * them can be unmapped under the read, since this mapping keeps them. The caller's own mapping is looked for before
 * each read (rwa_buffer_mirror_alias_live): once it is gone the second mapping is let go, and the mirror is not read
 * again -- as the read through the kernel was given up at its first missing page.
 */
void
mirror_alias_release(struct rwa_buffer *buffer)
{
   if (buffer->mirror_alias_base != NULL) {
      vm_deallocate(mach_task_self(), (vm_address_t)(uintptr_t)buffer->mirror_alias_base, buffer->mirror_alias_size);
   }
   buffer->mirror_alias = NULL;
   buffer->mirror_alias_base = NULL;
   buffer->mirror_alias_size = 0;
}

static void
rwa_buffer_mirror_alias_make(struct rwa_buffer *buffer)
{
   vm_address_t base = trunc_page((vm_address_t)(uintptr_t)buffer->mirror);
   vm_address_t end = round_page((vm_address_t)(uintptr_t)buffer->mirror + buffer->size);
   vm_address_t at = 0;
   vm_prot_t cur = VM_PROT_NONE, max = VM_PROT_NONE;

   mirror_alias_release(buffer);
   if (buffer->mirror == NULL || buffer->size == 0 || end < base) {
      return;
   }
   if (vm_remap(mach_task_self(), &at, end - base, 0, VM_FLAGS_ANYWHERE, mach_task_self(), base, FALSE, &cur, &max,
                VM_INHERIT_NONE) != KERN_SUCCESS || !(max & VM_PROT_READ)) {
      return;      /* (not to be shared, or not to be read here: the mirror is read through the kernel, as before) */
   }
   buffer->mirror_alias_base = (void *)(uintptr_t)at;
   buffer->mirror_alias_size = end - base;
   buffer->mirror_alias = (char *)(uintptr_t)at + ((uintptr_t)buffer->mirror - base);
}

/* Whether the caller still has the mirror's address mapped -- one vm_region_recurse_64, the region found told to hold it. */
static bool
rwa_buffer_mirror_alias_live(struct rwa_buffer *buffer)
{
   vm_address_t at = trunc_page((vm_address_t)(uintptr_t)buffer->mirror);
   vm_size_t length = 0;
   natural_t depth = 0;
   vm_region_submap_info_data_64_t info = { 0 };
   mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;

   if (vm_region_recurse_64(mach_task_self(), &at, &length, &depth, (vm_region_recurse_info_t)&info, &count) !=
       KERN_SUCCESS || at > (vm_address_t)(uintptr_t)buffer->mirror ||
       (vm_address_t)(uintptr_t)buffer->mirror >= at + length) {
      return false;
   }
   return true;
}

/* Copy what the caller wrote to its memory since this library last read or wrote it. The
 * caller may also write the buffer through -contents, which is this library's copy, so the
 * copy is replaced only when the caller's memory changed. */
static void
buffer_mirror_pull(struct rwa_buffer *buffer)
{
   static unsigned said;
   const char *from = buffer->mirror;
   bool plain = false;
   uint64_t h;

   if (buffer->mirror_alias != NULL) {
      if (rwa_buffer_mirror_alias_live(buffer)) {
         from = buffer->mirror_alias;
         plain = true;
      } else {
         mirror_alias_release(buffer);
      }
   }
   if (!buffer->mirror || !buffer->map || !mirror_read(from, buffer->size, &h, NULL, plain))
      return;
   if (buffer->mirror_hashed && h == buffer->mirror_hash)
      return;
   if (buffer->mirror_hashed && !mirror_read(from, buffer->size, &h, buffer->map, plain))
      return;
   if (buffer->mirror_hashed && said < 32)
      printf("rwa mirror %u: the caller wrote the memory of %zu-byte buffer %p\n", said++,
             buffer->size, (void *)buffer);
   buffer->mirror_hash = h;
   buffer->mirror_hashed = true;
}

void
rwa_buffer_set_mirror(struct rwa_buffer *buffer, void *mirror)
{
   RWA_LOCKED;
   if (!buffer)
      return;
   buffer->mirror = mirror;
   buffer->mirror_hashed = false;
   rwa_buffer_mirror_alias_make(buffer);
   buffer_mirror_pull(buffer);   /* the hash of what the driver has just copied */
}

/*
 * A buffer that is the caller's own memory, for -newBufferWithBytesNoCopy: in place of a copy with a
 * mirror. The kernel wires the pages and enters them into the GPU's address space (DarwinGPU's
 * request 0x7c, which drmIoctl passes on by the request's low byte), and the buffer object is
 * imported by its handle: the GPU reads what the caller writes, and no batch reads, hashes or
 * copies the memory first. A texture over such a buffer can be laid over it (buffer_texture_alias).
 * map is the kernel's second mapping of the same pages, still there after the caller unmaps its
 * own. NULL when the kernel refuses (no gpu_coherent=1, memory not in whole 4 KB pages).
 */
#include <errno.h>
#include <sys/ioccom.h>

struct annibale_memory_request {
   uint64_t address, size;
   uint32_t handle, pad;
};

struct rwa_buffer *rwa_buffer_from_memory(struct rwa_device *device, void *bytes, size_t size,
                                          char *why, size_t why_size);
struct rwa_buffer *rwa_buffer_from_surface(struct rwa_device *device, int surface_id, size_t size,
                                           char *why, size_t why_size);

static struct rwa_buffer *
buffer_import_handle(struct rwa_device *device, const struct winsys_handle *whandle,
                     size_t size, bool close_kms_on_fail, const char *what, char *why,
                     size_t why_size)
{
   struct pipe_resource templ = {
      .target = PIPE_BUFFER, .format = PIPE_FORMAT_R8_UNORM, .usage = PIPE_USAGE_STAGING,
      .bind = PIPE_BIND_SHADER_BUFFER | PIPE_BIND_CONSTANT_BUFFER | PIPE_BIND_INDEX_BUFFER |
              PIPE_BIND_SHARED,
      .width0 = (unsigned)size, .height0 = 1, .depth0 = 1, .array_size = 1,
   };
   struct rwa_buffer *buffer = calloc(1, sizeof(*buffer));

   if (buffer)
      buffer->res = device->screen->resource_from_handle(device->screen, &templ,
                                                         (struct winsys_handle *)whandle,
                                                         PIPE_HANDLE_USAGE_FRAMEBUFFER_WRITE);
   if (buffer && buffer->res)
      buffer->map = pipe_buffer_map(device->pipe, buffer->res, PIPE_MAP_READ | PIPE_MAP_WRITE,
                                    &buffer->xfer);
   if (!buffer || !buffer->map) {
      say(why, why_size, "%s over %zu bytes could not be %s", what, size,
          buffer && buffer->res ? "mapped" : "imported");
      if (buffer && buffer->res)
         pipe_resource_reference(&buffer->res, NULL);   /* the import closes the handle */
      else if (close_kms_on_fail) {
         struct { uint32_t handle, pad; } close = { whandle->handle, 0 };
         drmIoctl(-1, _IOW('d', 0x09, close), &close);  /* DRM_IOCTL_GEM_CLOSE */
      }
      free(buffer);
      return NULL;
   }
   buffer->device = device;
   buffer->size = size;
   return buffer;
}

struct rwa_buffer *
rwa_buffer_from_memory(struct rwa_device *device, void *bytes, size_t size, char *why,
                       size_t why_size)
{
   RWA_LOCKED;
   struct annibale_memory_request request = { (uint64_t)(uintptr_t)bytes, size, 0, 0 };
   struct winsys_handle whandle = { .type = WINSYS_HANDLE_TYPE_KMS, .stride = (unsigned)size,
                                    .size = size };

   if (!device || device->software || !device->screen->resource_from_handle) {
      say(why, why_size, "this device imports no memory");
      return NULL;
   }
   if (size == 0 || size > UINT32_MAX || ((uintptr_t)bytes | size) % 4096 != 0) {
      say(why, why_size, "%zu bytes at %p are not whole 4 KB pages", size, bytes);
      return NULL;
   }
   if (drmIoctl(-1, _IOWR('d', 0x7c, struct annibale_memory_request), &request) != 0) {
      /* what kind of memory the kernel would not wire: its region, protection, tag and sharing */
      int error = errno;
      vm_address_t at = (vm_address_t)(uintptr_t)bytes;
      vm_size_t length = 0;
      natural_t depth = 8;
      vm_region_submap_info_data_64_t info = { 0 };
      mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;

      vm_region_recurse_64(mach_task_self(), &at, &length, &depth, (vm_region_recurse_info_t)&info,
                           &count);
      say(why, why_size, "the kernel would not take %zu bytes at %p as a buffer: %s (region "
                         "%#lx+%#lx prot %d/%d tag %u share %u object %#x)", size, bytes,
          strerror(error), (unsigned long)at, (unsigned long)length, info.protection,
          info.max_protection, info.user_tag, info.share_mode, info.object_id);
      return NULL;
   }
   whandle.handle = request.handle;
   char what[64];
   snprintf(what, sizeof(what), "buffer %u at %p", request.handle, bytes);
   return buffer_import_handle(device, &whandle, size, true, what, why, why_size);
}

struct rwa_buffer *
rwa_buffer_from_surface(struct rwa_device *device, int surface_id, size_t size, char *why,
                        size_t why_size)
{
   RWA_LOCKED;
   if (!device || device->software || !device->screen->resource_from_handle) {
      say(why, why_size, "this device imports no memory");
      return NULL;
   }
   if (surface_id <= 0) {
      say(why, why_size, "IOSurface %d is not shareable", surface_id);
      return NULL;
   }
   if (size == 0 || size > UINT32_MAX) {
      say(why, why_size, "IOSurface %d size %zu is outside Gallium buffer bounds",
          surface_id, size);
      return NULL;
   }
   const struct winsys_handle whandle = {
      .type = WINSYS_HANDLE_TYPE_FD, .handle = (unsigned)surface_id,
      .stride = (unsigned)size, .size = size,
   };
   char what[64];
   snprintf(what, sizeof(what), "IOSurface %d", surface_id);
   return buffer_import_handle(device, &whandle, size, false, what, why, why_size);
}

/* Where the texture's rows lie in the buffer, or NULL when they do not fit in it. */
static char *
buffer_texture_bytes(struct rwa_buffer_texture *backing, char *why, size_t why_size)
{
   struct rwa_buffer *source = backing->source;
   unsigned height = backing->texture->res->height0;
   size_t row = (size_t)backing->row_bytes;

   if (!source->map) {
      say(why, why_size, "the buffer this texture was laid over is not mapped");
      return NULL;
   }
   if (backing->offset > source->size || row * height > source->size - backing->offset) {
      say(why, why_size, "%zu bytes a row over %u rows at offset %zu run past the %zu-byte "
                         "buffer this texture was laid over", row, height, backing->offset,
          source->size);
      return NULL;
   }
   return (char *)source->map + backing->offset;
}

static uint64_t
rows_hash(const char *bytes, size_t size)
{
   uint64_t lane[RWA_HASH_LANES], h, word;
   size_t i = 0;

   fnv_lanes_start(lane);
   for (; i + 8 * RWA_HASH_LANES <= size; i += 8 * RWA_HASH_LANES) {
      for (unsigned k = 0; k < RWA_HASH_LANES; k++) {
         memcpy(&word, bytes + i + 8 * k, 8);
         lane[k] = fnv_word(lane[k], word);
      }
   }
   /* the end of it, fewer than eight words, one after another from the lanes' fold */
   h = fnv_lanes_fold(lane);
   for (; i + 8 <= size; i += 8) {
      memcpy(&word, bytes + i, 8);
      h = fnv_word(h, word);
   }
   for (; i < size; i++)
      h = (h ^ (unsigned char)bytes[i]) * 0x100000001b3ull;
   return h;
}

/* How many refreshes found a texture's bytes unchanged, for the "rwa buffer textures" line. */
static struct {
   unsigned refreshes, uploads, unchanged, hashed;
   uint64_t hash_bytes, hash_ticks;       /* the textures hashed, their bytes, the ticks spent hashing them */
} upload_count;

/*
 * Copy the caller's bytes into the texture, row by row at the caller's stride, unless the
 * texture already holds them. Writing a texture the GPU may still be reading makes freedreno
 * wait for that work ("fd bo prep slow"), and most of these textures are images the caller
 * wrote once: SpringBoard's glyph surfaces that go through rw_surface_through_copy.
 */
static int
buffer_texture_upload(struct rwa_buffer_texture *backing, char *why, size_t why_size)
{
   const char *bytes = buffer_texture_bytes(backing, why, why_size);
   size_t span = (size_t)backing->row_bytes * backing->texture->res->height0;
   struct pipe_context *pipe = backing->texture->device->pipe;
   struct pipe_transfer *transfer = NULL;
   uint64_t h;

   if (!bytes)
      return -1;
   /* The rows are read through the buffer's persistent mapping, which does not wait for the
    * GPU, and a command buffer still running may be writing them as a buffer: in Metal the
    * texture and the buffer are one memory. A read mapping of the range waits for those
    * writes first. Deep Fusion's second photograph of kernel-12377-lens2-w29 came out dark
    * green from rows uploaded before its previous command buffer had written them. */
   if (backing->source->res &&
       pipe_buffer_map_range(pipe, backing->source->res, backing->offset, span, PIPE_MAP_READ, &transfer))
      pipe_buffer_unmap(pipe, transfer);
   {
      uint64_t began = mach_absolute_time();

      h = rows_hash(bytes, span);
      upload_count.hash_ticks += mach_absolute_time() - began;
   }
   upload_count.hash_bytes += span;
   upload_count.hashed++;
   if (backing->hashed && backing->hash == h) {
      upload_count.unchanged++;
      return 0;
   }
   if (rwa_texture_write(backing->texture, 0, 0, NULL, NULL, bytes, backing->row_bytes, why,
                         why_size) != 0)
      return -1;
   upload_count.uploads++;
   buffer_texture_clear_written(backing->texture->device, backing);   /* the texture now holds the buffer's bytes */
   backing->hashed = true;
   backing->hash = h;
   return 0;
}

/* Copy the texture back into the caller's buffer. Mapping the texture for reading waits for
 * the work that wrote it. */
static int
buffer_texture_download(struct rwa_buffer_texture *backing, char *why, size_t why_size)
{
   char *bytes = buffer_texture_bytes(backing, why, why_size);

   if (bytes)
      buffer_mirror_pull(backing->source);   /* the caller's other writes, before the results */
   if (!bytes || rwa_texture_read(backing->texture, 0, 0, NULL, NULL, bytes,
                                  backing->row_bytes, why, why_size) != 0)
      return -1;
   size_t span = (size_t)backing->row_bytes * backing->texture->res->height0;
   if (backing->source->mirror) {
      memcpy((char *)backing->source->mirror + backing->offset, bytes, span);
      backing->source->mirror_hashed = false;
      buffer_mirror_pull(backing->source);
   }
   backing->hashed = true;
   backing->hash = rows_hash(bytes, span);
   /* ANNIBALE_THUMBS diagnostic: what the first writebacks carried, and where to */
   static unsigned said;
   if (said < 64 && getenv("ANNIBALE_THUMBS")) {
      size_t nonzero = 0;
      for (size_t i = 0; i < span; i++)
         nonzero += bytes[i] != 0;
      printf("rwa writeback %u: %ux%u %s, %u bytes a row at offset %zu of buffer %p, mirror %p, "
             "%zu of %zu bytes nonzero\n", said++, backing->texture->res->width0,
             backing->texture->res->height0, backing->texture->format_name, backing->row_bytes,
             backing->offset, (void *)backing->source, backing->source->mirror, nonzero, span);
   }
   buffer_texture_clear_written(backing->texture->device, backing);
   return 0;
}

/*
 * A texture over a buffer the caller already holds, which is Metal's
 * -newTextureWithDescriptor:offset:bytesPerRow:.
 *
 * Gallium has no way to lay one resource over another's memory, so this keeps a texture
 * with memory of its own and copies the caller's bytes into it. The copy happens here and
 * again in rwa_buffer_textures_refresh, before each batch of work: the buffer is written by
 * the processor between calls, and nothing tells this library when. A texture that has been
 * rendered into or otherwise written goes the other way, into the buffer, because a caller
 * reads the result there: IconRendering renders an icon into such a texture, waits for the
 * command buffer and reads the buffer's bytes.
 */
/*
 * The texture laid over the buffer's own memory: an import of the buffer's buffer object at the
 * offset and row length the caller gave, so the GPU reads and writes the bytes the caller
 * reads and writes, and nothing is copied either way. The A8XX reads a linear texture at a row
 * pitch rounded up to 64 bytes and from a 64-byte aligned start, which is also what
 * minimumLinearTextureAlignmentForPixelFormat: tells callers; anything else, and a buffer
 * whose memory is the caller's (a mirror), keeps the copy below. NULL: no alias, and why
 * does not matter to the caller, which copies instead.
 */
static struct rwa_texture *
buffer_texture_alias(struct rwa_device *device, const struct rwa_texture_shape *shape,
                     struct rwa_buffer *source, size_t offset, unsigned row_bytes)
{
   static unsigned said;
   char why[256] = { 0 };
   struct winsys_handle handle = { .type = WINSYS_HANDLE_TYPE_KMS };
   struct rwa_texture *texture = NULL;

   if (getenv("RWA_BUFFER_TEXTURE_COPY"))
      say(why, sizeof(why), "RWA_BUFFER_TEXTURE_COPY is set");
   else if (source->mirror)
      say(why, sizeof(why), "the buffer's memory is the caller's (a no-copy buffer)");
   else if (offset % 64 != 0 || row_bytes % 64 != 0 || offset > UINT_MAX)
      say(why, sizeof(why), "offset or row length is not a multiple of 64 bytes");
   else if (device->software || !source->res || !device->screen->resource_get_handle ||
            !device->screen->resource_get_handle(device->screen, device->pipe, source->res,
                                                 &handle, PIPE_HANDLE_USAGE_FRAMEBUFFER_WRITE))
      say(why, sizeof(why), "the buffer object has no handle to import");
   else {
      const struct rwa_surface_import import = {
         .offset = (unsigned)offset, .row_bytes = row_bytes, .kms_handle = handle.handle };
      texture = texture_of_shape(device, shape, &import, why, sizeof(why));
   }

   if (said < 16) {
      said++;
      printf("rwa alias: %ux%u format %u, %u bytes a row at offset %zu of buffer %p: %s\n",
             shape->width, shape->height, shape->pixel_format, row_bytes, offset,
             (void *)source, texture ? "laid over the buffer" : why);
   }
   return texture;
}

struct rwa_texture *
rwa_texture_from_buffer(struct rwa_device *device, const struct rwa_texture_shape *shape,
                        struct rwa_buffer *source, size_t offset, unsigned row_bytes,
                        char *why, size_t why_size)
{
   RWA_LOCKED;
   if (!device || !source) {
      say(why, why_size, "a texture over a buffer needs both a device and the buffer");
      return NULL;
   }
   if (!shape || shape->type != RWA_TYPE_2D || shape->mip_levels > 1 ||
       shape->array_length > 1 || shape->sample_count > 1) {
      say(why, why_size, "a texture over a buffer is a single-sample 2D texture with one "
                         "level; what was asked for has %u level(s), %u slice(s) and %u "
                         "sample(s) of type %u", shape ? shape->mip_levels : 0,
          shape ? shape->array_length : 0, shape ? shape->sample_count : 0,
          shape ? shape->type : 0);
      return NULL;
   }
   struct rwa_texture *texture = buffer_texture_alias(device, shape, source, offset, row_bytes);
   if (texture)
      return texture;
   texture = texture_of_shape(device, shape, NULL, why, why_size);
   if (!texture)
      return NULL;

   struct rwa_buffer_texture *backing = calloc(1, sizeof(*backing));
   if (!backing) {
      say(why, why_size, "out of memory recording a texture over a buffer");
      rwa_texture_destroy(texture);
      return NULL;
   }
   backing->texture = texture;
   backing->source = source;
   backing->offset = offset;
   backing->row_bytes = row_bytes;
   backing->next = device->buffer_textures;
   device->buffer_textures = backing;
   texture->backing = backing;
   __atomic_fetch_add(&device->buffer_textures_count, 1u, __ATOMIC_RELEASE);

   buffer_mirror_pull(source);
   if (buffer_texture_upload(backing, why, why_size) != 0) {
      rwa_texture_destroy(texture);
      return NULL;
   }
   return texture;
}

struct rwa_texture *
rwa_texture_view(struct rwa_texture *texture, unsigned mtl_format, unsigned first_level,
                 unsigned num_levels, char *why, size_t why_size)
{
   RWA_LOCKED;
   if (!texture) {
      say(why, why_size, "a view of no texture");
      return NULL;
   }
   if (texture->chroma) {
      say(why, why_size, "combined NV12 texture views are unsupported");
      return NULL;
   }
   if (num_levels == 0 || first_level + num_levels > texture_levels(texture)) {
      say(why, why_size, "a view of levels %u+%u of a %s with %u", first_level, num_levels,
          texture->format_name, texture_levels(texture));
      return NULL;
   }
   const struct rwa_pixel_format *fmt = pixel_format(mtl_format);
   if (!fmt) {
      say(why, why_size, "a view of a %s as pixel format %u, which is %s",
          texture->format_name, mtl_format, pixel_format_refusal(mtl_format));
      return NULL;
   }
   enum pipe_format from = texture_format(texture);
   if (util_format_get_blocksize(fmt->pipe) != util_format_get_blocksize(from) ||
       util_format_get_blockwidth(fmt->pipe) != util_format_get_blockwidth(from) ||
       util_format_get_blockheight(fmt->pipe) != util_format_get_blockheight(from) ||
       format_is_depth_stencil(fmt->pipe) != format_is_depth_stencil(from)) {
      say(why, why_size, "a view of a %s as %s: the texels are not the same kind and size",
          texture->format_name, fmt->name);
      return NULL;
   }
   struct pipe_resource *res = texture->res;
   struct pipe_screen *screen = texture->device->screen;
   unsigned bind = res->bind & (PIPE_BIND_SAMPLER_VIEW | PIPE_BIND_RENDER_TARGET);
   if (bind && !screen->is_format_supported(screen, fmt->pipe, res->target, res->nr_samples,
                                            res->nr_samples, bind)) {
      say(why, why_size, "%s cannot sample or render a view of a %s as %s",
          rwa_device_name(texture->device), texture->format_name, fmt->name);
      return NULL;
   }

   struct rwa_texture *view = calloc(1, sizeof(*view));
   if (!view) {
      say(why, why_size, "out of memory making a texture view");
      return NULL;
   }
   view->device = texture->device;
   view->references = 1;
   view->storage_owner = texture->storage_owner ? texture->storage_owner : texture;
   view->storage_owner->references++;
   pipe_resource_reference(&view->res, res);
   view->shape = texture->shape;
   view->shape.pixel_format = mtl_format;
   view->shape.width = u_minify(texture->shape.width, first_level);
   /* zero height or depth is the caller's "not used", kept as it is */
   if (texture->shape.height)
      view->shape.height = u_minify(texture->shape.height, first_level);
   if (texture->shape.depth)
      view->shape.depth = u_minify(texture->shape.depth, first_level);
   view->shape.mip_levels = num_levels;
   view->first_level = texture->first_level + first_level;
   view->num_levels = num_levels;
   view->format_name = fmt->name;
   view->layers = texture->layers;
   view->shader_read = texture->shader_read;
   view->shader_write = texture->shader_write;
   view->view_format = fmt->pipe;
   view->swizzled = texture->swizzled;
   view->swizzle_r = texture->swizzle_r;
   view->swizzle_g = texture->swizzle_g;
   view->swizzle_b = texture->swizzle_b;
   view->swizzle_a = texture->swizzle_a;
   return view;
}

void
rwa_texture_set_swizzle(struct rwa_texture *texture, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
   if (!texture)
      return;
   texture->swizzled = true;
   texture->swizzle_r = r;
   texture->swizzle_g = g;
   texture->swizzle_b = b;
   texture->swizzle_a = a;
   if (texture->view)
      pipe_sampler_view_reference(&texture->view, NULL);
}

/* The textures laid over this buffer keep a borrowed pointer to it and read its `map` and
 * `size` before every batch of work (buffer_texture_upload). An entry left behind would
 * therefore read this struct's memory after it is freed and copy from whatever reused
 * that chunk. Its texture loses the backing record, because the entry and the record are
 * the same allocation. Marked before unlinking: anything that sees the entry in between
 * finds a null source instead of a dangling one.
 */
static void
buffer_textures_forget(struct rwa_buffer *buffer)
{
   struct rwa_buffer_texture **at = &buffer->device->buffer_textures;

   while (*at) {
      struct rwa_buffer_texture *backing = *at;

      if (backing->source != buffer) {
         at = &backing->next;
         continue;
      }
      backing->source = NULL;
      *at = backing->next;
      if (backing->texture)
         backing->texture->backing = NULL;
      buffer_texture_clear_written(buffer->device, backing);
      __atomic_fetch_sub(&buffer->device->buffer_textures_count, 1u, __ATOMIC_RELEASE);
      free(backing);
   }
}

void
rwa_buffer_textures_refresh(struct rwa_device *device)
{
   if (!device || __atomic_load_n(&device->buffer_textures_count, __ATOMIC_ACQUIRE) == 0)
      return;
   RWA_LOCKED;
   if (__atomic_load_n(&device->buffer_textures_count, __ATOMIC_RELAXED) == 0)
      return;
   for (struct rwa_buffer_texture *b = device->buffer_textures; b; b = b->next)
      if (b->source)
         buffer_mirror_pull(b->source);
   for (struct rwa_buffer_texture *b = device->buffer_textures; b; b = b->next) {
      char why[256] = { 0 };

      /* Backstop for the removal in rwa_buffer_destroy, not a replacement for it: an entry
       * whose source was unlinked elsewhere is skipped rather than read.
       */
      if (!b->source)
         continue;

      /* A refresh that fails is not reported to a caller that is not making this call; the
       * draw that reads the texture reports what the bytes are, and the copy that failed
       * said why once when the texture was made. A written texture holds the newer bytes,
       * so they go to the buffer rather than being overwritten from it.
       */
      if (b->written)
         (void)buffer_texture_download(b, why, sizeof(why));
      else
         (void)buffer_texture_upload(b, why, sizeof(why));
   }
   /* (every 128: at ten commits a second that is one line in thirteen seconds, and a boot's log keeps a minute) */
   if (device->buffer_textures && ++upload_count.refreshes == 128) {
      static mach_timebase_info_data_t tb;

      if (tb.denom == 0)
         mach_timebase_info(&tb);
      uint64_t hash_us = upload_count.hash_ticks * tb.numer / tb.denom / 1000;
      uint64_t mirror_us = mirror_count.ticks * tb.numer / tb.denom / 1000;
      printf("rwa buffer textures: %u refreshes: %u uploads, %u unchanged; hashed %u textures, %llu MB in %llu ms "
             "(%.1f GB/s); mirrors: %llu MB read in %llu ms (%.1f GB/s)\n",
             upload_count.refreshes, upload_count.uploads, upload_count.unchanged, upload_count.hashed,
             (unsigned long long)(upload_count.hash_bytes >> 20), (unsigned long long)(hash_us / 1000),
             hash_us ? (double)upload_count.hash_bytes / hash_us / 1000.0 : 0.0,
             (unsigned long long)(mirror_count.bytes >> 20), (unsigned long long)(mirror_us / 1000),
             mirror_us ? (double)mirror_count.bytes / mirror_us / 1000.0 : 0.0);
      memset(&upload_count, 0, sizeof(upload_count));
      memset(&mirror_count, 0, sizeof(mirror_count));
   }
}

void
rwa_buffer_textures_writeback(struct rwa_device *device)
{
   if (!device || __atomic_load_n(&device->written_buffer_textures, __ATOMIC_ACQUIRE) == 0)
      return;
   RWA_LOCKED;
   if (__atomic_load_n(&device->written_buffer_textures, __ATOMIC_RELAXED) == 0)
      return;
   for (struct rwa_buffer_texture *b = device->buffer_textures; b; b = b->next) {
      char why[256] = { 0 };

      if (b->source && b->written)
         (void)buffer_texture_download(b, why, sizeof(why));
   }
}

static bool
texture_ensure_sampler_view(struct rwa_device *device, struct pipe_context *pipe,
                            struct rwa_texture *t, unsigned index,
                            char *why, size_t why_size)
{
   bool rgb2p = rgb2p_format(t->shape.pixel_format) && t->chroma;
   if (rgb2p && !rgb2p_prepare_sample(t, why, why_size)) return false;
   if (t->view)
      return true;
   struct pipe_sampler_view tmpl = { 0 };
   struct pipe_resource *sampled = rgb2p ? t->rgb2p_sample : t->res;
   enum pipe_format format = rgb2p ? sampled->format : texture_format(t);
   u_sampler_view_default_template(&tmpl, sampled, format);
   tmpl.u.tex.first_level = t->first_level;
   tmpl.u.tex.last_level = t->first_level + texture_levels(t) - 1;
   if (t->swizzled) {
      unsigned swz[6] = { PIPE_SWIZZLE_0, PIPE_SWIZZLE_1, PIPE_SWIZZLE_X,
                          PIPE_SWIZZLE_Y, PIPE_SWIZZLE_Z, PIPE_SWIZZLE_W };
      tmpl.swizzle_r = t->swizzle_r < 6 ? swz[t->swizzle_r] : PIPE_SWIZZLE_0;
      tmpl.swizzle_g = t->swizzle_g < 6 ? swz[t->swizzle_g] : PIPE_SWIZZLE_0;
      tmpl.swizzle_b = t->swizzle_b < 6 ? swz[t->swizzle_b] : PIPE_SWIZZLE_0;
      tmpl.swizzle_a = t->swizzle_a < 6 ? swz[t->swizzle_a] : PIPE_SWIZZLE_0;
   }
   t->view = pipe->create_sampler_view(pipe, sampled, &tmpl);
   if (!t->view) {
      say(why, why_size, "%s would not make a sampler view of the %s bound at "
                         "texture %u", rwa_device_name(device), t->format_name, index);
      return false;
   }
   return true;
}

void
rwa_texture_destroy(struct rwa_texture *texture)
{
   RWA_LOCKED;
   if (!texture || --texture->references != 0)
      return;
   if (texture->backing) {
      struct rwa_buffer_texture **at = &texture->device->buffer_textures;

      while (*at && *at != texture->backing)
         at = &(*at)->next;
      if (*at) {
         *at = texture->backing->next;
         buffer_texture_clear_written(texture->device, texture->backing);
         __atomic_fetch_sub(&texture->device->buffer_textures_count, 1u, __ATOMIC_RELEASE);
         free(texture->backing);
      }
      texture->backing = NULL;
   }
   argbuf_scrub(texture->device, NULL, texture, NULL);
   state_texture_gone(texture->device, texture->res);
   /* Released, not destroyed: a draw may have left the view bound (air_metal_state.inc),
    * and the context's reference then keeps it until it is unbound. */
   pipe_sampler_view_release_ptr(&texture->view);
   pipe_resource_reference(&texture->rgb2p_sample, NULL);
   pipe_resource_reference(&texture->res, NULL);
   struct rwa_texture *owner = texture->storage_owner;
   struct rwa_texture *chroma = texture->chroma;
   free(texture);
   rwa_texture_destroy(owner);
   rwa_texture_destroy(chroma);
}
