// Broforce 1.1.3167 (Unity 2017.4.7f1): the picture in the screen's own shape (DM_ASPECT), not a timing or physics patch.
// Unity's Switch player takes its render size from one function (main+0x1af9d80): 1280x720 by default and in handheld
// mode, 1920x1080 in console mode. The screen manager, every camera and the game's own layout follow what it returns,
// and a size other than those two counts as a custom resolution, which the player keeps. The gates (patches.py) sit on
// the instruction after each width is loaded, and the callback replaces the saved register: the game then renders the
// same number of lines in the requested shape (4:3: 960x720 or 1440x1080) at the origin of its 1920x1080 window
// textures and crops the window to it. The front end lays the picture out in the presented shape
// (front_picture_shape), so nothing is stretched and nothing is cut off.
#include "hle.h"
#include "front.h"
#include <math.h>
#include <pthread.h>

static pthread_once_t g_bf_display_once = PTHREAD_ONCE_INIT;
static unsigned g_bf_width[2];   // for 720 and 1080 lines; 0 = the game's own 16:9

// The width of `lines` lines in the shape a: a multiple of 8 (the renderer's reduced scene divides it), at most the
// window texture's 1920. A shape wider than the window texture at 1080 lines keeps the game's 1920.
static unsigned bf_shape_width(double a, unsigned lines) {
    unsigned w = (unsigned)(lines * a / 8 + 0.5) * 8;
    return w > 1920 ? 1920 : w;
}
static void bf_display_setup(void) {
    const char *ratio = getenv("DM_ASPECT"); double a = 0;
    if (!ratio || !*ratio || !strcmp(ratio, "0")) return;
    if (!strcmp(ratio, "screen")) { int w = 0, h = 0; if (front_display_pixels(&w, &h) && w > 0 && h > 0) a = (double)w / h; }
    else { double w, h; char extra; if (sscanf(ratio, "%lf:%lf%c", &w, &h, &extra) == 2 && isfinite(w) && isfinite(h) && h > 0) a = w / h; }
    if (!(a >= 1 && a <= 1920.0 / 720)) { LOG("[RED] DM_ASPECT=%s: <width>:<height> from 1:1 to 8:3, or screen; keeping 16:9", ratio); return; }
    module_t *m = NULL;
    for (int i = 0; i < g_nmod; i++) if (!strcmp(g_mod[i].name, "main")) m = &g_mod[i];
    if (!m || strcmp(m->build_id, "e6f75241a0b6a74f83d3e22e48e8e664") || !gate_obs_present(OBS_BROFORCE_DISPLAY)) return;
    g_bf_width[0] = bf_shape_width(a, 720); g_bf_width[1] = bf_shape_width(a, 1080);
    if (g_bf_width[0] == 1280) g_bf_width[0] = 0;
    if (g_bf_width[1] == 1920) g_bf_width[1] = 0;
    LOG("Broforce picture shape %.4f (DM_ASPECT=%s): %ux720 in handheld mode, %ux1080 in console mode", a, ratio,
        g_bf_width[0] ? g_bf_width[0] : 1280, g_bf_width[1] ? g_bf_width[1] : 1920);
}
// The game's render width for 720 or 1080 lines under DM_ASPECT, 0 where it keeps its own
unsigned dm_broforce_picture_width(unsigned lines) {
    pthread_once(&g_bf_display_once, bf_display_setup);
    return lines == 720 ? g_bf_width[0] : lines == 1080 ? g_bf_width[1] : 0;
}
// The game's picture in pixels for the renderer's Broforce path: its lines by operation mode, in the width above or at 16:9
int dm_broforce_picture(unsigned *w, unsigned *h) {
    unsigned lines = dm_opmode() == 1 ? 1080 : 720, shaped = dm_broforce_picture_width(lines);
    *w = shaped ? shaped : lines * 16 / 9; *h = lines;
    return 1;
}
// param 1: w23 holds the default and handheld width. param 2: w8 holds the console width.
static void bf_display_gate(uint64_t *regs, int param) {
    unsigned w = dm_broforce_picture_width(param == 1 ? 720 : 1080);
    if (!w) return;
    if (param == 1) regs[23] = w;
    else if (param == 2) regs[8] = w;
}
__attribute__((constructor)) static void bf_display_gates(void) { gate_obs_set(OBS_BROFORCE_DISPLAY, bf_display_gate); }
