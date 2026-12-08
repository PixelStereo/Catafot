#include "Router.h"

#include <pxs/Midi.h>

#include <QSet>

namespace devman {

Router::Router(dev::Devices &devices, QObject *parent) : QObject(parent), m_devices(devices)
{
    connect(&m_devices, &dev::Devices::changed, this, [this] { prune(); });
}

Router::~Router() = default;

void Router::setMuted(Kind kind, bool on)
{
    if (muted(kind) == on) return;
    if (on) m_muted.insert(kind);
    else m_muted.erase(kind);
    if (kind == Kind::Midi && on) {
        // A note started is ended before its port is let go: nothing would release it afterwards
        for (const auto &[name, notes] : m_sounding)
            if (const auto out = m_outputs.value(name))
                for (const auto &[channel, note] : notes) {
                    const std::vector<uint8_t> off{uint8_t(0x80 | channel), note, 0};
                    out->send(off);
                    if (sentMidi) sentMidi(name, off);
                }
        m_sounding.clear();
        m_outputs.clear();
    }
    emit muteChanged();
}

Router::Result Router::sendOsc(quint64 device, const QString &path, double value)
{
    Result r;
    if (muted(Kind::Osc)) return {0, tr("OSC is muted")};
    const Device *d = m_devices.find(device);
    if (!d || d->kind != Kind::Osc) return {0, tr("The device is gone")};
    for (const Patch &p : d->patches) {
        if (p.direction != Direction::Out) continue;
        const Endpoint *e = m_devices.endpoint(p.endpoint);
        if (!e) continue;
        // Devices resolves names without blocking: a host not found yet, or not at all, is said and not waited for
        if (m_devices.sendTo(p.endpoint, path, 'f', value)) {
            ++r.sent;
            if (sentOsc) sentOsc(*e, path, value);
        } else {
            r.problem = QStringLiteral("%1: %2").arg(ports::label(*e), m_devices.endpointStatus(p.endpoint));
        }
    }
    if (!r.sent && r.problem.isEmpty()) r.problem = tr("%1 sends to nothing").arg(qs(d->name));
    return r;
}

std::shared_ptr<pxs::midi::Output> Router::output(const Endpoint &port, QString *name, QString *error)
{
    const bool isVirtual = port.isVirtual();
    QString wanted = isVirtual ? qs(pxs::core::device::virtualPortName(port, Direction::Out)) : qs(port.midiPort);
    if (wanted.isEmpty()) wanted = pxs::midi::outputNames().value(0);
    if (name) *name = wanted;
    if (wanted.isEmpty()) {
        if (error) *error = tr("No MIDI output on this machine");
        return {};
    }
    if (auto held = m_outputs.value(wanted)) return held; // asked for once: opening takes the lock of the ports
    std::shared_ptr<pxs::midi::Output> out;
    if (isVirtual) {
        out = pxs::midi::virtualOutput(wanted, error);
    } else {
        auto opened = std::make_shared<pxs::midi::Output>();
        if (opened->open(wanted, error)) out = std::move(opened);
    }
    if (out) m_outputs.insert(wanted, out);
    return out;
}

Router::Result Router::sendMidiTo(const Endpoint &port, const std::vector<std::vector<uint8_t>> &messages)
{
    if (muted(Kind::Midi)) return {0, tr("MIDI is muted")};
    const Endpoint copy = port; // opening a port may run the event loop, and the endpoint may go meanwhile
    QString name, error;
    const auto out = output(copy, &name, &error);
    if (!out) return {0, error.isEmpty() ? tr("%1 cannot be opened").arg(name) : error};
    for (const auto &bytes : messages) {
        out->send(bytes);
        if (bytes.size() == 3 && (bytes[0] & 0xE0) == 0x80) { // 0x8n, 0x9n
            const std::pair<uint8_t, uint8_t> note{uint8_t(bytes[0] & 0x0F), bytes[1]};
            if ((bytes[0] & 0x10) && bytes[2]) m_sounding[name].insert(note);
            else m_sounding[name].erase(note);
        }
        if (sentMidi) sentMidi(name, bytes);
    }
    return {1, QString()};
}

Router::Result Router::sendMidi(quint64 device, const std::vector<std::vector<uint8_t>> &messages)
{
    Result r;
    if (muted(Kind::Midi)) return {0, tr("MIDI is muted")};
    const Device *d = m_devices.find(device);
    if (!d || d->kind != Kind::Midi) return {0, tr("The device is gone")};
    const QString deviceName = qs(d->name);
    std::vector<Endpoint> outputs;
    for (const Patch &p : d->patches)
        if (p.direction == Direction::Out)
            if (const Endpoint *e = m_devices.endpoint(p.endpoint)) outputs.push_back(*e);
    for (const Endpoint &e : outputs) {
        const Result one = sendMidiTo(e, messages);
        r.sent += one.sent;
        if (!one.problem.isEmpty()) r.problem = one.problem;
    }
    if (outputs.empty()) r.problem = tr("%1 sends to nothing").arg(deviceName);
    return r;
}

// Kept: the application's own ports that are still patched, and those of the machine that are patched and there. One pulled out is let go,
// so that it is opened again once it is back: the handle held would send nowhere
void Router::prune()
{
    if (m_outputs.isEmpty()) return;
    QSet<QString> own, machine;
    const QStringList present = pxs::midi::outputNames();
    for (const Endpoint *e : m_devices.endpoints()) {
        if (e->kind != Kind::Midi) continue;
        if (e->isVirtual()) own.insert(qs(pxs::core::device::virtualPortName(*e, Direction::Out)));
        else machine.insert(e->midiPort.empty() ? present.value(0) : qs(e->midiPort));
    }
    for (auto it = m_outputs.begin(); it != m_outputs.end();) {
        if (own.contains(it.key()) || (machine.contains(it.key()) && present.contains(it.key()))) {
            ++it;
            continue;
        }
        m_sounding.erase(it.key());
        it = m_outputs.erase(it);
    }
}

} // namespace devman
