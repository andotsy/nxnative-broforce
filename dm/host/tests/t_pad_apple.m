// Face buttons of the shared GameController adapter (pad_apple.h) with fake pads: by position on most pads, by label on a Nintendo pad; no physical controller is needed.
// Analog triggers as ZL / ZR: pressed from a share of the travel and not at a touch, with the touches that were not presses reported for the log.
#import "../pad_apple.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <sys/wait.h>

@interface TestButton : NSObject
@property BOOL isPressed;
@property float value;
@end
@implementation TestButton
@end
@interface TestController : NSObject
@property NSString *productCategory;
@end
@implementation TestController
@end
@interface TestPad : NSObject
@property TestController *controller;
@property TestButton *buttonA, *buttonB, *buttonX, *buttonY, *leftTrigger, *rightTrigger;
@end
@implementation TestPad
@end

// The Switch buttons of a pad of this category with only the named GameController button pressed
static uint64_t face(NSString *category, char pressed) {
    TestPad *g = [TestPad new]; g.controller = [TestController new]; g.controller.productCategory = category;
    g.buttonA = [TestButton new]; g.buttonB = [TestButton new]; g.buttonX = [TestButton new]; g.buttonY = [TestButton new];
    TestButton *b = pressed == 'A' ? g.buttonA : pressed == 'B' ? g.buttonB : pressed == 'X' ? g.buttonX : g.buttonY;
    b.isPressed = YES;
    return dm_pad_face((GCExtendedGamepad *)(id)g);
}

