#include "gestures.h"
#include "state.h"
#include <stdio.h>
#ifndef DANIWM_NO_GESTURES
#include <X11/extensions/XInput2.h>
#endif

#if !defined(DANIWM_NO_GESTURES) && defined(XI_GestureSwipeBegin) && defined(XIGestureSwipeEventCancelled)
#include "state.h"
#include "client.h"
#include "swipe.h"
#include "overview.h"
#include "xerr.h"
#include "keys.h"
#include "animation-style.h"
#include "workspace-animation.h"
#include <math.h>
#include <string.h>

/* Finger travel for a whole-screen slide, in gesture delta units. */
#define TRACK_DISTANCE 400.0
/* Horizontal travel that starts a tracked slide. */
#define TRACK_START 10.0

static Swipe swipe;
static int supported, active, xi_major, xi_minor;
/* Tracked slide: the switch happens early and the slide follows the fingers.
 * dir 1 = fingers and picture move left. */
static struct {
    int on, from, to, dir;
    uint32_t sequence;
    double dx, last_dx;
} track;

static double track_pos(void) { return -track.dir * track.dx / TRACK_DISTANCE; }
/* Past the threshold, and the last move did not clearly go back. */
static int track_passed(void) {
    return track_pos() * TRACK_DISTANCE >= SWIPE_THRESHOLD &&
        -track.dir * track.last_dx >= -fmax(2.0, SWIPE_THRESHOLD * 0.1);
}
/* Commit: dani-comp finishes the slide from the finger position. Else
 * switch back; the slide turns around from where it is. */
static void track_finish(int commit) {
    if (!track.on) return;
    track.on = 0;
    if (commit || curws != track.to)
        animation_workspace_track(track.sequence, WORKSPACE_TRACK_RELEASE, track.dir, track_pos());
    else
        view(track.from);
}
/* Switch now when a slide can follow the fingers; else End decides as before. */
static void track_try_start(Time time) {
    double dx = swipe.total_dx, dy = swipe.total_dy;
    if (WORKSPACE_STYLE != WORKSPACE_STYLE_SLIDE || overview_is_open() || overview_committing() ||
        fabs(dx) < TRACK_START || fabs(dx) < 2.0 * fabs(dy)) return;
    int target = swipe_target(curws, NWS, dx < 0 ? SWIPE_LEFT : SWIPE_RIGHT,
                              SWIPE_WRAP, SWIPE_REVERSE);
    if (target < 0 || target == curws || !animation_workspace_can_prepare(curws, target)) return;
    memset(&track, 0, sizeof(track));
    track.on = 1; track.from = curws; track.to = target; track.dir = dx < 0 ? 1 : -1;
    last_evtime = time;
    animation_workspace_sequence = 0;
    view(target);
    track.sequence = animation_workspace_sequence;
    track.dx = dx;
    if (SWIPE_DEBUG)
        fprintf(stderr, "daniwm: swipe track start from=%d to=%d sequence=%u\n",
                track.from, track.to, track.sequence);
}

void gestures_reset(const char *reason) {
    if (SWIPE_DEBUG && swipe.active)
        fprintf(stderr, "daniwm: swipe reset device=%d source=%d reason=%s dx=%g dy=%g\n",
                swipe.device, swipe.source, reason, swipe.total_dx, swipe.total_dy);
    swipe_reset(&swipe);
    /* A drag holds a window of the new workspace: stay there. */
    track_finish(!strcmp(reason, "drag") || track_passed());
}

void gestures_configure(void)
{
    unsigned char masters[XIMaskLen(XI_LASTEVENT)] = {0};
    unsigned char devices[XIMaskLen(XI_LASTEVENT)] = {0};
    XIEventMask masks[] = {
        {XIAllMasterDevices, sizeof masters, masters},
        {XIAllDevices, sizeof devices, devices}
    };
    XIGrabModifiers mods = {XIAnyModifier, 0};
    int status, clean, grab = -1;
    gestures_reset("config-reload");
    active = 0;
    if (!supported) {
        if (SWIPE_DEBUG) fprintf(stderr, "daniwm: swipe configure XI=%d.%d supported=0 enabled=%d active=0 status=not-attempted trap=not-attempted\n", xi_major, xi_minor, SWIPE_ENABLED);
        return;
    }
    if (SWIPE_ENABLED) {
        XISetMask(masters, XI_GestureSwipeBegin);
        XISetMask(masters, XI_GestureSwipeUpdate);
        XISetMask(masters, XI_GestureSwipeEnd);
        XISetMask(masters, XI_DeviceChanged);
        XISetMask(devices, XI_HierarchyChanged);
    }
    /* Wildcard selectors are distinct from the explicit master selectors used
     * for raw-button observation. Never replace those masks. */
    trap_errors(dpy);
    XIUngrabSwipeGestureBegin(dpy, XIAllMasterDevices, root, 1, &mods);
    status = XISelectEvents(dpy, root, masks, 2);
    /* Root passive grab: apps that select swipes on their own window
     * (Qt6, e.g. Telegram) would otherwise take them before root. */
    if (SWIPE_ENABLED && status == Success) {
        XIEventMask grab_mask = {XIAllMasterDevices, sizeof masters, masters};
        mods.status = XIGrabSuccess;
        grab = XIGrabSwipeGestureBegin(dpy, XIAllMasterDevices, root, XIGrabModeAsync,
                                       XIGrabModeAsync, False, &grab_mask, 1, &mods);
        if (grab == 0 && mods.status != XIGrabSuccess) grab = 1;
    }
    clean = untrap_errors(dpy);
    active = SWIPE_ENABLED && status == Success && clean;
    if (SWIPE_DEBUG) fprintf(stderr, "daniwm: swipe configure XI=%d.%d supported=%d enabled=%d active=%d status=%d grab=%d trap-clean=%d\n", xi_major, xi_minor, supported, SWIPE_ENABLED, active, status, grab, clean);
}

