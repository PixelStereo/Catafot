# Lookoutix

**What the network, the MIDI ports and the DMX universes of this machine are saying, in one window.** An example application of [pxs-qt](https://github.com/PixelStereo/pxs-qt), in one file (`src/main.cpp`).

- **OSCQuery:** the devices found by mDNS (or typed as `host:port`), their tree with live values, a search field, and a widget per parameter to drive it (button, switch, pxs slider or number field, text or JSON arguments).
- **MIDI:** every message of every input.
- **DMX:** the Art-Net and sACN streams heard on the network, as the 512-channel grid.

```sh
git clone --recurse-submodules https://github.com/PixelStereo/Lookoutix.git
cd Lookoutix
./build.sh
```

Qt 6.4 or newer, with Qt WebSockets for devices that push their values. Built on `pxs::oscclient`, `pxs::midi`, `pxs::dmxnet`, `pxs::dmxview`, `pxs::widgets` and `pxs::theme`. AGPL-3.0.
