/* nbfreetype.h -- the ABI of nb-freetype.nso, the standalone FreeType renderer.
 *
 * THE SHAPE OF THIS INTERFACE IS THE POINT.  nb-freetype is a *separately loaded*
 * module: nothing in it is linked into the caller, and there is no symbol
 * resolution at run time.  The caller opens the module file, the runtime
 * relocates it once, and every function is reached by INDEX through the module
 * header's entry-offset table:
 *
 *     nb_lib_open_req(&lib, "nb-freetype.nbl", NBL_VER(1, 0));
 *     fn = (type)nb_lib_entry(m, NBFREETYPE_FN_OPEN);   -- offset, added to base
 *
 * The indexes below are part of the ABI: append only, never reorder.  `version`
 * lets a caller refuse a module whose table it does not understand.
 *
 * MEMORY IS THE CALLER'S.  A module cannot call nb_alloc(): that symbol lives
 * in the application, and the module was not linked against it.  So the caller
 * hands the module a two-function allocator vtable (nbfreetype_bind) and the module
 * routes every FreeType allocation through it -- never through libc, which does
 * not exist this far down.  The module enforces a hard byte budget on itself so
 * a big face cannot eat the application's arena silently.
 *
 * Face bytes are also the caller's: nbfreetype_open() takes a pointer to the sfnt
 * image (read out of the device's own A:\programs\misc\armfir.dat) and never
 * copies it.  No font data is distributed with this library.
 */
#ifndef NBFREETYPE_H
#define NBFREETYPE_H

/* api_version stored in the module header: major in the high half, minor in the
 * low half.  The runtime refuses a module whose MAJOR it does not know; a minor
 * bump may only add entries at the end of the table. */
#define NBFREETYPE_API_MAJOR   1
#define NBFREETYPE_API_MINOR   0
#define NBFREETYPE_API_VERSION ((NBFREETYPE_API_MAJOR << 16) | NBFREETYPE_API_MINOR)

/* ---- entry indexes: append only ---------------------------------------- */
enum {
    NBFREETYPE_FN_VERSION = 0,   /* int  version(void)                        */
    NBFREETYPE_FN_BIND,          /* int  bind(const nbfreetype_mem*, unsigned)    */
    NBFREETYPE_FN_OPEN,          /* void*open(const unsigned char*, unsigned,
                                        int px, int *err)                  */
    NBFREETYPE_FN_MEASURE,       /* int  measure(void *h, const char *utf8)   */
    NBFREETYPE_FN_DRAW,          /* int  draw(void *h, int x, int baseline,
                                        const char*, unsigned colour,
                                        const nbfreetype_fb*)                  */
    NBFREETYPE_FN_STATS,         /* int  stats(void *h, unsigned *used,
                                                    unsigned *peak)        */
    NBFREETYPE_FN_CLOSE,         /* int  close(void *h)                       */
    NBFREETYPE_FN_METRICS,       /* int  metrics(void *h, int *asc, int *desc,
                                              int *line)                   */
    NBFREETYPE_FN_OPEN_FILE,     /* void*open_file(path, off, len, px, int*)  */
    NBFREETYPE_FN_LAST_FT_ERROR, /* int last_ft_error(void)                   */
    NBFREETYPE_FN_PROBE,
    NBFREETYPE_FN_PROBE2,         /* int probe(path, off, len)  -- 诊断        */
    NBFREETYPE_FN_COUNT
};

/* ---- error codes -------------------------------------------------------- */
enum {
    NBFREETYPE_OK       = 0,
    NBFREETYPE_E_STATE  = 1,   /* bind() not called, or module out of handles */
    NBFREETYPE_E_ARG    = 2,   /* null pointer / zero length / silly pixel size */
    NBFREETYPE_E_MEM    = 3,   /* the caller's allocator said no */
    NBFREETYPE_E_BUDGET = 4,   /* the module's own byte budget said no */
    NBFREETYPE_E_FACE   = 5,   /* FreeType refused the bytes: not an sfnt */
    NBFREETYPE_E_PX     = 6,   /* pixel size out of the supported range */
    NBFREETYPE_E_HANDLE = 7    /* bad/closed handle */
};

