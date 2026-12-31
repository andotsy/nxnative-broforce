// A physical controller's face buttons as Switch buttons, shared by the Mac front end (front_mac.m) and the iOS gamepad (DmGamepad.m). GameController names most pads' face
// buttons by position, as on an Xbox pad (buttonA bottom, buttonB right, buttonX left, buttonY top), but a Nintendo pad's by their printed labels (buttonA is the right
// button, marked A): a Switch Pro Controller (or a pad that presents itself as one) and Joy-Con (productCategory "Nintendo Switch Joy-Con (L)", "(R)", "(L/R)").
// The Switch's layout is right A, bottom B, top X, left Y, so a Nintendo pad maps name for name and any other pad by position. Checked with a Pro Controller on the Mac
// and on iOS (PR #650). Open: a single Joy-Con held sideways is matched too and has not been tried; if GameController keeps its labels there instead of turning them
// with the controller, its face buttons come out a quarter turn off.
#pragma once
#import <GameController/GameController.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "dm_input.h"

static inline int dm_pad_labelled(GCController *c) {
    NSString *k = c.productCategory;
    return [k isEqualToString:@"Switch Pro Controller"] || [k containsString:@"Joy-Con"];
}
// DM_BTN_A / B / X / Y of the pad's pressed face buttons
static inline uint64_t dm_pad_face(GCExtendedGamepad *g) {
    GCControllerButtonInput *a = g.buttonA, *b = g.buttonB, *x = g.buttonX, *y = g.buttonY;
    if (!dm_pad_labelled(g.controller)) { GCControllerButtonInput *t = a; a = b; b = t; t = x; x = y; y = t; }   // by position: right A, bottom B, top X, left Y
    return (a.isPressed ? DM_BTN_A : 0) | (b.isPressed ? DM_BTN_B : 0) | (x.isPressed ? DM_BTN_X : 0) | (y.isPressed ? DM_BTN_Y : 0);
}

// A pad's analog trigger as the Switch's ZL / ZR. GameController calls a button pressed as soon as its value leaves 0, and the triggers of a DualShock 4, a DualSense or an Xbox
// pad are analog: a finger resting on one, or a finger that holds the shoulder button above it and touches the trigger near its hinge, is then a press. A Switch's ZL / ZR are
// switches that close after some travel, and games put actions on them that must not go off at a touch (Broforce throws the special on ZL, the trigger under the dash button).
// So a trigger counts as pressed from DM_PAD_TRIGGER=<share of its travel> (default 0.2) until it falls below half of that; the gap keeps a finger held at the threshold from
// chattering. `DM_PAD_TRIGGER=0` is GameController's own pressed state. A digital trigger (a Nintendo pad's: 0 or 1) reads the same either way.
// The state also follows each touch (from the value leaving 0 until it is back), so that a front end can log how far the trigger went: the touches that were not presses always,
// every touch with DM_PAD_TRIGGER_LOG=1 (to choose the share for a pad and a player).
#define DM_PAD_TRIGGER_PULL 0.2f
typedef struct { int on, touched, pressed; float peak; double since; } dm_pad_trigger;
typedef struct { float peak; double seconds; int press; } dm_pad_touch;   // a touch that has ended: its deepest value (0: no touch ended), its length, whether it was a press
static inline float dm_pad_trigger_pull(void) {
    static float pull = -1;
    if (pull < 0) { const char *e = getenv("DM_PAD_TRIGGER"); float v = e && *e ? strtof(e, NULL) : DM_PAD_TRIGGER_PULL; pull = v >= 0 && v <= 1 ? v : DM_PAD_TRIGGER_PULL; }
    return pull;
}
static inline int dm_pad_trigger_log(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("DM_PAD_TRIGGER_LOG"); on = e && atoi(e); }
    return on;
}
// One reading of a trigger: value 0..1, system_pressed GameController's own state (used when the share is 0), now in seconds. Returns whether ZL / ZR is pressed.
// *ended is the touch this reading ended, if any
static inline int dm_pad_trigger_read(dm_pad_trigger *t, float value, int system_pressed, float pull, double now, dm_pad_touch *ended) {
    *ended = (dm_pad_touch){0};
    if (value > 0 && !t->touched) { t->touched = 1; t->pressed = 0; t->peak = 0; t->since = now; }
    if (value > t->peak) t->peak = value;
    t->on = pull > 0 ? value >= (t->on ? pull / 2 : pull) : system_pressed;
    if (t->on) t->pressed = 1;
    if (value <= 0 && t->touched) { t->touched = 0; *ended = (dm_pad_touch){t->peak, now - t->since, t->pressed}; }
    return t->on;
}
// DM_BTN_ZL / DM_BTN_ZR of a pad's triggers. ended[0] / ended[1]: the touch of the left / right trigger that this reading ended
typedef struct { dm_pad_trigger l, r; } dm_pad_triggers;
static inline uint64_t dm_pad_triggers_read(GCExtendedGamepad *g, dm_pad_triggers *t, double now, dm_pad_touch ended[2]) {
    GCControllerButtonInput *l = g.leftTrigger, *r = g.rightTrigger; float pull = dm_pad_trigger_pull();
    return (dm_pad_trigger_read(&t->l, l.value, l.isPressed, pull, now, &ended[0]) ? DM_BTN_ZL : 0) |
           (dm_pad_trigger_read(&t->r, r.value, r.isPressed, pull, now, &ended[1]) ? DM_BTN_ZR : 0);
}
// The log line of an ended touch; returns whether it is logged. A touch that was not a press: the first 16 of a run, then every 64th (a resting finger makes many;
// *light counts them). A press: only with DM_PAD_TRIGGER_LOG=1, each one
static inline int dm_pad_touch_line(char *out, size_t cap, unsigned *light, int player, int right, const dm_pad_touch *t) {
    const char *name = right ? "ZR (the right trigger)" : "ZL (the left trigger)";
    if (t->peak <= 0) return 0;
    if (t->press) {
        if (!dm_pad_trigger_log()) return 0;
        snprintf(out, cap, "controller: player %d pressed %s: %.0f%% of its travel at most, for %.2f s (DM_PAD_TRIGGER_LOG)", player, name, t->peak * 100, t->seconds);
        return 1;
    }
    unsigned nth = ++*light;
    if (nth > 16 && nth % 64 && !dm_pad_trigger_log()) return 0;
    snprintf(out, cap, "controller: player %d touched %s without pulling it (%.0f%% of its travel at most, for %.2f s): not a press, which starts at %.0f%% (DM_PAD_TRIGGER); touch %u of this run",
             player, name, t->peak * 100, t->seconds, dm_pad_trigger_pull() * 100, nth);
    return 1;
}