int main(void) { @autoreleasepool {
    for (NSString *k in @[@"Xbox One", @"DualSense", @"HID"]) {   // by position: buttonA bottom (B), buttonB right (A), buttonX left (Y), buttonY top (X)
        assert(face(k, 'A') == DM_BTN_B); assert(face(k, 'B') == DM_BTN_A); assert(face(k, 'X') == DM_BTN_Y); assert(face(k, 'Y') == DM_BTN_X);
    }
    assert(face(nil, 'B') == DM_BTN_A);   // no category: by position
    for (NSString *k in @[@"Switch Pro Controller", @"Nintendo Switch Joy-Con (L/R)", @"Nintendo Switch Joy-Con (R)"]) {   // by label
        assert(face(k, 'A') == DM_BTN_A); assert(face(k, 'B') == DM_BTN_B); assert(face(k, 'X') == DM_BTN_X); assert(face(k, 'Y') == DM_BTN_Y);
    }
    TestPad *g = [TestPad new];   // nothing pressed, buttons nil: none
    assert(dm_pad_face((GCExtendedGamepad *)(id)g) == 0);

    // A trigger at a share of 0.2: on from 0.2, off below 0.1, and on again only from 0.2
    dm_pad_trigger t = {0}; dm_pad_touch e; const float pull = 0.2f;
    #define READ(v, now) dm_pad_trigger_read(&t, v, (v) > 0, pull, now, &e)
    assert(!READ(0.05f, 1.00)); assert(!READ(0.19f, 1.01)); assert(READ(0.2f, 1.02)); assert(READ(0.15f, 1.03)); assert(READ(0.1f, 1.04));
    assert(!READ(0.09f, 1.05)); assert(!READ(0.15f, 1.06)); assert(READ(1.f, 1.07)); assert(e.peak == 0);
    assert(!READ(0, 1.08)); assert(e.press && e.peak == 1 && fabs(e.seconds - 0.08) < 1e-9);   // that touch was a press, with its deepest value and its length
    // A touch that never reaches the share is no press, and its end reports its deepest value and its length
    assert(!READ(0.03f, 2.00)); assert(e.peak == 0); assert(!READ(0.08f, 2.10)); assert(!READ(0.05f, 2.20)); assert(e.peak == 0);
    assert(!READ(0, 2.25)); assert(!e.press && fabsf(e.peak - 0.08f) < 1e-6f && fabs(e.seconds - 0.25) < 1e-9);
    assert(!READ(0, 2.30)); assert(e.peak == 0);   // reported once
    // A press that passes through low values on its way down and up is one press
    assert(!READ(0.05f, 3.00)); assert(READ(0.6f, 3.01)); assert(!READ(0.05f, 3.02)); assert(!READ(0, 3.03)); assert(e.press && fabsf(e.peak - 0.6f) < 1e-6f);
    // A digital trigger (a Nintendo pad's)
    assert(READ(1.f, 4.00)); assert(!READ(0, 4.10)); assert(e.press && e.peak == 1);
    #undef READ
    // A share of 0 is GameController's own state, and such a touch is a press
    t = (dm_pad_trigger){0};
    assert(dm_pad_trigger_read(&t, 0.01f, 1, 0, 5.00, &e)); assert(!dm_pad_trigger_read(&t, 0, 0, 0, 5.10, &e)); assert(e.press);
    // A pad: the left trigger touched (GameController already calls it pressed), the right one pulled
    assert(dm_pad_trigger_pull() == DM_PAD_TRIGGER_PULL);
    TestPad *pad = [TestPad new]; pad.leftTrigger = [TestButton new]; pad.rightTrigger = [TestButton new];
    pad.leftTrigger.value = 0.05f; pad.leftTrigger.isPressed = YES; pad.rightTrigger.value = 1; pad.rightTrigger.isPressed = YES;
    dm_pad_triggers both = {0}; dm_pad_touch ended[2];
    assert(dm_pad_triggers_read((GCExtendedGamepad *)(id)pad, &both, 6.00, ended) == DM_BTN_ZR);
    pad.leftTrigger.value = 0.5f; pad.rightTrigger.value = 0; pad.rightTrigger.isPressed = NO;
    assert(dm_pad_triggers_read((GCExtendedGamepad *)(id)pad, &both, 6.10, ended) == DM_BTN_ZL); assert(ended[0].peak == 0 && ended[1].press && ended[1].peak == 1);
    pad.leftTrigger = nil; pad.rightTrigger = nil; both = (dm_pad_triggers){0};   // a pad without triggers: neither
    assert(dm_pad_triggers_read((GCExtendedGamepad *)(id)pad, &both, 6.20, ended) == 0);
    // The log. Touches that were not presses: the first 16 of a run, then every 64th. Presses: none without DM_PAD_TRIGGER_LOG
    char line[240]; unsigned light = 0; dm_pad_touch touch = {0.05f, 0.25, 0}, press = {0.62f, 0.15, 1}, none = {0};
    pid_t child = fork();   // with DM_PAD_TRIGGER_LOG=1 (read once, so in a process of its own): every press and every other touch
    if (!child) {
        setenv("DM_PAD_TRIGGER_LOG", "1", 1); assert(dm_pad_trigger_log());
        assert(dm_pad_touch_line(line, sizeof line, &light, 1, 0, &press) && light == 0 && strstr(line, "player 1 pressed ZL (the left trigger): 62% of its travel at most, for 0.15 s"));
        light = 16; assert(dm_pad_touch_line(line, sizeof line, &light, 1, 1, &touch) && light == 17 && strstr(line, "touched ZR"));
        assert(!dm_pad_touch_line(line, sizeof line, &light, 1, 0, &none));
        _exit(0);
    }
    int status = 0; assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    assert(!dm_pad_trigger_log());
    assert(dm_pad_touch_line(line, sizeof line, &light, 1, 0, &touch) && light == 1 && strstr(line, "player 1 touched ZL (the left trigger)") && strstr(line, "5% of its travel") && strstr(line, "starts at 20%"));
    assert(!dm_pad_touch_line(line, sizeof line, &light, 1, 0, &press) && light == 1); assert(!dm_pad_touch_line(line, sizeof line, &light, 1, 0, &none) && light == 1);
    light = 15; assert(dm_pad_touch_line(line, sizeof line, &light, 2, 1, &touch) && light == 16 && strstr(line, "player 2 touched ZR"));
    assert(!dm_pad_touch_line(line, sizeof line, &light, 1, 0, &touch) && light == 17);
    light = 63; assert(dm_pad_touch_line(line, sizeof line, &light, 1, 0, &touch) && light == 64);
    printf("t_pad_apple OK\n");
} return 0; }
