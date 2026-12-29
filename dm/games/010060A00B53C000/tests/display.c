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
    for (int param = 1; param <= 3; param++) {
        uint64_t regs[31], before[31];
        for (int i = 0; i < 31; i++) regs[i] = 0x5a5a000000000000ull + (uint64_t)i;
        regs[23] = 1280; regs[8] = 1920; memcpy(before, regs, sizeof regs);
        hook(regs, param);
        int reg = param == 1 ? 23 : param == 2 ? 8 : -1;
        unsigned set = param == 1 ? shaped[0] : param == 2 ? shaped[1] : 0;
        for (int i = 0; i < 31; i++) assert(regs[i] == (i == reg && set ? set : before[i]));
    }
    assert((mode == 1 ? shaped[1] : shaped[0]) == (want_w == want_h * 16 / 9 ? 0 : want_w));
    printf("PASS: Broforce picture %s %s: %ux%u, widths %u / %u\n", argv[1], mode ? "console" : "handheld", w, h, shaped[0], shaped[1]);
}
