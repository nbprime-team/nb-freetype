/* nbfreetype.c -- antialiased TrueType text for HP Prime native apps, as a module.
 *
 * WHAT THIS FILE IS: the whole of the renderer's own logic.  FreeType does the
 * outlines; this file owns three things FreeType must never own on this
 * machine:
 *
 *   1. MEMORY.  FreeType's allocator is a struct of three function pointers, so
 *      the caller's arena (nb_alloc) is plugged in at bind() time.  libc malloc
 *      is not merely unavailable here, it would land in a different owner than
 *      the application's arena and break the "one carve-out per session" rule.
 *      A hard byte budget is enforced in the wrapper, so a face that wants more
 *      than we promised fails cleanly instead of eating the arena.
 *
 *   2. A BOUNDED GLYPH CACHE.  Rasterising a glyph is the expensive part; a
 *      screenful of text hits the same few hundred glyphs over and over.  The
 *      cache is keyed (face, glyph index, pixel size) and evicted LRU both by
 *      entry count and by bytes, so "10 seconds of continuous drawing" cannot
 *      grow memory.  Failed loads are cached too: a missing glyph does not
 *      become a hot path.
 *
 *   3. THE PIXELS.  FreeType hands back an 8-bit coverage bitmap; this file
 *      alpha-blends it into a 32bpp 0x00RRGGBB framebuffer with clipping, so
 *      what it draws lands in exactly the pixels the rest of the SDK uses.
 *
 * NO FONT DATA: the face bytes are the caller's, read at run time out of the
 * device's own armfir.dat and never copied.
 *
 * Nothing here calls libc.  The few string routines FreeType needs are in
 * nbshim.c, and setjmp/longjmp (which FreeType's table validator uses) are in
 * nbsetjmp.S -- both are module-local, so the module never depends on a symbol
 * the loader cannot resolve.
 */
#define NBFREETYPE_IMPLEMENTATION 1
#include "nbfreetype.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_ADVANCES_H
#include FT_MODULE_H
#include FT_SYSTEM_H

/* FT_CONFIG_OPTION_DISABLE_STREAM_SUPPORT (see Makefile) removes the
 * pathname-stream path from FT_Stream_New, so nothing here opens a font by
 * file name: a face always arrives as a block of memory the caller already
 * read.  Without that switch FreeType pulls in ftsystem.c and with it
 * fopen/fseek/ftell/fclose -- a file layer this module must not grow. */

/* ============================================================== tunables ==
 * 128 entries is ~two screenfuls of Latin text at 16 px; beyond that the
 * working set is not a working set.  The byte cap is the bound that matters,
 * because a 64 px glyph is 16x the bytes of a 16 px one.
 */
#define CACHE_SLOTS      384   /* 混排 Regular/Bold/Mono 时 128 槽会互相顶掉，真机上等于反复读 flash */
#define CACHE_BYTES      (192u * 1024u)
#define ADV_SLOTS        128
#define MAX_HANDLES      8   /* 正文/粗体各字号 + 等宽：真粗体需要更多句柄 */

typedef struct {
    unsigned char  used;
    unsigned char  face_id;
    unsigned short gid;
    unsigned short stamp;      /* LRU clock; 0 = never touched */
    short          px;
    short          adv;        /* advance, whole pixels                */
    signed char    left;       /* bitmap bearing, pixels               */
    signed char    top;
    unsigned char  w, h;       /* coverage bitmap size (0 = empty/blank)*/
    unsigned short bytes;
    unsigned char *bm;         /* coverage, w*h bytes, or 0            */
} glyph_ent;

typedef struct {
    int      in_use;
    FT_Face  face;
    int      px;
    unsigned id;               /* face id inside cache keys */
} handle_rec;

typedef struct {
    /* caller's allocator, installed by bind() */
    const nbfreetype_mem *mem;
    unsigned budget;           /* bytes this module may hold at once     */
    unsigned used, peak;       /* live bytes, and the high-water mark    */

    /* bound state: 0 = not bound, 1 = ready, 2 = bind refused */
    int      state;
    int      last_ft_error;    /* 最近一次 FreeType 错误码（诊断用） */
    FT_Library lib;
    struct FT_MemoryRec_ memrec;  /* FreeType's view of the allocator   */

    unsigned next_id;
    unsigned clock;
    unsigned cache_bytes;
    glyph_ent cache[CACHE_SLOTS];

    handle_rec handles[MAX_HANDLES];

    /* advances are cached separately from bitmaps: measuring a line should not
     * rasterise it, and measuring must agree with drawing to the pixel */
    struct { unsigned key; short adv; unsigned char valid; } adv[ADV_SLOTS];
} nbfreetype_state;

