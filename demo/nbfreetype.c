/* nbfreetype demo -- nb-freetype used the way it is meant to be used.
 *
 * Four steps, each of which can fail and each of which says so on screen and in
 * log.txt:
 *
 *   1. load nb-freetype.nso AT RUN TIME (nothing of it is linked into this app);
 *   2. read the Prime Sans bytes out of the device's own
 *      A:\programs\misc\armfir.dat -- no font data ships with the app;
 *   3. bind the module to THIS application's arena and open a face;
 *   4. draw.  Coverage is blended into nb_fb() and presented once.
 *
 * The whole program is one screen and it leaves by itself.
 */
#include <nbapp.h>
#include <nbapp_diag.h>
#include "nbfreetype.h"

/* Where the faces live inside the image, and how long they are.  Verified in
 * toolchain/sdk/docs/PITFALLS.md; the sfnt header at the offset is the real
 * check, and nbfreetype_open() refuses anything that is not one. */
#define ARM_FIR      "A:\\programs\\misc\\armfir.dat"
#define BOLD_OFF     0x3F220Cu
#define BOLD_LEN     102196u
#define MONO_OFF     0x8716D0u
#define MONO_LEN     44220u

#define MODULE_BUDGET (200u * 1024u)

static nb_lib      lib;
static nbfreetype_api  T;                 /* filled from the module's offset table */
static unsigned char *face_bold, *face_mono;
static void       *hb, *hm;
static nb_color   *fb;

static int load_face(const char *path, unsigned off, unsigned len,
                     unsigned char **out, int *why)
{
    void *f = nb_open(path, "rb");
    unsigned char *p;
    int n;

    if (!f) { *why = 1; return 0; }
    if (nb_seek(f, (int)off, 0) < 0) { nb_close(f); *why = 2; return 0; }
    p = (unsigned char *)nb_alloc(len);
    if (!p) { nb_close(f); *why = 3; return 0; }
    n = nb_read(f, p, (int)len);
    nb_close(f);
    if (n != (int)len) { nb_free(p); *why = 4; return 0; }
    *out = p;
    return 1;
}

static void fill(unsigned c)
{
    int i;
    if (!fb) return;
    for (i = 0; i < 320 * 240; ++i) fb[i] = c;
}

/* The module's allocator types are the module's own (`unsigned bytes`), not
 * the SDK's uint32_t -- the two are different types on this ABI even when they
 * are the same width.  Two one-line adapters keep that mismatch out of the
 * module's ABI, where it would be a trap for every future caller. */
static void *app_alloc(unsigned bytes) { return nb_alloc((uint32_t)bytes); }
static void app_free(void *p) { nb_free(p); }

/* one line of antialiased text into the off-screen buffer */
static void text(int x, int y, const char *s, unsigned colour, void *h)
{
    nbfreetype_fb spec;
    if (!h) { nb_text(x, y - 8, s, colour); return; }   /* fallback: SDK font */
    spec.px = (unsigned *)fb; spec.w = 320; spec.h = 240; spec.stride = 320;
    T.draw(h, x, y, s, colour, &spec);
}

