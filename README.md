<p align="center">
  <img src="packaging/synop.png" alt="Synop" width="128">
</p>

<h1 align="center">Synop</h1>

<p align="center">
  <strong>Something isn't answering. Find out which side is silent.</strong><br>
  Everything your machine says over the network, MIDI and DMX, in one window.<br>
  OSC · OSCQuery · MIDI · DMX · Timecode · Audio · Timelines
</p>

<p align="center">
  macOS · Windows · Linux · Raspberry Pi &nbsp;|&nbsp; Free and open source
</p>

## Download

<!-- release-downloads:start -->
**LATEST VERSION · [v0.0.1](https://github.com/PixelStereo/Synop/releases/tag/v0.0.1)**

[![macOS Apple Silicon](https://img.shields.io/badge/macOS-Apple_Silicon-6b7787?style=for-the-badge&logo=apple&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/Synop/releases/download/v0.0.1/Synop-macos-arm64-v0.0.1.zip)&nbsp;&nbsp;[![macOS Intel](https://img.shields.io/badge/macOS-Intel-515b69?style=for-the-badge&logo=apple&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/Synop/releases/download/v0.0.1/Synop-macos-x64-v0.0.1.zip)&nbsp;&nbsp;[![Windows Installer](https://img.shields.io/badge/Windows-Installer-2b6fb6?style=for-the-badge&logo=windows&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/Synop/releases/download/v0.0.1/Synop-windows-x64-v0.0.1-Setup.exe)&nbsp;&nbsp;[![Linux AppImage](https://img.shields.io/badge/Linux-AppImage-b8821c?style=for-the-badge&logo=linux&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/Synop/releases/download/v0.0.1/Synop-linux-x64-v0.0.1.AppImage)&nbsp;&nbsp;[![Raspberry Pi AppImage](https://img.shields.io/badge/Raspberry_Pi-AppImage-a22846?style=for-the-badge&logo=raspberrypi&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/Synop/releases/download/v0.0.1/Synop-linux-arm64-v0.0.1.AppImage)
<!-- release-downloads:end -->

---

## Why Synop?

You have a lighting desk, a synth, a media server, a phone running TouchOSC, an Art-Net node that may or may not be alive. Something doesn't answer, and you don't know which side is silent.

Synop sits in the middle. It **finds** what is out there, **lets you talk to it**, and **shows you what is said** — without a patch bay, a config file or a terminal.

## What you can do

### 🔌 One device, all its connections
A **device** is the thing you care about; where it is connected is written on its page, under **Sends to** and **Receives from**, as many lines as you want. Pick an address or a port and it exists — nothing to create, nothing to clean up. Move a device to another port and, if friends were still on the old one, one button takes them along.

### 📡 OSC
Choose the addresses (`host:port`) a device sends to and the UDP ports it listens on. Fire a test message and see if it lands.

### 🔍 OSCQuery
Servers appear on their own through mDNS, or add one by `host:port`. Browse the whole tree, search it, and play with **live widgets** that match each parameter: slider, switch, menu, text, colour picker, XY pad, MIDI, binary data, time tag — one widget per argument.

### 🎹 MIDI
Hardware or virtual ports, sent to and received from. Send a control change to check the cable. A port that's unplugged stays visible as *not here*, and you can point to another one in a click.

### 💡 DMX
Art-Net and sACN outputs, plus a **512-channel grid** for any universe: watch the network live, or click channels to send values.

### ⏱ Timecode
Read it from MIDI (MTC) or an audio input (LTC), or generate it right here — rate, start, run. Send it out as **MTC** to MIDI ports, **LTC** to the channel of an audio output, or **ATC** inside an NDI or OMT source (needs the matching runtime).

### 🔊 Audio
See the level of any input, send a test signal to any output.

### 🎞 Timelines
As many as you need. Each has tracks of keys or waves aimed at a **MIDI** device (control change, pitch bend, pressure, program, note), an **OSC** device (a float at an address) or a **DMX** channel. Replace a missing device on all its tracks with one button.

### 📜 Log
Everything sent, everything heard, in one place.

## Small things that matter

- **Alt-click** a kind in the rail to mute it: nothing of it is sent or heard.
- Everything you set up is **kept between launches**.
- **Undo / redo** (<kbd>Ctrl/Cmd</kbd>+<kbd>Z</kbd>, <kbd>Shift</kbd>+<kbd>Ctrl/Cmd</kbd>+<kbd>Z</kbd>) for each device made, connected, edited or removed, timecode settings, DMX outputs and the timeline.
- Every page has the same frame: the list in a 230 px column on the left, the selected item on the right. Learn one, know them all.

## Install

- **macOS** (Apple Silicon and Intel zips): the app is signed ad hoc, not notarized. On first launch, allow it in *System Settings › Privacy & Security › Open Anyway*. If macOS says it is damaged (only for a file downloaded here):
  ```sh
  xattr -dr com.apple.quarantine "/Applications/Synop <version>.app"
  ```
- **Windows**: run the installer (not signed: *More info › Run anyway*).
- **Linux and Raspberry Pi 4/5 (64-bit)**: make the AppImage executable and run it:
  ```sh
  chmod +x Synop-linux-*.AppImage
  ```

## License

[AGPL-3.0](LICENSE) — a [Pixel Stereo](https://github.com/PixelStereo) project.

