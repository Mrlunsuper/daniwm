/* Animation styles: settings (daniwm -> dani-comp).
 * Words: version, WM owner, workspace style, window style. */
#ifndef DANIWM_ANIMATION_STYLE_H
#define DANIWM_ANIMATION_STYLE_H

#define ANIMATION_STYLE_ATOM "_DANIWM_ANIMATION_STYLE_V1"
#define ANIMATION_STYLE_VERSION 1
#define WORKSPACE_STYLE_FADE 0
#define WORKSPACE_STYLE_SLIDE 1
#define WINDOW_STYLE_FADE 0
#define WINDOW_STYLE_BOUNCE 1

static inline int animation_style_valid(const unsigned long *p, unsigned long n,
                                        unsigned long extra, unsigned long owner) {
    return p && n == 4 && !extra && owner && p[0] == ANIMATION_STYLE_VERSION &&
        p[1] == owner && p[2] <= WORKSPACE_STYLE_SLIDE && p[3] <= WINDOW_STYLE_BOUNCE;
}
#endif
