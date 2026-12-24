# nxnative for Broforce

This fork targets Broforce **1.1.3167 (v327680)** on the seventh-generation iPad with the A10 Fusion and iPadOS 15.5. This configuration has reached playable levels on hardware. Frame rate varies by scene. Other game revisions and devices are untested here.

This is a source-only fork of [icey9527/nxnative](https://github.com/icey9527/nxnative/tree/cb60be17fe3f0dcec574c94b3dbcc99b7d9ee1b1), based on [nxnative](https://github.com/seedds/nxnative). The original iOS 15 branch remains available as [ios15.6](https://github.com/icey9527/nxnative/tree/ios15.6). The [MIT license](LICENSE) covers the project code. Bring your own game files.

## Build on an Apple silicon Mac

The tested toolchain uses Xcode 27.1 with the iOS platform and Metal compiler, Python 3.12 and .NET SDK 10. Use `DEVELOPER_DIR` in your build shell to select an alternate Xcode without changing the system selection. Check that `xcrun -sdk iphoneos metal --version` works.

With Homebrew and .NET SDK 10 installed, run these commands at the root of the checkout.

```sh
brew install xcodegen zstd glslang
python3 -m venv build/venv
source build/venv/bin/activate
python3 -m pip install lz4 'capstone>=5,<6' fonttools nsz zbic "backports.zstd; python_version < '3.14'"
```

Keep a complete, already extracted **v327680** game directory outside this checkout. Its layout should look like this.

```text
Broforce/
  exefs/
    main
    main.npdm
    rtld
    sdk
    subsdk0
  romfs/
    Data/
      ...
  control.nacp    (optional, game version and supported languages)
  icon.jpg        (optional, home screen icon)
```

Use the full updated RomFS tree. Apply any compatible, locally supplied translation to that tree before building. The default language is `en-US`. The build command accepts extracted files and requires no console keys.

```sh
python3 scripts/build_broforce.py ../Broforce
```

The script checks the title and module build IDs, compiles the legacy shaders, checks the resource limits, then signs the app ad hoc and verifies its memory entitlements. The output is **`build/Broforce.ipa`**. Use a compatible installer such as TrollStore that preserves the entitlements on the target device. Launch Broforce and tap **Play**.

**Keep the IPA private.** It contains your game. Keep dumps, saves, translations and build output out of Git. Review and redact logs before sharing any excerpt. Full logs can contain local paths, device details and memory addresses.

## What changed

- The handheld profile selects legacy Metal and the BC texture fallback on A10.
- The host reserves guest memory early and reduces the requested size if a contiguous reservation fails. It can use a temporary file for the heap under memory pressure.
- The renderer registers Metal buffers before tracking memory changes and handles explicit shader unbinding.
- A bounded staging buffer handles failed Unity texture upload allocations on the supported game revision.
- Audio stays active when iPadOS delivers a delayed suspension notice after the app has resumed. Live interruptions still use the normal audio session handling.

See [profile notes](dm/games/010060A00B53C000/README.md) for details and [the base project's README](https://github.com/icey9527/nxnative/blob/cb60be17fe3f0dcec574c94b3dbcc99b7d9ee1b1/README.md) for the general toolchain.

## Run the host tests

```sh
scripts/test_broforce.sh
```

These macOS tests use synthetic memory limits and upload descriptors. Allow 6 GiB of free disk space for the sparse mapping tests. No game files are needed. Device testing is still required for gameplay, frame pacing and controller audio.
