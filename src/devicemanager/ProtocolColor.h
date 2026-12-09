// The colour of each kind of device, from the palette (pxs::Palette: osc, oscQuery, midi, dmx, timecode, audio): the rail, the rows of a list and
// the Log tell the protocols apart by it. A page that is not a protocol takes the accent.
#pragma once
#include "Ports.h"

#include <pxs/Theme.h>

#include <QColor>

namespace devman {

inline QColor protocolColor(Kind kind)
{
    const pxs::Palette p = pxs::current();
    switch (kind) {
    case Kind::Osc: return p.osc;
    case Kind::OscQuery: return p.oscQuery;
    case Kind::Midi: return p.midi;
    case Kind::Dmx: return p.dmx;
    case Kind::Timecode: return p.timecode;
    case Kind::Audio: return p.audio;
    }
    return p.link;
}

} // namespace devman