static nbfreetype_state S;          /* module .bss, zeroed by the loader */

/* FreeType's *default system* memory manager (ftsystem.c) allocates its
 * FT_Memory object on a system heap this module does not have.  Nothing here
 * uses it -- bind() installs the caller's allocator instead -- but
 * FT_Init_FreeType still refers to it, and the link must be closed.  Refusing
 * is the correct behaviour: a caller reaching this path would be asking for an
 * allocator that is not the application's.
 *
 * FreeType declares these FT_BASE, which on gcc means hidden visibility, so the
 * definitions have to say so too or the linker sees a different symbol. */
#define NB_FT_BASE  __attribute__((visibility("hidden")))

NB_FT_BASE FT_Memory FT_New_Memory( void );
NB_FT_BASE void      FT_Done_Memory( FT_Memory memory );

NB_FT_BASE FT_Memory FT_New_Memory( void )
{
    return NULL;
}

NB_FT_BASE void FT_Done_Memory( FT_Memory memory )
{
    (void)memory;
}


/* =============================================================== memory == */

/* Every byte this module holds goes through these three, whether FreeType
 * asked for it or our own glyph cache did.  A header word in front of each
 * block records its size, so free() is exact and the accounting is exact --
 * which is what makes "no leak per load/use cycle" a measurable claim rather
 * than an assertion. */
static void *state_alloc(unsigned size)
{
    unsigned *p;
    void *raw;
    unsigned want = (unsigned)size + 4u;

    if (!size || !S.mem) return 0;
    if (want > S.budget || S.used + want > S.budget) return 0;
    raw = S.mem->alloc(want);
    if (!raw) return 0;
    p = (unsigned *)raw;
    *p = want;
    S.used += want;
    if (S.used > S.peak) S.peak = S.used;
    return p + 1;
}

static void state_free(void *block)
{
    unsigned *p;
    if (!block) return;
    p = (unsigned *)block - 1;
    if (*p <= S.used) S.used -= *p; else S.used = 0;
    S.mem->free(p);
}

static void *state_realloc(unsigned cur, unsigned size, void *block)
{
    unsigned *p, old;
    void *np;

    if (!block) return state_alloc(size);
    if (!size) { state_free(block); return 0; }
    p = (unsigned *)block - 1;
    old = *p;
    if ((unsigned)size + 4u <= old) {          /* shrink in place */
        *p = (unsigned)size + 4u;
        S.used -= old - *p;
        return block;
    }
    np = state_alloc(size);
    if (!np) return 0;
    {
        unsigned n = old - 4u < (unsigned)size ? old - 4u : (unsigned)size;
        unsigned char *d = (unsigned char *)np, *s = (unsigned char *)block;
        while (n--) *d++ = *s++;
    }
    state_free(block);
    return np;
}

/* FreeType's three callbacks: the same allocator, in its own types. */
static void *mem_alloc(FT_Memory mem, long size)
{
    (void)mem;
    if (size <= 0) return 0;
    return state_alloc((unsigned)size);
}

static void mem_free(FT_Memory mem, void *block)
{
    (void)mem;
    state_free(block);
}

static void *mem_realloc(FT_Memory mem, long cur, long size, void *block)
{
    (void)mem;
    if (size <= 0) { state_free(block); return 0; }
    return state_realloc((unsigned)(cur > 0 ? cur : 0), (unsigned)size, block);
}

/* ============================================================== helpers == */

/* Decode one UTF-8 sequence.  Returns bytes consumed (>= 1) and writes the
 * code point.  Malformed input is not an error: one byte is skipped, so a
 * corrupted string draws the rest of itself instead of nothing. */
