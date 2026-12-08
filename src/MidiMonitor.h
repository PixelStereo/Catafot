#pragma once
#include "Common.h"
#include "Messages.h"

#include <pxs/Midi.h>

#include <QObject>
#include <QTimer>
#include <map>

// Every MIDI input of the machine and the application's virtual ones, each message in the Log as it came. Looked for again
// every few seconds, so that a controller plugged in is heard.
class MidiMonitor : public QObject
{
public:
    explicit MidiMonitor(QObject *parent = nullptr) : QObject(parent)
    {
        connect(&m_scan, &QTimer::timeout, this, [this] { scan(); });
        m_scan.start(2000);
        scan();
    }
    ~MidiMonitor() override
    {
        for (auto &[name, s] : m_hardware) s.first->stop(s.second);
        for (auto &[name, s] : m_virtual)
            if (auto in = s.first.lock()) in->stop(s.second);
    }

    // Muted: every input is let go, and none is looked for
    void setActive(bool active)
    {
        m_active = active;
        if (!active) {
            for (auto &[name, s] : m_hardware) s.first->stop(s.second);
            m_hardware.clear();
            for (auto &[name, s] : m_virtual)
                if (auto in = s.first.lock()) in->stop(s.second);
            m_virtual.clear();
            m_tried.clear();
        } else {
            scan();
        }
    }

private:
    static int listen(pxs::midi::SharedInput &in)
    {
        return in.listen([name = in.name()](const uint8_t *m, size_t n) {
            logEvent(EventLog::MidiIn, [&] { return name + QStringLiteral(" · ") + midiText(m, n); });
        });
    }
    void scan()
    {
        if (!m_active) return;
        for (auto it = m_virtual.begin(); it != m_virtual.end();) it = it->second.first.expired() ? m_virtual.erase(it) : std::next(it);
        for (const auto &in : pxs::midi::openVirtualInputs())
            if (!m_virtual.count(in->name())) m_virtual.emplace(in->name(), std::make_pair(in, listen(*in)));
        const QStringList names = pxs::midi::inputNames();
        for (auto it = m_hardware.begin(); it != m_hardware.end();) {
            if (names.contains(it->first)) { ++it; continue; }
            it->second.first->stop(it->second.second);
            it = m_hardware.erase(it);
        }
        if (names == m_tried) return; // a port that did not open is only tried again when the ports change
        m_tried = names;
        for (const QString &name : names)
            if (!m_hardware.count(name))
                if (auto in = pxs::midi::openInput(name, nullptr)) m_hardware.emplace(name, std::make_pair(in, listen(*in)));
    }
    bool m_active = true;
    QTimer m_scan;
    QStringList m_tried;
    std::map<QString, std::pair<std::shared_ptr<pxs::midi::SharedInput>, int>> m_hardware;
    std::map<QString, std::pair<std::weak_ptr<pxs::midi::SharedInput>, int>> m_virtual;
};
