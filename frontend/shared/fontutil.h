#ifndef __SHARED__FONTUTIL_H__
#define __SHARED__FONTUTIL_H__

#include <fontconfig/fontconfig.h>

typedef struct FontUtil {
    FcConfig *fc_config;
} FontUtil;

typedef struct Dpi {
    float d, h, v;
} Dpi;

void futil_config_create(FontUtil *);
char *futil_filepath(const FontUtil *, const Dpi *, const char *, const char *,
                     int *);
void futil_config_destroy(FontUtil *);

#endif // __SHARED__FONTUTIL_H__
