/* Per-character font fallback for daniwm and dani-run. */
#ifndef DANIWM_FONT_FALLBACK_H
#define DANIWM_FONT_FALLBACK_H
#include <X11/Xft/Xft.h>

#define FONT_FALLBACKS 16 /* open fallback fonts per program */

/* one bit per character that no mono font has */
typedef struct { unsigned char bit[0x110000 / 8]; } FontMisses;

static inline int font_is_color(const XftFont *f) {
    FcBool c = FcFalse;
    return FcPatternGetBool(f->pattern, FC_COLOR, 0, &c) == FcResultMatch && c;
}

/* Open the best installed font that has u, at the size of base. */
static inline XftFont *font_match_char(Display *d, int scr, XftFont *base, FcChar32 u, int mono) {
    FcPattern *want = FcPatternCreate(), *match = NULL;
    FcCharSet *cs = FcCharSetCreate();
    XftFont *f = NULL;
    double px;
    FcResult res;
    if (want && cs && FcCharSetAddChar(cs, u)) {
        FcPatternAddString(want, FC_FAMILY, (const FcChar8 *)"sans-serif");
        FcPatternAddCharSet(want, FC_CHARSET, cs);
        if (mono) FcPatternAddBool(want, FC_COLOR, FcFalse);
        if (FcPatternGetDouble(base->pattern, FC_PIXEL_SIZE, 0, &px) == FcResultMatch)
            FcPatternAddDouble(want, FC_PIXEL_SIZE, px);
        match = XftFontMatch(d, scr, want, &res);
    }
    if (match && !(f = XftFontOpenPattern(d, match))) FcPatternDestroy(match);
    if (cs) FcCharSetDestroy(cs);
    if (want) FcPatternDestroy(want);
    if (f && !XftCharExists(d, f, u)) { XftFontClose(d, f); f = NULL; }
    return f;
}

/* Font for u when base lacks it: an open fallback, else a new one, else base.
 * Color fonts come last, because Xft draws COLRv1 emoji as blanks. */
static inline XftFont *font_fallback(Display *d, int scr, XftFont *base, FcChar32 u,
                                     XftFont **fbs, int *n, FontMisses *m) {
    XftFont *f;
    if (u >= 0x110000) return base;
    unsigned char *mb = &m->bit[u / 8], flag = (unsigned char)(1u << (u % 8));
    int missed = *mb & flag; /* do not ask fontconfig again on each redraw */
    for (int i = 0; i < *n; i++)
        if (fbs[i] && XftCharExists(d, fbs[i], u) && !font_is_color(fbs[i])) return fbs[i];
    if (!missed) {
        if (*n < FONT_FALLBACKS && (f = font_match_char(d, scr, base, u, 1)))
            return fbs[(*n)++] = f;
        *mb |= flag;
    }
    for (int i = 0; i < *n; i++)
        if (fbs[i] && XftCharExists(d, fbs[i], u)) return fbs[i];
    if (!missed && *n < FONT_FALLBACKS && (f = font_match_char(d, scr, base, u, 0)))
        return fbs[(*n)++] = f;
    return base;
}
#endif
