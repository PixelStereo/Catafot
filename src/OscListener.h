// The OSC that arrives: one UDP port listened to, every message (a bundle is flattened) a line of the Log, with where it came from and its
// arguments typed as they are written to send them (i:1 f:0.5 s:"a" T F N). A packet that is not OSC is a line too: it is a thing to know.
#pragma once
#include "Common.h"

#include <OscCodec.h>

#include <QHostAddress>
#include <QNetworkDatagram>
#include <QUdpSocket>
#include <vector>

class OscListener : public QObject
{
public:
    std::function<void()> changed; // listening or not, the port, the count

    OscListener()
    {
        connect(&m_socket, &QUdpSocket::readyRead, this, [this] { read(); });
    }
    // Listens on a port of every interface (0: any free one, see port()). False, with the reason, when it cannot (another program has it)
    bool listen(quint16 port, QString *error = nullptr)
    {
        m_socket.close();
        m_wanted = port;
        m_received = 0;
        if (!m_active) { notify(); return true; } // muted: it will listen when it is not
        const bool ok = m_socket.bind(QHostAddress::AnyIPv4, port, QUdpSocket::DontShareAddress);
        m_error = ok ? QString() : m_socket.errorString();
        if (error) *error = m_error;
        notify();
        return ok;
    }
    void stop() { m_socket.close(); m_wanted = 0; m_enabled = false; m_error.clear(); notify(); }
    // Muted (false): the port is let go, and taken again when it is not
    void setActive(bool active)
    {
        if (m_active == active) return;
        m_active = active;
        if (!active) { m_socket.close(); notify(); }
        else if (m_enabled) listen(m_wanted);
    }
    void enable(quint16 port) { m_enabled = true; listen(port); }
    bool enabled() const { return m_enabled; }
    bool listening() const { return m_socket.state() == QAbstractSocket::BoundState; }
    quint16 port() const { return listening() ? m_socket.localPort() : m_wanted; }
    quint64 received() const { return m_received; }
    QString error() const { return m_error; }

    static QString text(const osc::Message &m)
    {
        QStringList args;
        for (int i = 0; i < m.args.size(); ++i) {
            const QChar tag = i < m.types.size() ? m.types[i] : QLatin1Char('?');
            const QVariant &v = m.args[i];
            QString shown;
            switch (tag.unicode()) {
            case 's': case 'S': shown = QStringLiteral("\"%1\"").arg(v.toString()); break;
            case 'b': shown = QStringLiteral("blob(%1)").arg(v.toByteArray().size()); break;
            case 'T': shown = QStringLiteral("T"); break;
            case 'F': shown = QStringLiteral("F"); break;
            case 'N': shown = QStringLiteral("N"); break;
            case 'I': shown = QStringLiteral("I"); break;
            default: shown = v.toString();
            }
            args << (tag == QLatin1Char('T') || tag == QLatin1Char('F') || tag == QLatin1Char('N') || tag == QLatin1Char('I') ? shown : QStringLiteral("%1:%2").arg(tag, shown));
        }
        return args.isEmpty() ? m.address : QStringLiteral("%1 = %2").arg(m.address, args.join(QLatin1Char(' ')));
    }

private:
    void read()
    {
        while (m_socket.hasPendingDatagrams()) {
            const QNetworkDatagram d = m_socket.receiveDatagram();
            const QString from = QStringLiteral("%1:%2").arg(QHostAddress(d.senderAddress().toIPv4Address()).toString()).arg(d.senderPort());
            std::vector<osc::Message> messages;
            if (!osc::decode(d.data(), messages)) {
                ++m_received;
                logEvent(EventLog::OscIn, [&] { return QStringLiteral("%1 (not OSC: %2 bytes)").arg(from).arg(d.data().size()); });
                continue;
            }
            for (const auto &m : messages) {
                ++m_received;
                logEvent(EventLog::OscIn, [&] { return from + QLatin1Char(' ') + text(m); });
            }
        }
        if (changed) changed();
    }
    void notify() { if (changed) changed(); }
    QUdpSocket m_socket;
    quint16 m_wanted = 0;
    quint64 m_received = 0;
    bool m_active = true, m_enabled = false;
    QString m_error;
};
