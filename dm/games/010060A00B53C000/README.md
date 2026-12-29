# Broforce 1.1.3167

This profile is tied to title ID `010060A00B53C000` and update `v327680`. Use the [Broforce build command](../../../README.md#build-on-an-apple-silicon-mac). The module IDs in [game.tsv](game.tsv) and the original instruction checks in [patches.py](patches.py) protect against applying Unity callbacks to a different layout.

## Memory

The host tries a 4096 MiB virtual reservation before graphics startup. Smaller layouts reduce the guest pool and keep at least 128 MiB of stack space. A successful reservation does not guarantee that the device can keep every page resident.

The host first tries to lift the process's memory limit to the device's memory (`com.apple.private.memorystatus`, which a TrollStore install grants; `[mem] heap request=… limitLift=<MiB>`), and then keeps the guest heap in ordinary memory. `DM_MEM_LIMIT_LIFT=0` leaves the stock limit. The limit is set again each time the app becomes active.

Where the lift is refused (any install that drops the private entitlement), low memory headroom selects sparse file backing for the guest heap as before. The temporary file is unlinked after opening. The host falls back to anonymous pages if the backing is unavailable or would leave less than 2 GiB free. A 3,194 MiB heap needs at least 5,242 MiB available at launch, including the reserve. `DM_GUEST_FILE=1` / `0` forces either mode. Check the `[mem] backing=` line to see which mode the host selected. The requested entitlements are in [ios.entitlements](ios.entitlements).

**Why the file is the fallback, not the default (current, iPad 7, 2026-12-28).** A file-backed heap is not charged to the process, but the system writes its dirty pages to storage at every periodic sync. `fs_usage -f diskio` on the device during 165 s of menus and one level showed 1,658 MiB written to `tmp/broforce-heap-*` in bursts of up to 89 MB/s about every 30 s; six menu frames of 0.3 to 0.6 s fell inside one burst, and the level load took 3.9 s. One played session had a 25 s frame 40 s after start, when the first burst after the level load was due (the main thread idle, audio running); that stall was not caught under a sampler, so the link to it is by timing. With the heap in ordinary memory the same route wrote nothing to the heap file, had no frame over 0.5 s outside the level load, and loaded the level in 2.9 s; the footprint in arcade level 16 was 1,729 MiB (848 MiB resident, the rest compressed) against the stock limit of 1,849 MiB, which is why the limit is lifted rather than relied on.

## Unity thread pauses

The host includes the [upstream pause fix](https://github.com/seedds/nxnative/commit/e00d55d454267bb46d201542679fbfbf3ca815c6) and its [regression tests](https://github.com/seedds/nxnative/commit/dbd0a5ecea6a2d14a75b06c94544ca33a2eb5761). Resuming a thread clears its previous pause acknowledgement. A subsequent pause must stop the thread again before Unity can inspect its context. Run the stress test with `make -C dm/host/tests GAME=010060A00B53C000 pause-stress`.

## Graphics and audio

The build uses the legacy renderer's `a10x` preset on the A10, console mode in the screen's own shape (see [Picture shape](#picture-shape)) and 764 shader entries. The shader tables contain identifiers and translation metadata. The actual shaders are built from the local game. The CPU staging fallback tracks up to four upload rings with a combined 32 MiB limit. It releases them on shutdown, idle cleanup or resize after checking ownership.

For a device check, start a level, pass the countdown and return to the launcher. Test sound before and after connecting a controller, then background and resume the app. The audio diagnostic reports the output port type and channel count. The app leaves output selection to iPadOS.

## Testing render performance

The handheld preset enables `DM_BROFORCE_FAST=1`. The legacy backend can draw from CPU-authored geometry while postponing the corresponding copies to the end of the render pass. It keeps ordered copies when the draw cannot be resolved safely. It can also reuse the same attachments across texture invalidations when no draw depends on earlier writes. The implementation adapts [indexed upload forwarding](https://github.com/seedds/nxnative/commit/9164462f1979f19498bb311cad77881b3d77b31f), [same-target continuation](https://github.com/seedds/nxnative/commit/c7e3d5c643f038644152fce5496c6059482b5eb0) and [the legacy scissor check](https://github.com/widmonstertony/nxnative/commit/d6c424e34257957c0494269d17aacc3134d73f40) to the A10 renderer.

### Deferred geometry uploads

Broforce often copies sprite data before binding its destination. On an A10, 276,527 of 284,938 copies rejected as unbound matched a vertex buffer at the next draw. The next draw must still validate the range before it can use the upload source.

With `DM_BROFORCE_DEFER_GEOMETRY=1`, the legacy renderer can hold these copies in the same queue as pre-bound uploads. At a direct indexed draw, every new destination must resolve to a vertex or index range. A partial upload requires a bounded index check when the vertex binding is wider than the copied range. An incompatible draw, conflicting copy, ordering barrier or pass end drains the queue in order. Set `DM_BROFORCE_DEFER_GEOMETRY=0` to compare against the pre-bound path while keeping the other optimizations.

The Mac Metal test binds twelve successive vertex and index pairs after copying them. It verifies one pass with deferred geometry enabled, thirteen with it disabled, and the resulting pixels and destination bytes. The effect on frame pacing still needs device testing.

### GPU write tracking

With `DM_BROFORCE_WRITE_RANGES=1`, the renderer records the byte ranges of GPU writes until Metal signals completion. It checks both upload sources and CPU reads of index data. A write to another part of the same page can now leave the source eligible for forwarding. An overlap or incomplete tracking keeps the ordered copy. Set the flag to zero to compare with the page check.

With tracing enabled, `[bf-writes]` reports overlapping writes in the current submission (`current`) and earlier unfinished submissions (`inFlight`). `unknown` counts cases where the renderer could not prove that the source was safe. `clearAfterPage` counts sources that passed the range check after the page check would have blocked them. Use `lateDraws` and `samePass` in `[bf-defer]` to verify that the renderer actually submitted the draws.

### Shader cache invalidation

In two frames captured on an A10, 54 pairs of vertex and index uploads were followed by a barrier before the draw. All 54 draws reopened the same 1280 × 720 color target. The command trace omitted the barrier flags.

The handheld preset enables `DM_BROFORCE_SHADER_BARRIER=1` with deferred geometry and byte-range tracking. While geometry is waiting, an eligible render pass can continue across a shader cache invalidation (`0x20`) or a combined shader and texture cache invalidation (`0x30`). The renderer refreshes argument bindings and rechecks the program, attachments, buffers and textures at the draw. An ordering bit, an unknown flag or an incompatible consumer still forces the pending copies to land.

With tracing on, `[bf-barrier]` reports the observed masks while uploads are waiting. `shader`, `combined`, `texture` and `other` count commands. `kept` counts groups that crossed a shader invalidation, `samePassDraws` counts those used by a draw in that pass, and `flushed` counts the remaining outcomes. Set the switch to zero to compare with the original barrier handling.

### Index reads and inline updates

In two A10 frames, four forwarded draws per frame read 16-bit indices followed by a nearby uniform update. Counting each index as four bytes made those ranges overlap. For instance, six indices used 12 bytes, with the next update at offset 16. `DM_BROFORCE_INDEX_BYTES=1` checks the actual byte count for direct 16-bit triangle draws. The other draw types retain their previous checks.

With `DM_BROFORCE_BATCH_UPDATES=1`, a buffer copy and a later inline update can use one blit encoder across shader or texture cache invalidations. The renderer checks the source and destination ranges, keeps the original command order and ends the encoder before the next draw. Ordering barriers, overlapping ranges, texture transfers and incomplete tracking retain separate encoders.

The `[bf-inline]` line counts 16-bit range checks, false overlaps avoided (`falseHits`), actual overlaps (`realHits`), and draws that still required pending updates to land (`conflicts`). `joinedBlits` counts encoders reused for at least one inline update. `hazards` counts overlaps that required a split. Compare each switch independently with the other set to zero.

### Reduced-size scene

With `DM_BROFORCE_HALF_SCENE=1`, the handheld preset renders the eligible offscreen color targets that have the picture's own size at a smaller size: 360 lines unless `DM_BROFORCE_SCENE_HEIGHT` gives another height (a multiple of 90 from 180 to 90 under the picture's lines), in the picture's shape. The picture is 1280×720 in handheld mode and 1920×1080 in console mode, or what [`DM_ASPECT`](#picture-shape) makes of those lines. The draw viewport and clip rectangles follow the smaller image. Depth and stencil retain their storage, with the render area limited to the color target. The game still uses its original coordinates for readbacks and texture copies.

The preset sets `DM_BROFORCE_SCENE_HEIGHT=540` and `DM_BROFORCE_SCENE_FILTER=nearest`. The game's art is 270 lines, so at 540 lines an art pixel is 2×2 pixels, and the window's pass, which enlarges the scene to the picture, samples it with nearest filtering in place of the game's bilinear. In console mode (the preset) the picture has 1080 lines, the enlargement is exactly 2 and an art pixel drawn on the art grid is 4×4 picture pixels. In handheld mode the picture has 720 lines and an art pixel covers 3, 3 and 2 pixels in turn, which is the pattern a full-size scene has there too. At 360 lines an art pixel is an uneven 1.33 pixels and detail is lost. The following was measured in handheld mode at 1280×720. What still differs from full size is what does not sit on that grid: some sprites come out with art pixels 2 or 4 pixels wide (in one capture at a level's start, runs of 3 equal pixels along a row were 33 % of all runs against 46 % at full size, runs of 4 were 8 % against 1 %), and rotated sprites and the level title cards, drawn at three quarters of the resolution, show coarser edges.

The `[bf-scene]` trace reports the number of scaled passes and draws, scaled passes with depth, full-size 720p passes, and full-size transfers for explicit pixel operations. A nonzero `scaledDraws` count confirms the path ran. For an A/B comparison, set `DM_BROFORCE_HALF_SCENE=0` in `Documents/env.txt` and relaunch. This retains the geometry and upload optimizations.

### Picture shape

Current. `DM_ASPECT` gives the game's picture the shape of the screen: `<width>:<height>` from 1:1 to 8:3, or `screen` for the device's own (the preset). Unity's Switch player takes its render size from one function (`main+0x1af9d80`): 1280×720 by default and in handheld mode, 1920×1080 in console mode. Three observation gates (`patches.py`) let `dm/host/hle_broforce_display.c` replace the width there, so the game renders the same lines in the requested shape at the origin of its 1920×1080 window textures and crops the window to it: 960×720 and 1440×1080 at 4:3. A size other than the two standard ones counts as a custom resolution in the player, which keeps it. A shape too wide for 1920 pixels at 1080 lines leaves console mode at 16:9. The cameras, the HUD and the menus follow the size and nothing is stretched. The view keeps its height and loses width: 360 of the 480 art pixels across at 4:3. The front end lays the picture out in the shape the game presents, so on an iPad it fills the screen. The renderer's fast path takes the picture's size from the same place (`dm_broforce_picture`).

The preset runs the game in console mode (`DM_OPMODE=1`) with `DM_ASPECT=screen` and `DM_BROFORCE_WIDTH=picture`. On the iPad 7 the picture is 1440×1080 and the scene 720×540. The screen, 2160×1620, is 1.5 times the picture, so the drawable is the picture itself and the system enlarges it without smoothing. `DM_BROFORCE_WIDTH=picture` does this where the view is a whole multiple of half a 1080-line picture, and gives the drawable the screen's own pixels otherwise. An art pixel is then 2×2 scene pixels, 4×4 picture pixels and 6×6 screen pixels. In a capture at a level's start, enlarged as the screen shows it, every run of equal pixels along a row was a multiple of 3 pixels long (3: 19 %, 6: 27 %, 9: 19 %, 12: 6 %). The 16:9 picture of handheld mode fitted to the same screen has 28 % of its runs one pixel long, the edges the enlargement blends, and art pixels 3 to 5 pixels wide between them.

Measured on the iPad 7, standing at the start of the first Arcade level for 150 s: 60.0 frames a second in 27 of 32 five-second windows and 58.7 to 59.9 in the other five, frame time p50 16.65 ms and p95 18.1 ms, GPU 13.9 ms, the processor's mean clock at 1.92 to 1.93 GHz throughout. Played for eight minutes with `DM_RT_AUDIO=1`: 59.6 frames a second on average over the 19 windows with 100 to 153 draws a frame (56.6 and 58.8 in the two slowest), the game using 129 to 151 % of the two cores.

With the drawable at the screen's resolution and the present's sharp bilinear enlargement (`DM_BROFORCE_WIDTH=0`) the same picture held 60 for 50 s, after which the clock fell, to 1.38 GHz at 85 s, as it does at a full-size scene. The GPU was busy 89 % of the time either way (14.9 against 14.8 ms a frame), so the system's enlargement does not lower the GPU load; with it 1026 of 1101 frames stayed on screen for one refresh, against 826. Open: why the clock holds in one case and not the other. In handheld mode at 4:3 (960×720, scene 720×540, sharp bilinear to the screen) eight of ten windows were at 60.0 (59.9 and 58.6 in the others) with 10.6 ms of GPU work in the main buffers, but an art pixel is 6.75 or 4.5 screen pixels.

The cards keep the width they show at 16:9. The card of a newly rescued character and a boss's card are scenes of their own, composed for that width and drawn by a perspective camera with a field of view of 30 degrees. A camera of the picture's shape keeps its height and loses its sides, which cut `BROMMANDO JOINS THE BATTLE!` to `BROMMAND` and `JOINS THE BATT` at 4:3. A fourth gate sits at the entry of `Matrix4x4f::SetPerspective` (`main+0x18a6130`), which every perspective projection goes through, and widens that camera's field of view to 39.3 degrees at 4:3, so the card is as wide as at 16:9 with more of its black surround above and below. The game's other perspective camera, of 45 degrees, keeps its field of view: it draws a layer of the menus and of the join screen behind what an orthographic camera draws, and the two are matched in height. Widened as well, it showed the countdown before a level twice, the second copy smaller and nearer the middle. The play field, the HUD and the menus' entries use orthographic cameras and are centered or anchored; they fit as they are. A card waits for a button, in any shape. Not checked on a device: the boss's card and the campaign's world map. To return to 16:9, set `DM_ASPECT=0` in `Documents/env.txt`; the 1920×1080 picture of console mode is then fitted to the screen with sharp bilinear (not measured). `DM_OPMODE=0` and `DM_BROFORCE_WIDTH=0` as well give the 1280×720 picture of the earlier preset.

### Render passes

The handheld preset enables two independent options. Set either to `0` in `Documents/env.txt` and fully relaunch to compare it with the preceding behavior.

- `DM_BROFORCE_WIDE_QUEUE=1` raises the deferred upload limit from 32 to 64. The same range checks and barrier rules apply. When the queue fills, further copies follow the ordered path.
- `DM_BROFORCE_PASS_REUSE=1`: for a 1920×1080 window with a 1280×720 scissor at the origin, eligible load passes render only the visible area. A wider scissor ends that pass first, at the scissor command and again at each draw or clear. Full clears retain the original extent. A scissored depth/stencil clear can stay in the window pass if both planes are present and no upload is pending. An earlier version also skipped a render target assignment that was immediately undone; on the iPad that fired 0 times in 17,700 frames and was removed.

Two further options stay off in the preset. Measured on the iPad 7 on 28 December 2026 at a full-size scene, alternated in one run, both together moved the frame rate from 50.1 to 53.7 and the GPU time per frame from 14.86 to 14.71 ms, either alone less:

- `DM_BROFORCE_STORE_UNWRITTEN=1` does not write an attachment back at the end of a pass that loaded it and never wrote it (depth and stencil in passes that draw with depth writes off). The copy in memory is still the same picture. It relies on the GPU leaving that copy alone when the store action is DontCare.
- `DM_BROFORCE_INPASS_CLEAR=1` draws a full depth/stencil clear inside the open pass, as scissored clears already are, instead of closing the pass and reopening it with a clear load action.

All four options are plain switches read where each decision is made, so `DM_NVN_UB` can alternate them inside one run: `DM_NVN_UB=store=@set:bf_store_unwritten=1;clear=@set:bf_inpass_clear=1` turns each on for every fourth 180-frame phase. Each phase logs `[ub] phase=… name=… presentMs=… late=… gpuMs=…`; compare a named phase with the `base` phases around it.

The Metal tests exercise all 64 upload bits, force an ordered drain on overflow and check pixels on either side of the window crop after expanding the scissor.

### Frame delivery

Current. The iPad 7 has no display link for Metal layers (iPadOS 15.5), so presents go through the classic path, where each present's blit was committed behind the rendering of later frames. With [ordered presents](../../../docs/reference/frame-rate.md#classic-presents-committed-behind-the-next-frames-rendering) (`DM_PRESENT_ORDERED`, default 2) the same level at the same 15.5 ms of GPU work went from 50.8 to 59.6 frames a second, frames over 20 ms from 58.8 % to 1.0 %, and the time from the game's present call to the screen from 76 to 42 ms. `DM_PRESENT_ORDERED=0` in `Documents/env.txt` restores the earlier behaviour for a comparison.

### First thread priority

Current. The thread that acquires the window's textures takes a Mach time-constraint policy, which also tells the system the frame deadline. In this game that is Unity's render thread. The game's first thread, which runs the scripts, stayed at its ordinary priority although it is the frame's critical path: it uses 10 to 12 ms of CPU time a frame at a full-size scene (8 ms at 960×540), the render thread 6 ms, and a sample of its stacks found it blocked 3 % of the time. On the iPad 7's two cores it lost its core to the render thread each time it woke that thread and shared it with every helper thread of its own priority. With [`DM_RT_MAIN=1`](../../../docs/reference/frame-rate.md#first-thread-at-ordinary-priority-beside-a-real-time-render-thread) (in the preset) the first thread takes the same policy. Standing at the start of the first Arcade level with a full-size scene: 53 to 57 frames a second without it, 59 to 60 with it for the first half minute. At 960×540 the same place holds 60.0 (frame time p50 16.65 ms, p95 17.2 to 18.3 ms, GPU 13.5 ms).

### Audio thread priority

Current. With `DM_RT_MAIN=1` the game's audio thread was the one left behind. FMOD's mixer appends 1024-frame blocks to `AudioOut` and keeps four queued, 85 ms. On Horizon it outranks the main thread; on the host every guest thread has one priority except the two with the time-constraint policy. Standing still the queue never ran out. Played through busy scenes it ran out up to 134 times in 10 s (715 ms of silence), 486 and 335 times in two sessions of about ten minutes, and never in the logs of builds without `DM_RT_MAIN`. [`DM_RT_AUDIO=1`](../../../docs/reference/audio.md#the-audio-thread-behind-two-time-constraint-threads) (in the preset) gives the thread that appends the blocks and the host's release notifier the same policy. Played for eight minutes with it, busy scenes included: no underrun in 46 windows of 2000 device callbacks. The appending thread declares 0.6 to 1.1 ms of computation per 21.33 ms block.

### Level restart

Open, and as far as measured not the port's to shorten. When the character dies, or the level is restarted from the pause menu, two frames run long: 0.31 to 0.37 s and then 1.25 to 1.9 s, in every build of this fork, before and after the thread priority changes. The GPU is nearly idle in them and nothing is compiled or uploaded. Stack samples across a restart on the iPad 7 (887 samples of the first thread in 9 s): 194 lie under the player loop's stage that reloads the scene (the call that returns to `main+0x188129c`), and 168 of those, 87 %, end in the game's own code, every one of them running: the engine's scene integration and the game's scripts it invokes, spread over many functions, the busiest a scan of a table of 24-byte entries (`main+0x1a61e24`, 18 samples). That code is not rewritten (0.16 % of the module's words are, none in the busiest functions). Of the other 26 samples, 17 are in the yield system call, about 15,000 yields by the first thread between its integration steps, and the rest are short waits. A Switch runs the same code on slower cores.

To reproduce: in a level, Plus, three times Down, A and A again restarts it. `spindump` across the restart and the offsets of the samples in the app's `__dmmainimg` section (the module starts at the section's start) give the breakdown above.

### Buffer copies between passes

Current. The game uploads the vertices, the indices and a 144-byte uniform block of nearly every draw through `CopyBufferToBuffer` and `UpdateUniformBuffer`: about 106 copies and 50 updates a frame at 84 draws. The fast path forwards the draws to the upload sources, but the copies themselves still ran on the GPU, about 60 of them before each pass began (`[bf-reject] reason=noEncoder`) and the rest when the pass ended. Per-pass timing (`DM_NVN_PASSGPU`) put 9.3 of the frame's 15.5 ms of GPU time between the 37 passes and 5.7 ms in them, and this, not the pass count or the picture size, is why GPU time grew by about 0.12 ms per draw.

The preset sets `DM_NVN_COPY_BATCH=1`: the copies between two passes run as [one compute dispatch](../../../docs/reference/rendering.md#buffer-copies-between-passes-as-one-compute-dispatch). `[copy-batch]` reports the batches, dispatches, copies and bytes of each 300 frames, and how many batches an overlap closed (0 in every level run so far). Measured in one run, alternated every 180 frames:

| Scene | Copies | Frames per second | Frames over 20 ms | GPU ms per frame, median / 95th percentile |
|---|---|---|---|---|
| Level 24, standing (84 draws) | blit commands | 58.9 | 4.3 % | 15.9 / 16.7 |
| | batched | 60.0 | 0.0 % | 11.3 / 11.4 |
| Level 24, running and firing (100 to 150 draws) | blit commands | 44.2 | 37.7 % | 18.1 / 27.3 |
| | batched | 56.1 | 3.1 % | 10.4 / 12.5 |

Open: about 28 batches a frame remain, one before nearly every pass. Holding the uploads that arrive before a pass begins, as the fast path holds those inside one, and carrying the ordered copies past passes that do not read them would leave a few batches a frame.

### Picture sharpness

Current. Three things softened the picture: the scene drawn at 640x360 (now 540 lines with nearest sampling, see [Reduced-size scene](#reduced-size-scene)), a drawable capped at 1280 pixels across, and the system's bilinear enlargement of that drawable to the 2160 pixel wide screen. The preset now presents the 1440×1080 picture of console mode as the drawable and has the system enlarge it 1.5 times without smoothing, which leaves every art pixel 6×6 screen pixels (see [Picture shape](#picture-shape)). Where the screen is no such multiple of the picture, the drawable has the screen's own resolution and the present enlarges with `DM_PRESENT_FILTER=sharp` ([sharp bilinear](../../../docs/reference/rendering.md#sharp-bilinear-for-an-enlarged-picture)). To compare, set `DM_BROFORCE_WIDTH=0`, `DM_PRESENT_FILTER=linear` or `DM_BROFORCE_WIDTH=1280` in `Documents/env.txt`.

In handheld mode at 16:9 (`DM_OPMODE=0`, `DM_ASPECT=0`, the preset until the picture took the screen's shape) the scene was 960×540. A full-size scene there (`DM_BROFORCE_HALF_SCENE=0`) does not hold 60 frames a second on the iPad 7. Its GPU work is 15.4 ms a frame plus 1.6 ms for the present, which fills the frame once the [first thread](#first-thread-priority) no longer limits the rate: 59 to 60 frames a second for the first half minute, then 52 to 57. Over that minute the processor's mean clock falls from 1.92 to 1.2 to 1.6 GHz while the thermal state stays nominal, and the CPU work takes longer by as much; all processes together then use 175 to 190 % of the two cores (the game 130 to 145 %, `backboardd` 20 to 26 %, `mediaserverd` 11 to 17 %). At 960×540 the clock stays at 1.92 GHz, the GPU work is 13.5 ms and all processes use 142 %. Open: why the clock falls is not established. It needs a GPU with little idle time, but that alone does not decide it (see [Picture shape](#picture-shape)). Every full-size pass costs about 0.7 ms here whatever it draws, so a full-size scene at a steady 60 needs fewer of them: the three effect passes each end in a copy back to the scene target (1.8 ms together when dropped as a test), and a blur chain runs over a target that was only cleared. Measured by dropping draws (`DM_NVN_SKIP_FS`, the picture is wrong), three minutes each at the level's start: without the bloom passes and the copies back, 12.2 ms of GPU work, 60.0 frames a second throughout and the clock at 1.92 GHz; without the copies back alone, 14.1 ms, 60 for 75 s and then 57 to 60 as the clock fell to 1.25 GHz; with everything, 16.8 ms and 53 to 54.

Tried without effect at a full-size scene: merging a pass that only clears into the next pass on the same targets, and leaving out depth or stencil planes a pass does not use (GPU time unchanged at 15.6 ms); switching off the motion sensors (`DM_MOTION=0`), hiding the touch controls (`DM_PAD=0`) and display-only drawables (`backboardd` unchanged).

Full screen without cropping: see [Picture shape](#picture-shape). The game does not ask for the default display resolution (`nn::oe::GetDefaultDisplayResolution` is never called, in handheld or console mode); the size comes from the player's own function, which the display adapter gates. The launcher's Picture setting (Fill) still covers the screen by cropping a picture of another shape.

### Device measurements

With upload tracing enabled, look for `[bf-pass] reuse=1 queue=64 storeUnwritten=… inPassClear=…` at startup. Every 300 frames, `windowPasses` counts constrained passes, `windowSplits` counts exits for changed scissors, `windowClears` counts in-pass partial clears, `storesSkipped` and `storeSkippedMB` count attachments not written back, and `inPassClears` counts full clears kept in their pass. The `[bf-ends]` line names what closed the window's passes: the ten busiest `rp_end()` call sites (`L<line>` in `nvn_mtl_legacy.inc`, `u<line>` in `nvn_legacy_upload.inc`) and, for the fast path's own boundary, the command that forced it. A pass dump (`DM_NVN_PASSDUMP_EVERY`) carries the same call site per pass as a `w` line. With the larger queue enabled, `over32` counts uploads accepted beyond the original limit and `peakQueue` reports the highest occupancy. Compare `queueFull` rejections, passes per frame, GPU time and FPS at similar draw counts. A skipped assignment or additional queued upload does not necessarily save a pass.

The front end can cap the on-device Metal drawable (`DM_BROFORCE_WIDTH`, 1280 when unset); the preset sets `picture`, see [Picture shape](#picture-shape). UIKit controls keep their native resolution. For the original renderer and display resolution together, set `DM_BROFORCE_FAST=0`. Fully quit and relaunch after a change. Remove the override to restore the bundled preset.

Compare the same active level with the same controller and display settings. In `Documents/log.txt`, compare the `timing up to frame` and `on-screen up to frame` lines over matching runs. Check GPU and frame-time p50 and p95 against 16.67 ms. The `[broforce]` counters report totals over the preceding frame span. `forwarded` counts draws using upload sources. `held` counts deferred copies. `fallback` counts indexed draws that required a pass boundary. Check for missing sprites or incorrect colors, especially during explosions.

For upload diagnostics, set `DM_BROFORCE_TRACE_UPLOADS=1` with the fast path enabled, then fully quit and relaunch. The native renderer prints `[bf-upload] trace enabled` at startup. Each 300-frame window has one `[bf-reject]` line per first failed check. The `[bf-upload]` summary should show `accounted=1` when the rejected and held totals cover all copies.

With tracing, look for `[bf-defer] draw-time geometry binding enabled`. The `[bf-defer]` summaries count provisional copies (`lateHeld`), copies matched at draw time (`lateMatched`) and copies drained before a match (`lateFlushed`). The `lateDraws` counter includes only indexed draws submitted to Metal with newly resolved data. `samePass` counts those submitted without reopening the pass. A draw can consume multiple uploads. `[bf-fallback]` lines give the first failed draw check. Rejections at copy time remain in `[bf-reject]`.

For comparison with deferred geometry disabled, compare `unbound` with `nextIndex` and `nextVertex` to identify copies made before binding. The probe compares destination ranges with the previous index address, vertex bindings and vertex or fragment uniforms, then with the next draw's bindings. A match does not prove a shader read the data. Up to 32 rejected copies wait for a draw. `overflow` counts additional copies, and `expired` counts probes left at a command list or reporting boundary. The probe logs counts only. Set `DM_BROFORCE_TRACE_UPLOADS=0` to disable it while retaining the performance settings.

During level loads, `[bf-memory]` reports changes in process headroom and footprint independently of frame progress. Compare those samples with upload events and memory warnings. The app keeps the current session in `Documents/log.txt` and the last three sessions in `log.prev.txt`, `log.prev2.txt` and `log.prev3.txt`.

Run the synthetic legacy Metal checks on macOS with the same build toolchain.

```sh
make -C dm/gfx/tests GAME=010060A00B53C000 check_t_legacy_upload check_t_legacy_pipeline
```
