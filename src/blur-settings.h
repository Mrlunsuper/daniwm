/* Blur behind windows: settings (daniwm -> dani-comp).
 * Words: version, WM owner, strength 1..4. */
#ifndef DANIWM_BLUR_SETTINGS_H
#define DANIWM_BLUR_SETTINGS_H

#define BLUR_SETTINGS_ATOM "_DANIWM_BLUR_SETTINGS_V1"
#define BLUR_SETTINGS_VERSION 1
#define BLUR_STRENGTH_MIN 1
#define BLUR_STRENGTH_MAX 4
#define BLUR_STRENGTH_DEFAULT 3

static inline int blur_settings_valid(const unsigned long *p, unsigned long n,
                                      unsigned long extra, unsigned long owner) {
    return p && n == 3 && !extra && owner && p[0] == BLUR_SETTINGS_VERSION &&
        p[1] == owner && p[2] >= BLUR_STRENGTH_MIN && p[2] <= BLUR_STRENGTH_MAX;
}
#endif
