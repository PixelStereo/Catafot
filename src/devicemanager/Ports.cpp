#include "Ports.h"

#include <pxs/Midi.h>

#include <QObject>
#include <algorithm>
#include <set>

namespace devman::ports {

Endpoint osc(const QString &host, int port)
{
    Endpoint e;
    e.kind = Kind::Osc;
    e.host = ss(host.trimmed());
    e.port = quint16(port);
    e.name = ss(QStringLiteral("%1:%2").arg(host.trimmed()).arg(port));
    return e;
}

Endpoint oscListen(int port) { return osc(QStringLiteral("0.0.0.0"), port); }

Endpoint midi(const QString &portName)
{
    Endpoint e;
    e.kind = Kind::Midi;
    e.midiPort = ss(portName);
    e.name = portName.isEmpty() ? std::string("MIDI") : ss(portName);
    return e;
}

Endpoint virtualMidi(const QString &name)
{
    Endpoint e;
    e.kind = Kind::Midi;
    e.midiPort = pxs::core::device::kVirtualMidiPort;
    e.name = ss(name);
    return e;
}

Endpoint audio(const QString &device)
{
    Endpoint e;
    e.kind = Kind::Audio;
    e.audioDevice = ss(device);
    e.name = device == QLatin1String("@default") ? std::string("Audio") : ss(device);
    return e;
}

QString label(const Endpoint &e)
{
    switch (e.kind) {
    case Kind::Osc:
        if (e.host == "0.0.0.0") return QObject::tr("UDP port %1").arg(e.port);
        [[fallthrough]];
    case Kind::OscQuery: return QStringLiteral("%1:%2").arg(qs(e.host)).arg(e.port);
    case Kind::Midi:
        if (e.isVirtual()) return QObject::tr("%1 (virtual port)").arg(qs(e.name));
        return e.midiPort.empty() ? QObject::tr("First MIDI port of the machine") : qs(e.midiPort);
    case Kind::Audio:
        return e.audioDevice.empty() || e.audioDevice == "@default" ? QObject::tr("System default") : qs(e.audioDevice);
    default: return qs(e.name);
    }
}

bool missing(const dev::Devices &devices, const Endpoint &e)
{
    if (e.kind == Kind::Midi) {
        if (e.isVirtual() || e.midiPort.empty()) return false;
        const QString port = qs(e.midiPort);
        return !pxs::midi::inputNames().contains(port) && !pxs::midi::outputNames().contains(port);
    }
    if (e.kind == Kind::Audio) {
        if (e.audioDevice.empty() || e.audioDevice == "@default") return false;
        const QString name = qs(e.audioDevice);
        const QStringList known = devices.audioDeviceNames(true) + devices.audioDeviceNames(false);
        return !known.isEmpty() && !known.contains(name); // an application that lists none cannot tell
    }
    return false; // a network address says it in its state: it cannot be known from a list
}

QString describe(const dev::Devices &devices, const Endpoint &e)
{
    return missing(devices, e) ? QObject::tr("%1 (not here)").arg(label(e)) : label(e);
}

quint64 find(const dev::Devices &devices, const Endpoint &like)
{
    const std::string key = like.key();
    for (const Endpoint *e : devices.endpoints())
        if (e->kind == like.kind && e->key() == key) return e->id;
    return 0;
}

quint64 obtain(dev::Devices &devices, const Endpoint &like)
{
    if (const quint64 id = find(devices, like)) return id;
    return devices.addEndpoint(like);
}

std::vector<const Device *> users(const dev::Devices &devices, quint64 endpoint)
{
    std::vector<const Device *> out;
    for (const Device *d : devices.all())
        if (std::any_of(d->patches.begin(), d->patches.end(), [endpoint](const Patch &p) { return p.endpoint == endpoint; }))
            out.push_back(d);
    return out;
}

void prune(dev::Devices &devices, quint64 endpoint)
{
    const Endpoint *e = devices.endpoint(endpoint);
    if (!e || !e->manual || e->kind == Kind::Audio || !users(devices, endpoint).empty()) return;
    devices.removeEndpoint(endpoint);
}

bool connect(dev::Devices &devices, quint64 device, const Endpoint &to, Direction direction, int channel)
{
    const Device *d = devices.find(device);
    if (!d) return false;
    const bool existed = find(devices, to) != 0;
    const quint64 eid = obtain(devices, to);
    if (!eid) return false;
    Device copy = *devices.find(device);
    Patch patch;
    patch.endpoint = eid;
    patch.direction = direction;
    patch.channel = channel;
    if (std::find(copy.patches.begin(), copy.patches.end(), patch) != copy.patches.end()) return true;
    copy.patches.push_back(patch);
    if (devices.set(copy)) return true;
    if (!existed) devices.removeEndpoint(eid);
    return false;
}

bool relink(dev::Devices &devices, quint64 device, const Patch &from, const Endpoint &to)
{
    const Device *d = devices.find(device);
    if (!d || std::find(d->patches.begin(), d->patches.end(), from) == d->patches.end()) return false;
    const bool existed = find(devices, to) != 0;
    const quint64 eid = obtain(devices, to);
    if (!eid) return false;
    if (eid == from.endpoint) return true;
    Device copy = *devices.find(device);
    Patch moved = from;
    moved.endpoint = eid;
    const auto at = std::find(copy.patches.begin(), copy.patches.end(), from);
    if (std::find(copy.patches.begin(), copy.patches.end(), moved) != copy.patches.end()) copy.patches.erase(at); // already there
    else *at = moved;
    if (!devices.set(copy)) {
        if (!existed) devices.removeEndpoint(eid);
        return false;
    }
    prune(devices, from.endpoint);
    return true;
}

bool disconnect(dev::Devices &devices, quint64 device, const Patch &patch)
{
    const Device *d = devices.find(device);
    if (!d) return false;
    Device copy = *d;
    const auto at = std::find(copy.patches.begin(), copy.patches.end(), patch);
    if (at == copy.patches.end()) return false;
    copy.patches.erase(at);
    if (!devices.set(copy)) return false;
    prune(devices, patch.endpoint);
    return true;
}

void moveAll(dev::Devices &devices, quint64 from, quint64 to, std::optional<Direction> only, quint64 except)
{
    if (from == to || !devices.endpoint(from) || !devices.endpoint(to)) return;
    std::vector<quint64> ids;
    for (const Device *d : users(devices, from))
        if (d->id != except) ids.push_back(d->id);
    for (const quint64 id : ids) {
        Device copy = *devices.find(id);
        std::vector<Patch> patches;
        for (Patch p : copy.patches) {
            if (p.endpoint == from && (!only || p.direction == *only)) p.endpoint = to;
            if (std::find(patches.begin(), patches.end(), p) == patches.end()) patches.push_back(p);
        }
        copy.patches = patches;
        devices.set(copy);
    }
    prune(devices, from);
}

void removeDevice(dev::Devices &devices, quint64 device)
{
    const Device *d = devices.find(device);
    if (!d || !d->manual) return;
    std::set<quint64> used;
    for (const Patch &p : d->patches) used.insert(p.endpoint);
    devices.remove(device);
    for (const quint64 eid : used) prune(devices, eid);
}

quint64 retargetAudio(dev::Devices &devices, quint64 endpoint, const QString &device)
{
    const Endpoint *e = devices.endpoint(endpoint);
    if (!e || e->kind != Kind::Audio) return 0;
    const quint64 other = find(devices, audio(device));
    if (other == endpoint) return endpoint;
    if (other) {
        moveAll(devices, endpoint, other);
        devices.removeEndpoint(endpoint);
        return other;
    }
    Endpoint copy = *e;
    if (copy.name == audio(qs(copy.audioDevice)).name) copy.name = audio(device).name; // a name nobody typed follows the device
    copy.audioDevice = ss(device);
    devices.setEndpoint(copy);
    return endpoint;
}

int freeOscPort(const dev::Devices &devices, Direction direction)
{
    std::set<int> taken;
    for (const Endpoint *e : devices.endpoints())
        if (e->kind == Kind::Osc) taken.insert(e->port);
    int port = direction == Direction::In ? 8001 : 9001;
    while (taken.count(port) && port < 65535) ++port;
    return port;
}

QString freeMidiPort(const dev::Devices &devices, Direction direction)
{
    const QStringList names = direction == Direction::In ? pxs::midi::inputNames() : pxs::midi::outputNames();
    for (const QString &name : names)
        if (!find(devices, midi(name))) return name;
    return names.value(0);
}

} // namespace devman::ports
