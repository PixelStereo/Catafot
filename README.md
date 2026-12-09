# Synop

<!-- release-downloads:start -->
No release to download yet.
<!-- release-downloads:end -->

**What the network, the MIDI ports and the DMX universes of this machine are saying, in one window.** An example application of [pxs-qt](https://github.com/PixelStereo/pxs-qt): the device manager in `src/devicemanager/`, with timelines and a log of its own. Every page has the same frame: what there is in a column of 230 px on the left, the selected one on the right.

A rail of kinds, each with a list on the left and the page of the selected row on the right. A row is a **device**; where it is connected is on its page, under **Sends to** and **Receives from**, as many lines as wanted. Ports are never made or removed by hand: choosing an address or a port makes it, and one nothing uses goes. Changing a line moves that device only; when others are still on the port it left, one button takes them along. What is sent to a device reaches every port it sends to. A MIDI port or an audio device that is not on the machine is shown as *not here*, by its name, and another one can be chosen. Alt-click on the rail mutes a kind: nothing of it is sent or heard.

- **OSC:** the addresses (`host:port`) a device sends to, the UDP ports it receives from, and a message to try them.
- **OSCQuery:** the servers found by mDNS, or added by `host:port`; the tree with a search field and, in each row, the live widgets of the node for whatever type it has (`pxs::remoteview::NodeEditor`: slider, switch, menu, text, colour, XY pad, MIDI, binary data, time tag, one widget for each argument).
- **MIDI:** the ports a device is on (of the machine, or virtual), and a control change to try them.
- **DMX:** the Art-Net and sACN outputs, and the 512-channel grid of a universe: monitor the network, click channels to send them.
- **Timecode:** read from a MIDI port (MTC) or an audio input (LTC), or made here (rate, start, run); sent as MTC to MIDI ports, as LTC to a channel of audio outputs, and as ATC in an NDI source (needs the NDI Runtime).
- **Audio:** a device of the machine, the level of its input and a test signal for its output.
- **Timeline:** as many timelines as wanted (a list on the left, the selected one and its tracks on the right), each with tracks with keys or a wave, aimed at a MIDI device (control change, pitch bend, pressure, program, note), an OSC device (a float at an address) or a DMX channel. A device removed stays named on its tracks, and one button gives them all to another.
- **Log:** what is sent and heard.

What is made by hand is kept between launches, and each device made, connected, edited or removed, the settings of a timecode, the DMX outputs and the timeline, is one step to undo (Ctrl/Cmd+Z, Shift+Ctrl/Cmd+Z).

```sh
git clone --recurse-submodules https://github.com/PixelStereo/Synop.git
cd Synop
./build.sh
```

Qt 6.4 or newer with Qt Multimedia, and Qt WebSockets for devices that push their values. AGPL-3.0.

## Structure

- `src/devicemanager/` (library `devicemanager`): the device manager, with nothing of Synop in it. The host gives its `pxs::devices::Devices` and its DMX sender, adds the pages it wants, and hears what is sent through hooks.
- `src/devicemanager/media/` (library `devicemanager_media`): timecode and audio, which need Qt Multimedia and miniaudio.
- `src/`: Synop itself: the window that puts the pages together, the timeline, the log, the NDI timecode.

## Test

```sh
cmake -S . -B build -DSYNOP_BUILD_TESTS=ON && cmake --build build && ctest --test-dir build --output-on-failure
```

`devicemanager`: the device manager on its own, driven offscreen (connections, several outputs over UDP, muting, timecode, audio page, the controls of an OSCQuery server). `manager`: Synop's window, its file, the timeline and the log. `project`: the file of what is made by hand (atomic write, version, a damaged file put aside). All run on Linux in the CI.

## Install

- **macOS** (a zip for Apple Silicon, one for Intel): the application is signed ad hoc, not notarized. At the first launch, allow it in System Settings › Privacy & Security › Open Anyway. If macOS says it is damaged, and only for a file downloaded here: `xattr -dr com.apple.quarantine "/Applications/Synop <version>.app"`.
- **Windows**: run the installer (not signed: More info › Run anyway).
- **Linux and Raspberry Pi 4/5 (64-bit)**: `chmod +x Synop-linux-*.AppImage` and run it.

## Release

Push a tag `vX.Y.Z`: the `Desktop builds` workflow builds, starts and publishes the files, and updates the links above.
