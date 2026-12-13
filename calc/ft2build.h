/* ft2build.h -- the FreeType build config for nb-freetype.
 *
 * Identical to the calculator config in
 * nb-markdown/third_party/freetype/nmarkdown, with ONE change: the module list
 * names only the four modules nb-freetype registers.
 *
 * WHY: nmarkdown's list also registers CFF/Type1 (cff, psaux, pshinter,
 * psnames) because a markdown renderer may be handed any font on the machine.
 * nb-freetype is handed exactly three faces, all glyf-based TrueType, so those
 * subsystems are ~100 KB of code that would be linked into a module loaded
 * out of a 640 KB arena and never executed.  FreeType has a supported seam for
 * this (FT_CONFIG_MODULES_H); using it is smaller and more honest than a
 * hand-written list of extern declarations in nb-freetype.c.
 *
 * If a future face needs CFF, this file gains one line and the Makefile gains
 * one source -- nothing else changes.
 */
#ifndef NBTEXT_FT2BUILD_H_
#define NBTEXT_FT2BUILD_H_

#define FT_CONFIG_OPTIONS_H <nmarkdown_ftoption.h>
#define FT_CONFIG_MODULES_H <nbfreetype_ftmodule.h>

#include <freetype/config/ftheader.h>

#endif
