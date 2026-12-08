# Synop

<!-- release-downloads:start -->
No release to download yet.
<!-- release-downloads:end -->

**What the network, the MIDI ports and the DMX universes of this machine are saying, in one window.** An example application of [pxs-qt](https://github.com/PixelStereo/pxs-qt), (`src/Manager.h` is the Device Manager).

A rail of kinds, each with a list on the left and the page of the selected row on the right. A device and its port are one row, made and removed together.

- **OSC:** a receiver (host, port) and a message to send it.
- **OSCQuery:** the servers found by mDNS, or added by `host:port`; the tree with live values, a search field, and the control of the selected parameter (pxs slider or number, switch, button, text or JSON arguments).
- **MIDI:** a port (or the virtual one of Synop), patched In and Out, and what comes in.
- **DMX:** the Art-Net and sACN outputs, and the 512-channel grid of a universe: monitor the network, click channels to send them.
- **Timecode:** read from a MIDI port (MTC) or an audio input (LTC), or made here (rate, start, run); sent as MTC to MIDI ports, as LTC to a channel of audio outputs, and as ATC in an NDI source (needs the NDI Runtime).
- **Audio:** a device of the machine and the level of its input.
- **Timeline:** MIDI messages of every kind (on one or several channels) and OSC messages with every argument type, at a time or over a length with a value going from one number to another, to the ports of the manager.

What is made by hand is kept between launches, and each device or port made, edited or removed, , the settings of a timecode, the DMX outputs and the timeline, is one step to undo (Ctrl/Cmd+Z, Shift+Ctrl/Cmd+Z).

```sh
git clone --recurse-submodules https://github.com/PixelStereo/Synop.git
cd Synop
./build.sh
```

Qt 6.4 or newer with Qt Multimedia, and Qt WebSockets for devices that push their values. Built on `pxs::devices`, `pxs::oscclient`, `pxs::midi`, `pxs::timecode`, `pxs::dmxout`, `pxs::dmxoutview`, `pxs::dmxnet`, `pxs::dmxview`, `pxs::widgets` and `pxs::theme`. AGPL-3.0.

## Test

```sh
cmake -S . -B build -DSYNOP_BUILD_TESTS=ON && cmake --build build && ctest --test-dir build --output-on-failure
```

`manager`: the Device Manager driven offscreen as a person does (the + and −, a rename, the timecode, the audio page), then undone and redone. `project`: the file of what is made by hand (atomic write, version, a damaged file put aside). Both run on Linux in the CI.

## Install

- **macOS** (a zip for Apple Silicon, one for Intel): the application is signed ad hoc, not notarized. At the first launch, allow it in System Settings › Privacy & Security › Open Anyway. If macOS says it is damaged, and only for a file downloaded here: `xattr -dr com.apple.quarantine "/Applications/Synop <version>.app"`.
- **Windows**: run the installer (not signed: More info › Run anyway).
- **Linux and Raspberry Pi 4/5 (64-bit)**: `chmod +x Synop-linux-*.AppImage` and run it.

## Release

Push a tag `vX.Y.Z`: the `Desktop builds` workflow builds, starts and publishes the files, and updates the links above.