void gestures_init(int major, int minor)
{
    xi_major = major; xi_minor = minor;
    supported = major > 2 || (major == 2 && minor >= 4);
    gestures_configure();
}

void gestures_event(XGenericEventCookie *cookie)
{
    XIGestureSwipeEvent *ev;
    SwipeEvent input;
    Swipe ended;
    SwipeDirection direction;
    int target, current, open;
    const char *action = "unchanged";
    if (!cookie || !cookie->data) return;
    if (cookie->evtype == XI_HierarchyChanged || cookie->evtype == XI_DeviceChanged) {
        if (SWIPE_DEBUG) {
            if (cookie->evtype == XI_DeviceChanged) {
                XIDeviceChangedEvent *changed = cookie->data;
                fprintf(stderr, "daniwm: swipe device-change device=%d source=%d reason=%d\n", changed->deviceid, changed->sourceid, changed->reason);
            } else {
                XIHierarchyEvent *changed = cookie->data;
                fprintf(stderr, "daniwm: swipe hierarchy-change flags=%d count=%d\n", changed->flags, changed->num_info);
            }
        }
        gestures_reset(cookie->evtype == XI_DeviceChanged ? "device-change" : "hierarchy-change");
        return;
    }
    if (!active || !SWIPE_ENABLED || drag.win != None) {
        gestures_reset(drag.win != None ? "drag" : "inactive");
        return;
    }
    if (cookie->evtype != XI_GestureSwipeBegin &&
        cookie->evtype != XI_GestureSwipeUpdate &&
        cookie->evtype != XI_GestureSwipeEnd) return;
    ev = cookie->data;
    input = (SwipeEvent){
        .phase = cookie->evtype == XI_GestureSwipeBegin ? SWIPE_BEGIN :
                 cookie->evtype == XI_GestureSwipeUpdate ? SWIPE_UPDATE : SWIPE_END,
        .device = ev->deviceid, .source = ev->sourceid, .fingers = ev->detail,
        .dx = ev->delta_x, .dy = ev->delta_y,
        .cancelled = !!(ev->flags & XIGestureSwipeEventCancelled)
    };
    if (SWIPE_DEBUG && input.phase == SWIPE_BEGIN && !swipe.active)
        fprintf(stderr, "daniwm: swipe BEGIN device=%d source=%d fingers=%d\n", input.device, input.source, input.fingers);
    if (input.phase == SWIPE_BEGIN) track_finish(track_passed());
    direction = swipe_feed_report(&swipe, &input, SWIPE_THRESHOLD, &ended);
    if (input.phase == SWIPE_UPDATE && swipe.active && !swipe.rejected && !track.on)
        track_try_start(ev->time);
    if (track.on && input.phase == SWIPE_UPDATE) {
        track.dx = swipe.total_dx;
        if (input.dx != 0.0) track.last_dx = input.dx;
        animation_workspace_track(track.sequence, WORKSPACE_TRACK_MOVE, track.dir, track_pos());
        return;
    }
    if (track.on && input.phase == SWIPE_END && ended.active) {
        if (ended.active) track.dx = ended.total_dx;
        /* The normal swipe checks still apply: fingers, cancel, diagonal. */
        int commit = !input.cancelled && !ended.rejected &&
            ended.vertical_travel <= fabs(track.dx) * 0.5 && track_passed();
        if (SWIPE_DEBUG)
            fprintf(stderr, "daniwm: swipe track end dx=%g last_dx=%g %s\n",
                    track.dx, track.last_dx, commit ? "commit" : "cancel");
        last_evtime = ev->time;
        track_finish(commit);
        return;
    }
    open = overview_is_open();
    current = open ? overview_selection() : curws;
    target = swipe_target(current, NWS, direction, SWIPE_WRAP, SWIPE_REVERSE);
    if (direction == SWIPE_UP) {
        overview_show(0);
        action = "overview-show";
    } else if (direction == SWIPE_DOWN) {
        overview_hide(0);
        action = "overview-hide";
    } else if (target >= 0 && direction != SWIPE_NONE) {
        if (open) {
            overview_select(target);
            action = "overview-select";
        } else if (target != curws) {
            last_evtime = ev->time;
            view(target);
            action = "changed";
        } else {
            action = "clamped";
        }
    }
    if (SWIPE_DEBUG && ended.active)
        fprintf(stderr, "daniwm: swipe END device=%d source=%d dx=%g dy=%g vertical_travel=%g threshold=%g reason=%s direction=%d current=%d target=%d %s\n",
                ended.device, ended.source, ended.total_dx, ended.total_dy,
                ended.total_vertical, ended.threshold, ended.reason, direction,
                current, target, action);
}
#else
void gestures_init(int major, int minor) { (void)major; (void)minor; gestures_configure(); }
void gestures_reset(const char *reason) { (void)reason; }
void gestures_configure(void) {
    if (SWIPE_DEBUG) fprintf(stderr, "daniwm: swipe configure compiled=0 supported=0 enabled=%d active=0 status=not-attempted trap=not-attempted\n", SWIPE_ENABLED);
}
void gestures_event(XGenericEventCookie *cookie) { (void)cookie; }
#endif