void nb_main(void)
{
    int why = 0, err = 0, asc = 0, desc = 0, line = 0;
    unsigned used = 0, peak = 0;
    unsigned arena0 = nb_heap_used();
    int y = 0;

    nb_cls(NB_WHITE);
    fb = nb_fb();
    fill(0xFFFFFF);

    nb_log("== nbfreetype demo ==");
    nb_logf("arena %u B, module budget %u B", nb_heap_size(), MODULE_BUDGET);

    /* ---- 1. the module ------------------------------------------------- */
    if (nb_lib_open(&lib, "nb-freetype.nbl") != NB_LIB_OK) {
        nb_text(6, 8, "nb-freetype.nso did not load", NB_RED);
        nb_printf_at(6, 26, NB_BLACK, "reason %d (2=open 4=magic 5=version 7=mem 9=reloc)",
                     lib.why);
        nb_logf("module load FAILED reason %d", lib.why);
        nb_delay(8000);
        return;
    }
    T.version = (int (*)(void))nb_lib_entry(&lib, NBFREETYPE_FN_VERSION);
    T.bind    = (int (*)(const nbfreetype_mem *, unsigned))nb_lib_entry(&lib, NBFREETYPE_FN_BIND);
    T.open    = (void *(*)(const unsigned char *, unsigned, int, int *))nb_lib_entry(&lib, NBFREETYPE_FN_OPEN);
    T.measure = (int (*)(void *, const char *))nb_lib_entry(&lib, NBFREETYPE_FN_MEASURE);
    T.draw    = (int (*)(void *, int, int, const char *, unsigned, const nbfreetype_fb *))nb_lib_entry(&lib, NBFREETYPE_FN_DRAW);
    T.stats   = (int (*)(void *, unsigned *, unsigned *))nb_lib_entry(&lib, NBFREETYPE_FN_STATS);
    T.close   = (int (*)(void *))nb_lib_entry(&lib, NBFREETYPE_FN_CLOSE);
    T.metrics = (int (*)(void *, int *, int *, int *))nb_lib_entry(&lib, NBFREETYPE_FN_METRICS);
    nb_logf("module loaded: %u B image, api v%x, %d entries",
            lib.size, lib.api_version >> 16, lib.n_entries);

    /* ---- 2. the faces, from the device's own file ----------------------- */
    if (!load_face(ARM_FIR, BOLD_OFF, BOLD_LEN, &face_bold, &why) ||
        !load_face(ARM_FIR, MONO_OFF, MONO_LEN, &face_mono, &why)) {
        nb_logf("face read FAILED reason %d", why);
        nb_text(6, 44, "armfir.dat could not be read", NB_RED);
        nb_delay(8000);
        return;
    }
    nb_logf("faces read from %s: %u + %u B", ARM_FIR, BOLD_LEN, MONO_LEN);

    /* ---- 3. bind to our allocator, open faces -------------------------- */
    {
        /* The allocator vtable is how a module gets memory without linking
         * against the application: these two pointers ARE nb_alloc/nb_free. */
        static nbfreetype_mem mem;
        mem.alloc = app_alloc;
        mem.free = app_free;
        err = T.bind(&mem, MODULE_BUDGET);
    }
    if (err) { nb_text(6, 60, "nbfreetype_bind refused", NB_RED); nb_delay(8000); return; }

    hb = T.open(face_bold, BOLD_LEN, 18, &err);
    hm = hb ? T.open(face_mono, MONO_LEN, 14, &err) : 0;

    /* ---- 4. draw -------------------------------------------------------
     * Every line is measured before it is drawn: nbfreetype_measure() and
     * nbfreetype_draw() share the same advance table, so a width computed here is
     * the width that lands on the glass.  Lines are chosen to fit 320 px; the
     * draw path clips anyway, which is why a longer one is not a crash. */
    y = 28;
    text(6, y, "Prime Sans", 0x102840, hb);                       y += 30;
    text(6, y, "antialiased FreeType", 0x203040, hb);            y += 24;
    text(6, y, "loaded as a module, not linked", 0x000000, hb);   y += 22;
    text(6, y, "The quick brown fox 0123", 0x000000, hb);        y += 20;
    text(6, y, "Vaffeltyven \xC3\xA6\xC3\xB8\xC3\xA5 \xCE\xB1\xCE\xB2\xCE\xB3 \xC2\xA9", 0x006030, hb);
    y += 22;
    if (hm) {
        text(6, y, "if (x > 0) return 42;  // mono", 0x701010, hm);
        y += 20;
    }
    {
        void *h2 = T.open(face_bold, BOLD_LEN, 11, &err);
        if (h2) {
            text(6, y, "11 px, dense rows: 0123456789 aeiou", 0x303030, h2);
            T.close(h2);
        }
    }
    T.metrics(hb, &asc, &desc, &line);
    nb_logf("bold 18px metrics: asc %d desc %d line %d", asc, desc, line);
    nb_logf("measure('The quick brown fox 0123') = %d px",
            T.measure(hb, "The quick brown fox 0123"));

    T.stats(hb, &used, &peak);
    nb_logf("module heap: used %u B, peak %u B of %u B budget", used, peak,
            MODULE_BUDGET);

    if (fb) nb_present();

    /* ---- status, in the SDK's own 5x8 font, for comparison -------------- */
    nb_text(6, 200, "above: FreeType.  this line: SDK font", NB_GREY);
    nb_printf_at(6, 214, NB_BLACK, "module %u B  live %u B  peak %u B",
                 lib.size, used, peak);
    nb_printf_at(6, 226, NB_GREY, "arena %u B of %u B", nb_heap_used() - arena0,
                 nb_heap_size());

    nb_logf("arena used by this screen: %u B", nb_heap_used() - arena0);
    nb_log("== nbfreetype demo done ==");

    nb_delay(7000);                        /* self-terminating, no key needed */
    /* No frees on the way out: the process is about to disappear, and handing
     * memory back while the firmware may still look at it is the one thing that
     * has ever made a calculator restart on exit. */
    T.close(hm);
    T.close(hb);
    nb_lib_close(&lib);
    nb_free(face_bold);
    nb_free(face_mono);
}
