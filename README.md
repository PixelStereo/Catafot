# Lookoutix

**What the network, the MIDI ports and the DMX universes of this machine are saying, in one window.** An example application of [pxs-qt](https://github.com/PixelStereo/pxs-qt), (`src/Manager.h` is the Device Manager).

A rail of kinds, each with a list on the left and the page of the selected row on the right. A device and its port are one row, made and removed together.

- **OSC:** a receiver (host, port) and a message to send it.
- **OSCQuery:** the servers found by mDNS, or added by `host:port`; the tree with live values, a search field, and the control of the selected parameter (pxs slider or number, switch, button, text or JSON arguments).
- **MIDI:** a port (or the virtual one of Lookoutix), patched In and Out, and what comes in.
- **DMX:** the Art-Net and sACN outputs, and the 512-channel grid of a universe: monitor the network, click channels to send them.
- **Timecode:** read from a MIDI port (MTC) or an audio input (LTC).
- **Audio:** a device of the machine and the level of its input.

What is made by hand is kept between launches.

```sh
git clone --recurse-submodules https://github.com/PixelStereo/Lookoutix.git
cd Lookoutix
./build.sh
```

Qt 6.4 or newer with Qt Multimedia, and Qt WebSockets for devices that push their values. Built on `pxs::devices`, `pxs::oscclient`, `pxs::midi`, `pxs::timecode`, `pxs::dmxout`, `pxs::dmxoutview`, `pxs::dmxnet`, `pxs::dmxview`, `pxs::widgets` and `pxs::theme`. AGPL-3.0.
