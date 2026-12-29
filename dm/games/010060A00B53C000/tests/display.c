// The picture's shape (DM_ASPECT): the real callback against a saved register frame, the size the renderer is told,
// and the guards. One case per process, since the shape is read once.
//   display <DM_ASPECT or -> <operation mode> <gates present> <build id's first character> <expected width> <expected lines>
#include <assert.h>
#include "../../../host/hle_broforce_display.c"

static module_t main_mod = {.name="main", .build_id="e6f75241a0b6a74f83d3e22e48e8e664"};
module_t *g_mod = &main_mod;
int g_nmod = 1;
static int mode, have;
static void (*hook)(uint64_t *, int);
void gate_obs_set(int id, void (*fn)(uint64_t *, int)) { assert(id == OBS_BROFORCE_DISPLAY); hook = fn; }
int gate_obs_present(int id) { return have && id == OBS_BROFORCE_DISPLAY; }
int dm_opmode(void) { return mode; }
int front_display_pixels(int *w, int *h) { *w = 2160; *h = 1620; return 1; }   // an iPad 7 in landscape

int main(int argc, char **argv) {
    assert(argc == 7 && hook);
    if (strcmp(argv[1], "-")) setenv("DM_ASPECT", argv[1], 1); else unsetenv("DM_ASPECT");
    mode = atoi(argv[2]); have = atoi(argv[3]); main_mod.build_id[0] = argv[4][0];
    unsigned want_w = (unsigned)atoi(argv[5]), want_h = (unsigned)atoi(argv[6]), w = 0, h = 0;
    assert(dm_broforce_picture(&w, &h) && w == want_w && h == want_h);
    // The game's own widths, as the gated instructions leave them: 1280 in w23 (param 1), 1920 in w8 (param 2)
    unsigned shaped[2] = {dm_broforce_picture_width(720), dm_broforce_picture_width(1080)};
    assert(!dm_broforce_picture_width(540));
    // A whole saved frame (gate_frame.h): x0..x30, then Q0..Q31 from byte 256
    for (int param = 1; param <= 3; param++) {
        uint64_t frame[100], before[100];
        for (int i = 0; i < 100; i++) frame[i] = 0x5a5a000000000000ull + (uint64_t)i;
        frame[23] = 1280; frame[8] = 1920;
        // a camera of the picture's own shape with a field of view of 30 degrees, as the character cards have
        float fov = 30, aspect = (float)want_w / (float)want_h, got;
        memcpy((uint8_t *)frame + 256, &fov, 4); memcpy((uint8_t *)frame + 272, &aspect, 4);
        memcpy(before, frame, sizeof frame);
        hook(frame, param);
        int reg = param == 1 ? 23 : param == 2 ? 8 : -1;
        unsigned set = param == 1 ? shaped[0] : param == 2 ? shaped[1] : 0;
        for (int i = 0; i < 31; i++) assert(frame[i] == (i == reg && set ? set : before[i]));
        memcpy(&got, (uint8_t *)frame + 256, 4);
        int widened = param == 3 && (mode == 1 ? shaped[1] : shaped[0]) && aspect < 16.0f / 9 - 0.01f;
        if (widened) assert(fabs(tan(got * M_PI / 360) * aspect - tan(15 * M_PI / 180) * 16 / 9) < 1e-5);   // as wide as 16:9 shows
        else assert(got == fov);
        for (size_t i = 31 * 8; i < sizeof frame; i++) if (i < 256 || i >= 260) assert(((uint8_t *)frame)[i] == ((uint8_t *)before)[i]);
        if (param == 3) {   // a camera of another shape keeps its field of view, and so does the menus' 45-degree camera
            float square = 1; memcpy((uint8_t *)frame + 256, &fov, 4); memcpy((uint8_t *)frame + 272, &square, 4);
            hook(frame, 3); memcpy(&got, (uint8_t *)frame + 256, 4); assert(got == fov || fabs(aspect - 1) < 0.01);
            float menu = 45; memcpy((uint8_t *)frame + 256, &menu, 4); memcpy((uint8_t *)frame + 272, &aspect, 4);
            hook(frame, 3); memcpy(&got, (uint8_t *)frame + 256, 4); assert(got == menu);
        }
    }
    assert((mode == 1 ? shaped[1] : shaped[0]) == (want_w == want_h * 16 / 9 ? 0 : want_w));
    printf("PASS: Broforce picture %s %s: %ux%u, widths %u / %u\n", argv[1], mode ? "console" : "handheld", w, h, shaped[0], shaped[1]);
}