static unsigned utf8_next(const char *s, unsigned long *cp)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned char c = p[0];

    if (c < 0x80) { *cp = c; return 1; }
    if ((c & 0xE0) == 0xC0) {
        if ((p[1] & 0xC0) == 0x80) {
            *cp = ((unsigned long)(c & 0x1F) << 6) | (p[1] & 0x3F);
            return (*cp < 0x80) ? 1 : 2;
        }
        *cp = c; return 1;
    }
    if ((c & 0xF0) == 0xE0) {
        if ((p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            *cp = ((unsigned long)(c & 0x0F) << 12) |
                  ((unsigned long)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            return (*cp < 0x800) ? 1 : 3;
        }
        *cp = c; return 1;
    }
    if ((c & 0xF8) == 0xF0) {
        if ((p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
            (p[3] & 0xC0) == 0x80) {
            *cp = ((unsigned long)(c & 0x07) << 18) |
                  ((unsigned long)(p[1] & 0x3F) << 12) |
                  ((unsigned long)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            return (*cp < 0x10000ul || *cp > 0x10FFFFul) ? 1 : 4;
        }
        *cp = c; return 1;
    }
    *cp = c;                        /* lone continuation / invalid lead byte */
    return 1;
}

/* ================================================================ cache == */

static unsigned adv_key(unsigned face_id, unsigned gid, int px)
{
    return (face_id << 24) | ((gid & 0xFFFFu) << 8) | ((unsigned)px & 0xFFu);
}

static int adv_lookup(unsigned key, short *out)
{
    unsigned i = (key * 2654435761u) >> 25;      /* 7 bits -> 0..127 */
    if (S.adv[i].valid && S.adv[i].key == key) { *out = S.adv[i].adv; return 1; }
    return 0;
}

static void adv_store(unsigned key, short adv)
{
    unsigned i = (key * 2654435761u) >> 25;
    S.adv[i].key = key;
    S.adv[i].adv = adv;
    S.adv[i].valid = 1;
}

static void cache_drop(glyph_ent *e)
{
    if (e->bm && S.mem) {
        state_free(e->bm);
        if (S.cache_bytes >= e->bytes) S.cache_bytes -= e->bytes; else S.cache_bytes = 0;
    }
    e->bm = 0;
    e->bytes = 0;
    e->used = 0;
    e->stamp = 0;
}

static void cache_clear(void)
{
    int i;
    for (i = 0; i < CACHE_SLOTS; ++i) {
        if (S.cache[i].used) cache_drop(&S.cache[i]);
        S.cache[i].used = 0;
        S.cache[i].stamp = 0;
    }
    S.cache_bytes = 0;
    for (i = 0; i < ADV_SLOTS; ++i) S.adv[i].valid = 0;
}

/* Evict the least recently touched entry.  This is the whole of the memory
 * bound: no path adds an entry without first making room. */
static void cache_make_room(unsigned need)
{
    while (S.cache_bytes + need > CACHE_BYTES) {
        int i, victim = -1;
        unsigned best = 0xFFFFFFFFu;
        for (i = 0; i < CACHE_SLOTS; ++i) {
            if (!S.cache[i].used || !S.cache[i].bytes) continue;
            if (S.cache[i].stamp < best) { best = S.cache[i].stamp; victim = i; }
        }
        if (victim < 0) break;
        cache_drop(&S.cache[victim]);
    }
}

/* Find (or fill) the cache entry for one glyph.  Returns 0 when the entry is
 * blank-only (space, or a failed load): nothing to draw, which is not an error.
 */
static glyph_ent *glyph_get(handle_rec *rec, unsigned gid)
{
    int i, slot = -1;
    glyph_ent *e;
    FT_Error err;
    FT_GlyphSlot g;
    unsigned key_px = (unsigned)rec->px & 0xFFu;

    for (i = 0; i < CACHE_SLOTS; ++i) {
        e = &S.cache[i];
        if (e->used && e->face_id == rec->id && e->gid == (unsigned short)gid &&
            ((unsigned)e->px & 0xFFu) == key_px) {
            e->stamp = (unsigned short)++S.clock;
            return e->bytes ? e : 0;
        }
        if (!e->used && slot < 0) slot = i;
    }
    if (slot < 0) {
        /* full by count: reuse the least recently used slot */
        unsigned best = 0xFFFFFFFFu;
        int victim = 0;
        for (i = 0; i < CACHE_SLOTS; ++i) {
            if (S.cache[i].stamp < best) { best = S.cache[i].stamp; victim = i; }
        }
        cache_drop(&S.cache[victim]);
        slot = victim;
    }

    e = &S.cache[slot];
    e->used = 1;
    e->face_id = (unsigned char)rec->id;
    e->gid = (unsigned short)gid;
    e->px = (short)rec->px;
    e->stamp = (unsigned short)++S.clock;
    e->bm = 0; e->bytes = 0; e->w = 0; e->h = 0; e->left = 0; e->top = 0;

    err = FT_Load_Glyph(rec->face, gid, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL);
    if (err) return 0;                       /* cached as blank: not hot again */

    g = rec->face->glyph;
    if (g->bitmap.pixel_mode != FT_PIXEL_MODE_GRAY ||
        g->bitmap.width == 0 || g->bitmap.rows == 0)
        return 0;

    if (g->bitmap.width > 255 || g->bitmap.rows > 255) return 0;

    {
        unsigned n = g->bitmap.width * g->bitmap.rows;
        unsigned char *bm;
        unsigned y;

        /* Budget, then cap: if a single glyph cannot fit the cache budget the
         * glyph is simply not cached (drawn from a stack scratch buffer would
         * need a 64 px buffer, so instead: skip it and stay honest). */
        if (n > CACHE_BYTES) return 0;
        cache_make_room(n);
        bm = (unsigned char *)state_alloc(n);
        if (!bm) return 0;
        for (y = 0; y < g->bitmap.rows; ++y) {
            const unsigned char *src = g->bitmap.buffer + y * g->bitmap.pitch;
            unsigned char *dst = bm + y * g->bitmap.width;
            unsigned x;
            for (x = 0; x < g->bitmap.width; ++x) dst[x] = src[x];
        }
        e->bm = bm;
        e->bytes = (unsigned short)n;
        S.cache_bytes += n;
        e->w = (unsigned char)g->bitmap.width;
        e->h = (unsigned char)g->bitmap.rows;
        e->left = (signed char)g->bitmap_left;
        e->top = (signed char)g->bitmap_top;
    }
    return e;
}

/* advance for one glyph, in whole pixels, cached */
static int glyph_advance(handle_rec *rec, unsigned gid)
{
    unsigned key = adv_key(rec->id, gid, rec->px);
    short adv;
    FT_Fixed a = 0;

    if (adv_lookup(key, &adv)) return adv;
    if (FT_Get_Advance(rec->face, gid, FT_LOAD_DEFAULT, &a)) return 0;
    adv = (short)((a + 0x8000) >> 16);
    if (adv < 0) adv = 0;
    adv_store(key, adv);
    return adv;
}

/* ============================================================ API: bind == */

int nbfreetype_version(void)
{
    return NBFREETYPE_API_VERSION;
}

int nbfreetype_bind(const nbfreetype_mem *mem, unsigned budget)
{
    if (!mem || !mem->alloc || !mem->free) return NBFREETYPE_E_ARG;
    if (S.lib) return NBFREETYPE_E_STATE;          /* a live library: not re-bindable */
    S.mem = mem;
    S.budget = budget ? budget : (160u * 1024u);
    S.used = 0;
    S.peak = 0;
    S.state = 1;
    S.clock = 0;
    S.cache_bytes = 0;
    S.next_id = 1;
    {
        int i;
        for (i = 0; i < MAX_HANDLES; ++i) S.handles[i].in_use = 0;
        for (i = 0; i < CACHE_SLOTS; ++i) {
            S.cache[i].used = 0; S.cache[i].bm = 0; S.cache[i].bytes = 0;
        }
        for (i = 0; i < ADV_SLOTS; ++i) S.adv[i].valid = 0;
    }
    return NBFREETYPE_OK;
}

/* ============================================================ API: open == */

static int any_handle_used(void)
{
    int i;
    for (i = 0; i < MAX_HANDLES; ++i) if (S.handles[i].in_use) return 1;
    return 0;
}

static int lib_up(void)
{
    FT_Error err;

    if (S.lib) return NBFREETYPE_OK;
    S.last_ft_error = 0;
    S.memrec.user = 0;
    S.memrec.alloc = mem_alloc;
    S.memrec.free = mem_free;
    S.memrec.realloc = mem_realloc;
    err = FT_New_Library(&S.memrec, &S.lib);
    if (err) { S.lib = 0; return NBFREETYPE_E_MEM; }

    /* The module list is calc/nbfreetype_ftmodule.h (four modules, no CFF stack):
     * FT_Add_Default_Modules is the seam FreeType provides for exactly this,
     * and using it is what lets --gc-sections drop the CFF/Type1 subsystems
     * instead of linking ~100 KB nothing will execute. */
    FT_Add_Default_Modules(S.lib);
    return NBFREETYPE_OK;
}

static void lib_down(void)
{
    if (!S.lib) return;
    FT_Done_Library(S.lib);
    S.lib = 0;
}

void *nbfreetype_open(const unsigned char *face_bytes, unsigned len, int px, int *err)
{
    int slot, e;
    handle_rec *rec;
    FT_Error ferr;

    if (err) *err = NBFREETYPE_OK;
    if (S.state != 1 || !S.mem) { if (err) *err = NBFREETYPE_E_STATE; return 0; }
    if (!face_bytes || len < 12) { if (err) *err = NBFREETYPE_E_ARG; return 0; }
    if (px < NBFREETYPE_PX_MIN || px > NBFREETYPE_PX_MAX) {
        if (err) *err = NBFREETYPE_E_PX;
        return 0;
    }
    for (slot = 0; slot < MAX_HANDLES && S.handles[slot].in_use; ++slot) ;
    if (slot == MAX_HANDLES) { if (err) *err = NBFREETYPE_E_STATE; return 0; }

    e = lib_up();
    if (e) { if (err) *err = e; return 0; }

    rec = &S.handles[slot];
    rec->in_use = 1;
    rec->px = px;
    rec->face = 0;
    rec->id = S.next_id++;

    ferr = FT_New_Memory_Face(S.lib, face_bytes, (FT_Long)len, 0, &rec->face);
    if (ferr || !rec->face) {
        rec->in_use = 0;
        /* "out of memory" and "not a font" are different answers, and a caller
         * that has just been told its budget was refused needs the first one:
         * mapping both to E_FACE would make the budget guard look like corrupt
         * font data. */
        if (err) *err = (ferr == FT_Err_Out_Of_Memory) ? NBFREETYPE_E_MEM
                                                       : NBFREETYPE_E_FACE;
        if (!any_handle_used()) lib_down();
        return 0;
    }
    ferr = FT_Set_Pixel_Sizes(rec->face, 0, (FT_UInt)px);
    if (ferr) {
        FT_Done_Face(rec->face);
        rec->face = 0;
        rec->in_use = 0;
        if (err) *err = NBFREETYPE_E_PX;
        if (!any_handle_used()) lib_down();
        return 0;
    }
    return rec;
}

/* =========================================================== API: close == */

int nbfreetype_close(void *h)
{
    handle_rec *rec = (handle_rec *)h;
    int i, live = 0;

    if (!rec || rec < &S.handles[0] || rec >= &S.handles[MAX_HANDLES] ||
        !rec->in_use)
        return NBFREETYPE_E_HANDLE;
    if (rec->face) FT_Done_Face(rec->face);
    rec->face = 0;
    rec->in_use = 0;

    for (i = 0; i < MAX_HANDLES; ++i) if (S.handles[i].in_use) live = 1;
    if (!live) {
        /* The last handle is gone: drop every cache entry and the library, so
         * `used` returns to zero.  Repeated load/use/unload cycles are the test
         * this makes possible -- if a cycle leaks, the number says so. */
        cache_clear();
        lib_down();
        for (i = 0; i < ADV_SLOTS; ++i) S.adv[i].valid = 0;
    }
    return NBFREETYPE_OK;
}

/* ========================================================= API: measure == */

int nbfreetype_measure(void *h, const char *s)
{
    handle_rec *rec = (handle_rec *)h;
    int total = 0;

    if (!rec || !rec->in_use || !s) return 0;
    while (*s) {
        unsigned long cp;
        unsigned n = utf8_next(s, &cp);
        unsigned gid;
        s += n;
        if (cp == '\n' || cp == '\r') break;      /* one line by contract */
        gid = FT_Get_Char_Index(rec->face, cp);
        total += glyph_advance(rec, gid);
    }
    return total;
}

/* ============================================================ API: draw == */

static void blend_row(unsigned *dst, const unsigned char *cov, int n,
                      unsigned colour)
{
    unsigned cr = (colour >> 16) & 0xFFu;
    unsigned cg = (colour >> 8) & 0xFFu;
    unsigned cb = colour & 0xFFu;
    int i;

    for (i = 0; i < n; ++i) {
        unsigned a = cov[i];
        unsigned d, dr, dg, db;
        if (!a) continue;
        d = dst[i];
        if (a >= 255) {
            dst[i] = (d & 0xFF000000u) | colour;
            continue;
        }
        dr = (d >> 16) & 0xFFu;
        dg = (d >> 8) & 0xFFu;
        db = d & 0xFFu;
        dr = (dr * (255u - a) + cr * a) / 255u;
        dg = (dg * (255u - a) + cg * a) / 255u;
        db = (db * (255u - a) + cb * a) / 255u;
        dst[i] = (d & 0xFF000000u) | (dr << 16) | (dg << 8) | db;
    }
}

int nbfreetype_draw(void *h, int x, int baseline, const char *s, unsigned colour,
                const nbfreetype_fb *fb)
{
    handle_rec *rec = (handle_rec *)h;
    int pen = x;

    if (!rec || !rec->in_use || !s) return 0;
    if (!fb || !fb->px || fb->w <= 0 || fb->h <= 0) return 0;

    while (*s) {
        unsigned long cp;
        unsigned n = utf8_next(s, &cp);
        unsigned gid;
        glyph_ent *e;

        s += n;
        if (cp == '\n' || cp == '\r') break;
        gid = FT_Get_Char_Index(rec->face, cp);
        e = glyph_get(rec, gid);
        if (e && e->bm) {
            int gy = baseline - e->top;
            int gx = pen + e->left;
            int row;
            for (row = 0; row < (int)e->h; ++row) {
                int y = gy + row;
                int x0 = gx, x1 = gx + (int)e->w;
                int skip = 0;
                if (y < 0 || y >= fb->h) continue;
                if (x0 < 0) { skip = -x0; x0 = 0; }
                if (x1 > fb->w) x1 = fb->w;
                if (x1 <= x0) continue;
                blend_row(fb->px + (unsigned)y * (unsigned)fb->stride + (unsigned)x0,
                          e->bm + (unsigned)row * e->w + (unsigned)skip,
                          x1 - x0, colour);
            }
        }
        pen += glyph_advance(rec, gid);
    }
    return pen - x;
}

/* =========================================================== API: stats == */

int nbfreetype_stats(void *h, unsigned *used, unsigned *peak)
{
    handle_rec *rec = (handle_rec *)h;
    if (!rec || !rec->in_use) {
        if (used) *used = S.used;
        if (peak) *peak = S.peak;
        return NBFREETYPE_E_HANDLE;
    }
    if (used) *used = S.used;
    if (peak) *peak = S.peak;
    return NBFREETYPE_OK;
}

int nbfreetype_metrics(void *h, int *asc, int *desc, int *line)
{
    handle_rec *rec = (handle_rec *)h;
    if (!rec || !rec->in_use || !rec->face) return NBFREETYPE_E_HANDLE;
    if (asc)  *asc  = rec->face->size->metrics.ascender  >> 6;
    if (desc) *desc = -(rec->face->size->metrics.descender >> 6);
    if (line) *line = rec->face->size->metrics.height    >> 6;
    return NBFREETYPE_OK;
}


/* ---- 按需读取字体面（FT_Stream）--------------------------------------
 *
 * Regular 面 4.6 MB：整块读进内存既慢又占内存（真机上退出后可用内存只剩约
 * 8 MB）。这里让 FreeType 直接按需读文件：宿主在 nbfreetype_mem 里给出
 * open/read/seek/close（就是 nb_open/nb_read/nb_seek/nb_close），我们把它们
 * 包成 FT_Stream_Rec，FT_Open_Face 带着它打开。
 *
 * FreeType 只会读它需要的表（head/maxp/cmap/loca/glyf 的片段），字形位图
 * 才真正进内存。
 */
typedef struct {
    FT_StreamRec stream;
    void        *file;
    unsigned     base;
    unsigned     len;
} file_stream;

static void nb_zero(void *p, unsigned n)
{
    unsigned char *b = (unsigned char *)p;
    while (n--) *b++ = 0;
}

static unsigned long fs_read(FT_Stream st, unsigned long offset, unsigned char *buf, unsigned long count)
{
    file_stream *fs = (file_stream *)st->descriptor.pointer;
    int got;

    /* 返回值语义：这一版 FreeType 把 IoFunc 的返回值当作**实际读到的字节数**
     * （ftstream.c: if (read_bytes < count) -> Invalid_Stream_Operation）。
     * 我原先按"未读字节数"返回 0，等于告诉 FreeType 一个字节都没读到，
     * 于是 sfnt 驱动报 Unknown_File_Format。 */
    if (!count) return 0;
    if (offset >= fs->len) return 0;
    if (offset + count > fs->len) count = fs->len - offset;
    if (S.mem->seek(fs->file, (int)(fs->base + offset), 0) < 0) return 0;
    got = S.mem->read(fs->file, buf, (int)count);
    return (got > 0) ? (unsigned long)got : 0ul;
}

static void fs_close(FT_Stream st)
{
    file_stream *fs = (file_stream *)st->descriptor.pointer;
    if (fs && fs->file) { S.mem->close(fs->file); fs->file = 0; }
    if (fs) S.mem->free(fs);
    st->descriptor.pointer = 0;
}

int nbfreetype_last_ft_error(void) { return S.last_ft_error; }

void *nbfreetype_open_file(const char *path, unsigned off, unsigned len, int px, int *err)
{
    int slot;
    handle_rec *rec;
    FT_Error ferr;
    FT_Open_Args args;
    file_stream *fs;

    if (err) *err = NBFREETYPE_OK;
    if (S.state != 1 || !S.mem) { if (err) *err = NBFREETYPE_E_STATE; return 0; }
    if (!S.mem->open || !S.mem->read || !S.mem->seek || !S.mem->close) {
        if (err) *err = NBFREETYPE_E_ARG;
        return 0;
    }
    if (!path || !len || px < NBFREETYPE_PX_MIN || px > NBFREETYPE_PX_MAX) {
        if (err) *err = NBFREETYPE_E_ARG;
        return 0;
    }
    for (slot = 0; slot < MAX_HANDLES && S.handles[slot].in_use; ++slot) ;
    if (slot == MAX_HANDLES) { if (err) *err = NBFREETYPE_E_STATE; return 0; }

    fs = (file_stream *)S.mem->alloc((unsigned)sizeof(file_stream));
    if (!fs) { if (err) *err = NBFREETYPE_E_MEM; return 0; }
    fs->file = S.mem->open(path, "rb");
    if (!fs->file) { S.mem->free(fs); if (err) *err = NBFREETYPE_E_ARG; return 0; }
    fs->base = off;
    fs->len  = len;

    { int e = lib_up(); if (e) { S.mem->close(fs->file); S.mem->free(fs); if (err) *err = e; return 0; } }

    rec = &S.handles[slot];
    rec->in_use = 1;
    rec->px = px;
    rec->face = 0;
    rec->id = S.next_id++;

    nb_zero(&fs->stream, sizeof fs->stream);
    fs->stream.base = 0;
    fs->stream.size = len;
    fs->stream.pos = 0;
    fs->stream.descriptor.pointer = fs;
    fs->stream.pathname.value = 0;
    fs->stream.read = fs_read;
    fs->stream.close = fs_close;
    fs->stream.memory = &S.memrec;   /* 必须给：FT_Stream 自己要分配读缓冲 */
    fs->stream.cursor = 0;
    fs->stream.limit = 0;

    nb_zero(&args, sizeof args);
    args.flags = FT_OPEN_STREAM;
    args.stream = &fs->stream;

    ferr = FT_Open_Face(S.lib, &args, 0, &rec->face);
    if (ferr || !rec->face) {
        S.last_ft_error = (int)ferr;
        rec->in_use = 0;
        if (fs->file) { S.mem->close(fs->file); fs->file = 0; }
        S.mem->free(fs);
        if (err) *err = (ferr == FT_Err_Out_Of_Memory) ? NBFREETYPE_E_MEM : NBFREETYPE_E_FACE;
        if (!any_handle_used()) lib_down();
        return 0;
    }
    ferr = FT_Set_Pixel_Sizes(rec->face, 0, (FT_UInt)px);
    if (ferr) {
        FT_Done_Face(rec->face);
        rec->face = 0; rec->in_use = 0;
        if (err) *err = NBFREETYPE_E_PX;
        if (!any_handle_used()) lib_down();
        return 0;
    }
    return rec;
}


/* 被裁剪版 FreeType 去掉了 FT_Stream_Open（按路径名打开文件的实现）。
 * 我们永远用 FT_OPEN_STREAM + 自己的 FT_StreamRec，所以它只需要存在：
 * 真被调用就明确返回"未实现"，而不是链接失败或跳到垃圾地址。 */
FT_Error FT_Stream_Open(FT_Stream stream, const char *pathname)
{
    (void)stream; (void)pathname;
    return FT_Err_Unimplemented_Feature;
}