/* The caller's allocator.  Both functions behave like malloc/free; free(NULL)
 * must be a no-op.  In an nbapp these are nb_alloc/nb_free, so the firmware's
 * heap sees one carve-out per session and every byte below is accounted. */
typedef struct nbfreetype_mem {
    void *(*alloc)(unsigned bytes);
    void  (*free)(void *p);
    /* 文件回调（可选）：给了它们，nbfreetype_open_file() 就能按需读取字体面，
     * 不必把整个 4.6 MB 的 Regular 面读进内存。宿主直接传 nb_open/nb_read/
     * nb_seek/nb_close 即可。 */
    void *(*open)(const char *name, const char *mode);
    int   (*read)(void *f, void *dst, int bytes);
    int   (*seek)(void *f, int off, int whence);
    void  (*close)(void *f);
} nbfreetype_mem;

/* A destination framebuffer: 32bpp 0x00RRGGBB, `stride` words per row.
 * Passing nb_fb() from the SDK with w=320 h=240 stride=320 is the normal case;
 * the spec is explicit so a caller can also render into a sub-rectangle. */
typedef struct nbfreetype_fb {
    unsigned *px;
    int w, h, stride;
} nbfreetype_fb;

/* Pixel sizes the module accepts.  6..64 covers the UI's 8..26 px range with
 * room either side; beyond that the per-glyph cache stops being bounded by a
 * sane amount of memory. */
#define NBFREETYPE_PX_MIN 6
#define NBFREETYPE_PX_MAX 64


/* ---- the table, spelled out --------------------------------------------
 * A caller builds this from the module's entry offsets once, then codes
 * against named fields instead of remembering indexes. */
struct nbfreetype_fb;                       /* forward: defined above, in order */

typedef struct nbfreetype_api {
    int   (*version)(void);
    int   (*bind)(const nbfreetype_mem *mem, unsigned budget);
    void *(*open)(const unsigned char *face, unsigned len, int px, int *err);
    int   (*measure)(void *h, const char *utf8);
    int   (*draw)(void *h, int x, int baseline, const char *utf8,
                  unsigned colour, const nbfreetype_fb *fb);
    int   (*stats)(void *h, unsigned *used, unsigned *peak);
    int   (*close)(void *h);
    int   (*metrics)(void *h, int *asc, int *desc, int *line);
    void *(*open_file)(const char *path, unsigned off, unsigned len, int px, int *err);
    int   (*last_ft_error)(void);

} nbfreetype_api;

/* Inside the module (and in the host test) the functions are real symbols.
 * Anywhere else they are NOT linked in -- the whole point of the module -- so
 * declaring them would only produce phantom calls. */
#if defined(NBFREETYPE_IMPLEMENTATION) || defined(NBFREETYPE_HOSTTEST)
int   nbfreetype_version(void);
int   nbfreetype_bind(const nbfreetype_mem *mem, unsigned budget);
void *nbfreetype_open(const unsigned char *face, unsigned len, int px, int *err);
int   nbfreetype_measure(void *h, const char *utf8);
int   nbfreetype_draw(void *h, int x, int baseline, const char *utf8,
                  unsigned colour, const nbfreetype_fb *fb);
int   nbfreetype_stats(void *h, unsigned *used, unsigned *peak);
int   nbfreetype_close(void *h);
int   nbfreetype_metrics(void *h, int *asc, int *desc, int *line);
void *nbfreetype_open_file(const char *path, unsigned off, unsigned len, int px, int *err);
int   nbfreetype_last_ft_error(void);

#endif

#endif /* NBFREETYPE_H */
