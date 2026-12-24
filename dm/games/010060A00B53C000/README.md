# Broforce 1.1.3167

This profile is tied to title ID `010060A00B53C000` and update `v327680`. Use the [Broforce build command](../../../README.md#build-on-an-apple-silicon-mac). The module IDs in [game.tsv](game.tsv) and the original instruction checks in [patches.py](patches.py) protect against applying Unity callbacks to a different layout.

## Memory

The host tries a 4096 MiB virtual reservation before graphics startup. Smaller layouts reduce the guest pool and keep at least 128 MiB of stack space. A successful reservation does not guarantee that the device can keep every page resident.

By default, low memory headroom selects sparse file backing for the guest heap. The temporary file is unlinked after opening. The host falls back to anonymous pages if the backing is unavailable or would leave less than 2 GiB free. Keep several GiB free on the device. The two requested memory entitlements are in [ios.entitlements](ios.entitlements).

## Graphics and audio

The build uses the legacy renderer's `a10x` preset on the A10, handheld mode and 764 shader entries. The shader tables contain identifiers and translation metadata. The actual shaders are built from the local game. The CPU staging fallback tracks up to four upload rings with a combined 32 MiB limit. It releases them on shutdown, idle cleanup or resize after checking ownership.

For a device check, start a level, pass the countdown and return to the launcher. Test sound before and after connecting a controller, then background and resume the app. The audio diagnostic reports the output port type and channel count. The app leaves output selection to iPadOS.
