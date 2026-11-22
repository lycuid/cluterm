#define _POSIX_C_SOURCE 200809l
#include "fontutil.h"
#include <assert.h>
#include <cluterm/debug.h>
#include <string.h>

void futil_init(FontUtil *futil)
{
    assert(futil != NULL);
    if (futil->fc_config)
        FcConfigDestroy(futil->fc_config);
    futil->fc_config = FcInitLoadConfigAndFonts();
}

char *futil_filepath(const FontUtil *fconf, const Dpi *dpi, const char *family,
                     const char *style, int *size)
{
    assert(strlen(family) > 0);
    assert(strlen(style) > 0);
    assert(size && *size > 0);

    FcPattern *pat_want = FcPatternCreate();

    FcPatternAddString(pat_want, FC_FAMILY, (const FcChar8 *)family);
    FcPatternAddString(pat_want, FC_STYLE, (const FcChar8 *)style);
    FcPatternAddDouble(pat_want, FC_SIZE, (double)*size);
    if (dpi && dpi->h > 0)
        FcPatternAddDouble(pat_want, FC_DPI, (double)dpi->h);

    FcConfigSubstitute(fconf->fc_config, pat_want, FcMatchPattern);
    FcDefaultSubstitute(pat_want);

    FcResult res;
    FcPattern *pat_got = FcFontMatch(fconf->fc_config, pat_want, &res);
    FcPatternDestroy(pat_want);

    char *file = NULL;
    if (pat_got &&
        FcPatternGetInteger(pat_got, FC_SIZE, 0, size) == FcResultMatch &&
        FcPatternGetString(pat_got, FC_FILE, 0, (FcChar8 **)&file) ==
            FcResultMatch) {
        debug_1("font file: %s (%d).\n", file, *size);
        file = strdup(file);
    }
    FcPatternDestroy(pat_got); // free's up the allocated font file string.
    return file;
}

void futil_destroy(FontUtil *futil)
{
    if (futil && futil->fc_config)
        FcConfigDestroy(futil->fc_config);
    FcFini();
}
