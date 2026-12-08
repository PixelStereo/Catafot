// What every part of the device manager works with. The devices are the host's; the history and the router are shared by the pages.
// The hooks tell the host what happens, for its log: none is needed.
#pragma once
#include "History.h"
#include "Router.h"

#include <QJsonArray>
#include <functional>

namespace devman {

struct Context {
    Context(dev::Devices &d, const QString &name) : devices(d), appName(name), history(d), router(d) {}

    dev::Devices &devices;
    QString appName; // names the virtual MIDI port, the DMX source
    History history;
    Router router;

    // The OSCQuery pages: a value written to a server, and one it told
    std::function<void(const QString &server, const QString &path, const QJsonArray &value)> remoteWrote, remoteReceived;
};

} // namespace devman
