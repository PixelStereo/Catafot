#include "Pages.h"

#include "Connections.h"
#include "OscQueryView.h"

#include <Fields.h>
#include <pxs/Midi.h>

#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>
#include <QVBoxLayout>
#include <vector>

namespace devman {

namespace {

// Where a device goes, in one line: its first output (else its first input), and how many more of the same direction
QString where(const dev::Devices &devices, const Device &d, bool &absent)
{
    const Patch *first = nullptr;
    for (const Patch &p : d.patches)
        if (!first || (first->direction == Direction::In && p.direction == Direction::Out)) first = &p;
    const Endpoint *e = first ? devices.endpoint(first->endpoint) : nullptr;
    if (!e) return QObject::tr("Not connected");
    QStringList others;
    for (const Patch &p : d.patches)
        if (p.direction == first->direction && p.endpoint != first->endpoint && !others.contains(QString::number(p.endpoint)))
            others << QString::number(p.endpoint);
    absent = ports::missing(devices, *e);
    const QString named = ports::describe(devices, *e);
    return others.isEmpty() ? named : QStringLiteral("%1  +%2").arg(named).arg(others.size());
}

// A new device of a kind, connected to `to` in the given directions: one step
quint64 make(Context &context, Kind kind, const Endpoint &to, const std::vector<Direction> &directions)
{
    quint64 id = 0;
    context.history.edit(QObject::tr("New Device"), [&] {
        auto device = pxs::core::device::defaultDevice(kind);
        if (!device) return;
        id = context.devices.add(*device);
        for (const Direction direction : directions)
            if (id) ports::connect(context.devices, id, to, direction);
    });
    return id;
}

void remove(Context &context, quint64 id)
{
    context.history.edit(QObject::tr("Remove Device"), [&] { ports::removeDevice(context.devices, id); });
}

QVBoxLayout *column(QWidget *page)
{
    auto *v = new QVBoxLayout(page);
    v->setSpacing(14);
    return v;
}

} // namespace

// ---- OSC

OscPage::OscPage(Context &context)
    : ListPage(context, Kind::Osc, tr("No OSC device yet.\nPress + to make one: it sends to this machine, change the address to reach another."))
{
}

std::vector<ListPage::Row> OscPage::list() const
{
    return deviceRows(Kind::Osc, [this](const Device &d, bool &absent) { return where(m_context.devices, d, absent); });
}

quint64 OscPage::create()
{
    const int port = ports::freeOscPort(m_context.devices, Direction::Out); // its own: two new devices never share one by accident
    return make(m_context, Kind::Osc, ports::osc(QStringLiteral("127.0.0.1"), port), {Direction::Out});
}

void OscPage::destroy(quint64 id) { remove(m_context, id); }

QWidget *OscPage::inspect(quint64 id)
{
    auto *page = new QWidget;
    auto *v = column(page);
    auto *form = new QFormLayout;
    nameField(form, [this, id] { return m_context.devices.nameOf(id); }, [this, id](const QString &name) { renameDevice(id, name); });
    v->addLayout(form);
    v->addWidget(new Connections(m_context, id, Direction::Out));
    v->addWidget(new Connections(m_context, id, Direction::In));

    auto *test = new QFormLayout;
    auto *path = new QLineEdit(QStringLiteral("/test"));
    path->setObjectName(QStringLiteral("testPath"));
    auto *value = new NumberBox;
    value->setRange(-1e9, 1e9);
    auto *send = new QPushButton(tr("Send"));
    send->setObjectName(QStringLiteral("testSend"));
    auto *row = new QHBoxLayout;
    row->addWidget(path, 1);
    row->addWidget(value);
    row->addWidget(send);
    auto *result = new QLabel;
    result->setObjectName(QStringLiteral("testResult"));
    result->setWordWrap(true);
    test->addRow(tr("Message"), row);
    test->addRow(QString(), result);
    v->addLayout(test);
    v->addStretch(1);
    const auto go = [this, id, path, value, result] {
        if (!path->text().startsWith(QLatin1Char('/'))) return result->setText(tr("An OSC address starts with /"));
        const auto r = m_context.router.sendOsc(id, path->text(), value->value());
        result->setText(r.problem.isEmpty() ? tr("Sent to %n port(s)", nullptr, r.sent) : r.problem);
    };
    connect(send, &QPushButton::clicked, page, go);
    connect(path, &QLineEdit::returnPressed, page, go);
    return page;
}

// ---- MIDI

MidiPage::MidiPage(Context &context)
    : ListPage(context, Kind::Midi, tr("No MIDI device yet.\nPress + to make one on a port of this machine, or on the virtual port of %1.").arg(context.appName))
{
}

std::vector<ListPage::Row> MidiPage::list() const
{
    return deviceRows(Kind::Midi, [this](const Device &d, bool &absent) { return where(m_context.devices, d, absent); });
}

quint64 MidiPage::create()
{
    const QString port = ports::freeMidiPort(m_context.devices, Direction::Out);
    // A machine with no port: the application's own, which other programs see
    const Endpoint to = port.isEmpty() ? ports::virtualMidi(m_context.appName + QStringLiteral(" Midi")) : ports::midi(port);
    std::vector<Direction> directions{Direction::Out};
    if (port.isEmpty() || pxs::midi::inputNames().contains(port)) directions.push_back(Direction::In);
    return make(m_context, Kind::Midi, to, directions);
}

void MidiPage::destroy(quint64 id) { remove(m_context, id); }

QWidget *MidiPage::inspect(quint64 id)
{
    auto *page = new QWidget;
    auto *v = column(page);
    auto *form = new QFormLayout;
    nameField(form, [this, id] { return m_context.devices.nameOf(id); }, [this, id](const QString &name) { renameDevice(id, name); });
    v->addLayout(form);
    v->addWidget(new Connections(m_context, id, Direction::Out));
    v->addWidget(new Connections(m_context, id, Direction::In));

    // A control change to send, to try the outputs
    auto *test = new QFormLayout;
    auto *channel = new QSpinBox, *number = new QSpinBox, *level = new QSpinBox;
    channel->setRange(1, 16);
    number->setRange(0, 127);
    level->setRange(0, 127);
    channel->setPrefix(tr("ch "));
    number->setPrefix(tr("CC "));
    auto *send = new QPushButton(tr("Send"));
    send->setObjectName(QStringLiteral("testSend"));
    auto *row = new QHBoxLayout;
    row->addWidget(channel);
    row->addWidget(number);
    row->addWidget(level);
    row->addWidget(send);
    row->addStretch(1);
    auto *result = new QLabel(pxs::midi::available() ? QString() : tr("This build has no MIDI backend."));
    result->setObjectName(QStringLiteral("testResult"));
    result->setWordWrap(true);
    test->addRow(tr("Message"), row);
    test->addRow(QString(), result);
    v->addLayout(test);
    v->addStretch(1);
    connect(send, &QPushButton::clicked, page, [this, id, channel, number, level, result] {
        const auto message = pxs::midi::controlChange(channel->value(), number->value(), level->value() / 127.0);
        const auto r = m_context.router.sendMidi(id, {message});
        result->setText(r.problem.isEmpty() ? tr("Sent to %n port(s)", nullptr, r.sent) : r.problem);
    });
    return page;
}

// ---- OSCQuery: a device is a server, one to one

OscQueryPage::OscQueryPage(Context &context)
    : ListPage(context, Kind::OscQuery, tr("No OSCQuery server found.\nThe ones of the network appear here as they announce themselves; + adds one by host:port."))
{
    // Muted: the view and its connection to the server go
    connect(&context.router, &Router::muteChanged, this, [this] { refresh(); });
}

const Endpoint *OscQueryPage::server(quint64 id) const
{
    const Device *d = m_context.devices.find(id);
    return d && !d->patches.empty() ? m_context.devices.endpoint(d->patches.front().endpoint) : nullptr;
}

std::vector<ListPage::Row> OscQueryPage::list() const
{
    return deviceRows(Kind::OscQuery, [this](const Device &d, bool &absent) { return where(m_context.devices, d, absent); });
}

quint64 OscQueryPage::addServer(const QString &hostPort)
{
    const int colon = hostPort.lastIndexOf(QLatin1Char(':'));
    bool number = false;
    const int port = colon > 0 ? hostPort.mid(colon + 1).toInt(&number) : 0;
    const QString host = hostPort.left(colon).trimmed();
    if (!number || host.isEmpty() || port < 1 || port > 65535) return 0;
    quint64 id = 0;
    m_context.history.edit(tr("New OSCQuery Server"), [&] { id = m_context.devices.addOscQuery(host, quint16(port)); });
    return id;
}

quint64 OscQueryPage::create()
{
    bool ok = false;
    const QString typed = QInputDialog::getText(this, tr("OSCQuery server"), tr("host:port"), QLineEdit::Normal, QString(), &ok);
    return ok ? addServer(typed) : 0;
}

bool OscQueryPage::removable(quint64 id) const
{
    const Device *d = m_context.devices.find(id);
    return d && d->manual;
}

void OscQueryPage::destroy(quint64 id) { remove(m_context, id); }

QString OscQueryPage::signature(quint64 id) const
{
    const Endpoint *e = server(id);
    return (e ? ports::label(*e) : QString()) + (m_context.router.muted(Kind::OscQuery) ? QStringLiteral(" muted") : QString());
}

QWidget *OscQueryPage::inspect(quint64 id)
{
    if (m_context.router.muted(Kind::OscQuery)) return nullptr;
    auto *page = new QWidget;
    auto *v = column(page);
    auto *form = new QFormLayout;
    nameField(form, [this, id] { return m_context.devices.nameOf(id); }, [this, id](const QString &name) { renameDevice(id, name); });
    const Endpoint *e = server(id);
    if (e) {
        auto *address = new QLineEdit(ports::label(*e));
        address->setObjectName(QStringLiteral("serverAddress"));
        address->setEnabled(e->manual); // a server found on the network says where it is
        const quint64 eid = e->id;
        connect(address, &QLineEdit::editingFinished, page, [this, address, eid] {
            const Endpoint *now = m_context.devices.endpoint(eid);
            if (!now || address->text() == ports::label(*now)) return;
            const int colon = address->text().lastIndexOf(QLatin1Char(':'));
            bool number = false;
            const int port = colon > 0 ? address->text().mid(colon + 1).toInt(&number) : 0;
            if (!number || port < 1 || port > 65535) return address->setText(ports::label(*now));
            Endpoint moved = *now;
            moved.host = ss(address->text().left(colon).trimmed());
            moved.port = quint16(port);
            moved.name = ss(QStringLiteral("%1:%2").arg(qs(moved.host)).arg(port));
            m_context.history.edit(tr("Reconnect"), [&] { m_context.devices.setEndpoint(moved); });
        });
        form->addRow(tr("Address"), address);
    }
    stateRow(form, id);
    v->addLayout(form);
    if (e) v->addWidget(new OscQueryView(m_context, qs(e->host), e->port), 1);
    return page;
}

} // namespace devman
