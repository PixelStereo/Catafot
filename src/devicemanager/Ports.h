// The ports of a device, handled for the user: nobody makes or removes a port by hand. Choosing where a device is connected (an address,
// a MIDI port of the machine, an audio device) takes the port that is already there for it, or makes it; a port nothing is connected to
// goes. Audio ports are the exception: they are rows of their own (their level, their test signal), so they stay until they are removed.
// Several devices may share a port: changing where one of them is connected never moves the others (see moveAll for when it should).
// No widgets here.
#pragma once
#include <pxs/Devices.h>

#include <QString>
#include <QStringList>
#include <optional>
#include <vector>
#include <string>

namespace devman {

namespace dev = pxs::devices;
using dev::Direction;
using dev::Kind;
using Device = pxs::core::device::Device;
using Endpoint = pxs::core::device::Endpoint;
using Patch = pxs::core::device::Patch;

inline QString qs(const std::string &s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
inline std::string ss(const QString &s) { return s.toUtf8().toStdString(); }

namespace ports {

// ---- the points of the transport, as they are described before there is a port for them
Endpoint osc(const QString &host, int port);
Endpoint oscListen(int port);                    // every interface: what an OSC input listens on
Endpoint midi(const QString &portName);          // a port of the machine; empty: the first one
Endpoint virtualMidi(const QString &name);       // the application's own ports "<name> In" and "<name> Out"
Endpoint audio(const QString &device);           // "@default": the system's

// What a port is, as shown: what it points at, never a name that could be stale
QString label(const Endpoint &e);
// A port of the machine, or an audio device, that is not there now; and its label saying so
bool missing(const dev::Devices &devices, const Endpoint &e);
QString describe(const dev::Devices &devices, const Endpoint &e);

quint64 find(const dev::Devices &devices, const Endpoint &like); // 0: none
quint64 obtain(dev::Devices &devices, const Endpoint &like);     // found, or made

std::vector<const Device *> users(const dev::Devices &devices, quint64 endpoint); // the devices connected to it
void prune(dev::Devices &devices, quint64 endpoint);                              // removed when nothing uses it (not audio)

// ---- the connections of a device. False: refused (see Devices::patchProblem), and nothing changed
bool connect(dev::Devices &devices, quint64 device, const Endpoint &to, Direction direction, int channel = 1);
bool relink(dev::Devices &devices, quint64 device, const Patch &from, const Endpoint &to); // this device only
bool disconnect(dev::Devices &devices, quint64 device, const Patch &patch);
// Every device connected to `from` goes to `to`; `only` keeps it to the connections of one direction, `except` leaves one device as it is
void moveAll(dev::Devices &devices, quint64 from, quint64 to, std::optional<Direction> only = std::nullopt, quint64 except = 0);
void removeDevice(dev::Devices &devices, quint64 device);      // and the ports only it used

// An audio port is a row of its own: choosing another device of the machine keeps it and what is connected to it, unless there is
// already a port for that device, which then takes the connections. The id of the port that is left
quint64 retargetAudio(dev::Devices &devices, quint64 endpoint, const QString &device);

int freeOscPort(const dev::Devices &devices, Direction direction);    // 9001, 9002… (inputs: 8001…): none that a device uses
QString freeMidiPort(const dev::Devices &devices, Direction direction); // the first of the machine no device uses, else the first

} // namespace ports
} // namespace devman
