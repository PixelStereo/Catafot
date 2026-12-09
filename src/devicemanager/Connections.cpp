#include "Connections.h"
#include "Absent.h"

#include <pxs/Midi.h>
#include <pxs/Theme.h>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <set>
#include <memory>
#include <string>

namespace devman {

Connections::Connections(Context &context, quint64 device, Direction direction, QWidget *parent)
    : QWidget(parent), m_context(context), m_device(device), m_direction(direction)
{
    setObjectName(direction == Direction::Out ? QStringLiteral("outputs") : QStringLiteral("inputs"));
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    auto *head = new QHBoxLayout;
    auto *title = new QLabel(direction == Direction::Out ? tr("Sends to") : tr("Receives from"));
    QFont f = title->font();
    f.setBold(true);
    title->setFont(f);
    m_add = new QPushButton(tr("+ Add"));
    m_add->setObjectName(QStringLiteral("addConnection"));
    m_add->setToolTip(direction == Direction::Out ? tr("Send to one more port") : tr("Receive from one more port"));
    head->addWidget(title);
    head->addStretch(1);
    head->addWidget(m_add);
    v->addLayout(head);
    m_lines = new QVBoxLayout;
    v->addLayout(m_lines);
    connect(m_add, &QPushButton::clicked, this, [this] { add(); });
    connect(&m_context.devices, &dev::Devices::changed, this, [this] { later(); });
    build();
}

std::vector<Patch> Connections::patches() const
{
    std::vector<Patch> out;
    if (const Device *d = m_context.devices.find(m_device))
        for (const Patch &p : d->patches)
            if (p.direction == m_direction) out.push_back(p);
    return out;
}

std::vector<const Device *> Connections::leftBehind(quint64 endpoint) const
{
    std::vector<const Device *> out;
    for (const Device *d : ports::users(m_context.devices, endpoint))
        if (d->id != m_device && std::any_of(d->patches.begin(), d->patches.end(),
                                             [&](const Patch &p) { return p.endpoint == endpoint && p.direction == m_direction; }))
            out.push_back(d);
    return out;
}

// The MIDI ports to choose from: the machine's, the application's own virtual ones, and one of this device's name
std::vector<Endpoint> Connections::midiChoices() const
{
    std::vector<Endpoint> choices;
    std::set<std::string> keys;
    const auto offer = [&](const Endpoint &e) {
        if (keys.insert(e.key()).second) choices.push_back(e);
    };
    const QStringList names = m_direction == Direction::In ? pxs::midi::inputNames() : pxs::midi::outputNames();
    for (const QString &name : names) offer(ports::midi(name));
    for (const Endpoint *e : m_context.devices.endpoints())
        if (e->kind == Kind::Midi && e->isVirtual()) offer(*e);
    offer(ports::virtualMidi(m_context.appName + QStringLiteral(" Midi")));
    if (const Device *d = m_context.devices.find(m_device); d && qs(d->name) != m_context.appName) offer(ports::virtualMidi(qs(d->name)));
    return choices;
}

bool Connections::add()
{
    const Device *d = m_context.devices.find(m_device);
    if (!d) return false;
    Endpoint to;
    if (d->kind == Kind::Osc) {
        const int port = ports::freeOscPort(m_context.devices, m_direction);
        to = m_direction == Direction::In ? ports::oscListen(port) : ports::osc(QStringLiteral("127.0.0.1"), port);
    } else {
        // The first port offered that this device is not on yet
        bool found = false;
        for (const Endpoint &choice : midiChoices()) {
            const quint64 eid = ports::find(m_context.devices, choice);
            const auto here = patches();
            if (eid && std::any_of(here.begin(), here.end(), [eid](const Patch &p) { return p.endpoint == eid; })) continue;
            to = choice;
            found = true;
            break;
        }
        if (!found) return false;
    }
    bool ok = false;
    m_context.history.edit(tr("Connect"), [&] { ok = ports::connect(m_context.devices, m_device, to, m_direction); });
    m_problem = ok ? QString() : tr("This port cannot be used here.");
    later();
    return ok;
}

bool Connections::reconnect(const Patch &from, const Endpoint &to)
{
    bool ok = false;
    m_context.history.edit(tr("Reconnect"), [&] { ok = ports::relink(m_context.devices, m_device, from, to); });
    m_problem = ok ? QString() : tr("%1 cannot be used here.").arg(ports::label(to));
    m_from = m_to = 0;
    const quint64 now = ports::find(m_context.devices, to);
    if (ok && now != from.endpoint && m_context.devices.endpoint(from.endpoint) && !leftBehind(from.endpoint).empty()) {
        m_from = from.endpoint;
        m_to = now;
    }
    later();
    return ok;
}

bool Connections::remove(const Patch &patch)
{
    bool ok = false;
    m_context.history.edit(tr("Disconnect"), [&] { ok = ports::disconnect(m_context.devices, m_device, patch); });
    m_from = m_to = 0;
    m_problem.clear();
    later();
    return ok;
}

void Connections::moveOthers()
{
    if (!m_from) return;
    const quint64 from = m_from, to = m_to;
    m_from = m_to = 0;
    m_context.history.edit(tr("Reconnect All"), [&] { ports::moveAll(m_context.devices, from, to, m_direction, m_device); });
    later();
}

void Connections::later()
{
    QTimer::singleShot(0, this, [this] { refresh(); });
}

// A line's widget is in the middle of its signal when it asks: it is deleted when the lines are made again, so what it asks for waits
void Connections::defer(std::function<void()> action)
{
    QTimer::singleShot(0, this, std::move(action));
}

QString Connections::structure() const
{
    QStringList parts;
    const Device *d = m_context.devices.find(m_device);
    if (!d) return {};
    for (const Patch &p : patches()) {
        const Endpoint *e = m_context.devices.endpoint(p.endpoint);
        parts << QStringLiteral("%1/%2/%3").arg(p.endpoint).arg(e ? qs(e->key()) : QString()).arg(p.channel);
        for (const Device *user : ports::users(m_context.devices, p.endpoint)) parts << qs(user->name);
    }
    m_canAdd = true; // an OSC port is always new
    if (d->kind == Kind::Midi) {
        m_canAdd = false;
        const auto here = patches();
        for (const Endpoint &choice : midiChoices()) {
            parts << qs(choice.key());
            const quint64 eid = ports::find(m_context.devices, choice);
            if (!eid || std::none_of(here.begin(), here.end(), [eid](const Patch &p) { return p.endpoint == eid; })) m_canAdd = true;
        }
    } else
        for (const Endpoint *e : m_context.devices.endpoints())
            if (e->kind == Kind::Osc) parts << ports::label(*e);
    // The offer holds while both ports are there and someone is left behind
    const bool offer = m_from && m_context.devices.endpoint(m_from) && m_context.devices.endpoint(m_to)
        && !leftBehind(m_from).empty();
    parts << (offer ? QStringLiteral("offer %1 %2").arg(m_from).arg(leftBehind(m_from).size()) : QString()) << m_problem;
    return parts.join(QLatin1Char('\n'));
}

void Connections::refresh()
{
    if (!m_context.devices.find(m_device)) return;
    if (m_building) { // opening a port can let the application's events run: a second set of lines, made inside the first, would be shown beside it
        m_again = true;
        return;
    }
    const QString now = structure();
    updateAdd();
    if (now != m_structure) build();
    else updateStates();
}

void Connections::updateAdd()
{
    m_add->setEnabled(m_canAdd);
    m_add->setToolTip(!m_canAdd ? tr("Every port is already used")
                      : m_direction == Direction::Out ? tr("Send to one more port") : tr("Receive from one more port"));
}

void Connections::build()
{
    struct Building {
        Connections &c;
        explicit Building(Connections &connections) : c(connections) { c.m_building = true; }
        ~Building()
        {
            c.m_building = false;
            if (c.m_again) {
                c.m_again = false;
                c.later();
            }
        }
    } building(*this);
    if (m_body) {
        // The one whose signal asked for this may be among them: silenced, hidden, and deleted later
        for (QObject *o : m_body->findChildren<QObject *>()) o->blockSignals(true);
        m_body->hide();
        m_body->deleteLater();
    }
    m_states.clear();
    m_body = new QWidget;
    auto *v = new QVBoxLayout(m_body);
    v->setContentsMargins(0, 0, 0, 0);
    m_lines->addWidget(m_body);
    if (!m_context.devices.find(m_device)) return;
    const auto list = patches();
    const std::vector<Endpoint> choices = midiChoices(); // once: asking the machine for its ports is slow
    for (const Patch &p : list) buildLine(p, choices);
    if (list.empty()) {
        auto *none = new QLabel(m_direction == Direction::Out ? tr("Nothing: what this device sends goes nowhere.") : tr("Nothing."));
        none->setEnabled(false);
        m_body->layout()->addWidget(none);
    }
    if (m_from && m_context.devices.endpoint(m_from) && m_context.devices.endpoint(m_to)) {
        const auto left = leftBehind(m_from);
        if (!left.empty()) {
            auto *bar = new QWidget;
            auto *h = new QHBoxLayout(bar);
            h->setContentsMargins(0, 0, 0, 0);
            QStringList names;
            for (const Device *d : left) names << qs(d->name);
            auto *text = new QLabel(tr("%1 still on %2.").arg(names.join(QStringLiteral(", ")), ports::label(*m_context.devices.endpoint(m_from))));
            text->setWordWrap(true);
            auto *move = new QPushButton(left.size() == 1 ? tr("Move it too") : tr("Move them too"));
            move->setObjectName(QStringLiteral("moveOthers"));
            auto *keep = new QPushButton(tr("Leave"));
            h->addWidget(text, 1);
            h->addWidget(move);
            h->addWidget(keep);
            v->addWidget(bar);
            connect(move, &QPushButton::clicked, this, [this] { defer([this] { moveOthers(); }); });
            connect(keep, &QPushButton::clicked, this, [this] { m_from = m_to = 0; later(); });
        }
    }
    if (!m_problem.isEmpty()) v->addWidget(new QLabel(m_problem));
    m_structure = structure();
    updateAdd();
    updateStates();
}

void Connections::buildLine(const Patch &patch, const std::vector<Endpoint> &offered)
{
    const Endpoint *e = m_context.devices.endpoint(patch.endpoint);
    auto *line = new QWidget;
    line->setObjectName(QStringLiteral("connection"));
    auto *v = new QVBoxLayout(line);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(2);
    auto *h = new QHBoxLayout;
    auto *dot = new QLabel(QStringLiteral("●"));
    h->addWidget(dot);

    if (e && e->kind == Kind::Osc && m_direction == Direction::Out) {
        // One field, "host:port": a host alone keeps the port, a port alone keeps the host
        auto *address = new QLineEdit(ports::label(*e));
        address->setObjectName(QStringLiteral("oscAddress"));
        address->setPlaceholderText(tr("host:port"));
        h->addWidget(address, 1);
        const QString host = qs(e->host);
        const int port = e->port;
        const QString shown = address->text();
        connect(address, &QLineEdit::editingFinished, this, [this, address, patch, host, port, shown] {
            const QString typed = address->text().trimmed();
            if (typed == shown) return;
            QString newHost = host;
            int newPort = port;
            const int colon = typed.lastIndexOf(QLatin1Char(':'));
            bool number = false;
            if (colon >= 0) {
                newHost = typed.left(colon);
                newPort = typed.mid(colon + 1).toInt(&number);
            } else if (const int alone = typed.toInt(&number); number) {
                newPort = alone;
            } else {
                newHost = typed;
                number = true;
            }
            if (!number || newHost.isEmpty() || newPort < 1 || newPort > 65535) return address->setText(shown);
            defer([this, patch, newHost, newPort] { reconnect(patch, ports::osc(newHost, newPort)); });
        });
        // The addresses the other devices use, to pick one of them
        std::vector<Endpoint> others;
        for (const Endpoint *other : m_context.devices.endpoints())
            if (other->kind == Kind::Osc && other->id != e->id && other->host != "0.0.0.0") others.push_back(*other);
        if (!others.empty()) {
            auto *known = new QToolButton;
            known->setText(QStringLiteral("▾"));
            known->setToolTip(tr("An address another device uses"));
            known->setPopupMode(QToolButton::InstantPopup);
            known->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }")); // the ▾ says it
            auto *menu = new QMenu(known);
            for (const Endpoint &other : others)
                menu->addAction(ports::label(other), this, [this, patch, other] { defer([this, patch, other] { reconnect(patch, other); }); });
            known->setMenu(menu);
            h->addWidget(known);
        }
    } else if (e && e->kind == Kind::Osc) {
        auto *port = new QSpinBox;
        port->setObjectName(QStringLiteral("oscListenPort"));
        port->setRange(1, 65535);
        port->setValue(e->port);
        port->setPrefix(tr("UDP port "));
        const int was = e->port;
        h->addWidget(port, 1);
        connect(port, &QSpinBox::editingFinished, this, [this, port, patch, was] {
            if (port->value() != was) defer([this, patch, to = port->value()] { reconnect(patch, ports::oscListen(to)); });
        });
    } else {
        auto *combo = new QComboBox;
        combo->setObjectName(QStringLiteral("midiPort"));
        const auto choices = std::make_shared<std::vector<Endpoint>>(offered);
        int current = -1;
        for (size_t i = 0; i < choices->size(); ++i) {
            combo->addItem(ports::label((*choices)[i]));
            if (e && (*choices)[i].key() == e->key()) current = int(i);
        }
        if (e && current < 0) { // the port it is on is not on this machine now: shown so, and another can be chosen
            current = combo->count();
            combo->addItem(e->midiPort.empty() ? ports::label(*e) : tr("%1 (not here)").arg(ports::label(*e)));
            if (!e->midiPort.empty()) absent::mark(combo, current);
        }
        combo->setCurrentIndex(current);
        absent::follow(combo);
        h->addWidget(combo, 1);
        connect(combo, &QComboBox::activated, this, [this, patch, choices](int index) {
            if (index >= 0 && size_t(index) < choices->size()) defer([this, patch, to = (*choices)[size_t(index)]] { reconnect(patch, to); });
        });
    }

    auto *retry = new QPushButton(tr("Retry"));
    h->addWidget(retry);
    const quint64 eid = patch.endpoint;
    connect(retry, &QPushButton::clicked, this, [this, eid] { defer([this, eid] { m_context.devices.refreshEndpoint(eid); }); });
    auto *remove = new QToolButton;
    remove->setObjectName(QStringLiteral("removeConnection"));
    remove->setText(QStringLiteral("×"));
    remove->setToolTip(tr("Disconnect"));
    connect(remove, &QToolButton::clicked, this, [this, patch] { defer([this, patch] { this->remove(patch); }); });
    h->addWidget(remove);
    v->addLayout(h);

    auto *state = new QLabel;
    state->setObjectName(QStringLiteral("connectionState"));
    state->setEnabled(false);
    state->setWordWrap(true);
    state->setContentsMargins(20, 0, 0, 0);
    v->addWidget(state);
    m_body->layout()->addWidget(line);
    m_states.push_back({eid, dot, state, retry});
}

void Connections::updateStates()
{
    for (const Line &line : m_states) {
        Patch p;
        p.endpoint = line.endpoint;
        p.direction = m_direction;
        const bool online = m_context.devices.patchOnline(p);
        QPalette palette = line.dot->palette();
        palette.setColor(QPalette::WindowText, online ? pxs::current().ok : palette.color(QPalette::Mid));
        line.dot->setPalette(palette);
        QString text = m_context.devices.endpointStatus(line.endpoint);
        if (!online && m_direction == Direction::In) text = tr("Not listening: the port is not there, or another program has it");
        QStringList others;
        for (const Device *d : ports::users(m_context.devices, line.endpoint))
            if (d->id != m_device) others << qs(d->name);
        if (!others.isEmpty()) text = tr("%1 · shared with %2").arg(text, others.join(QStringLiteral(", ")));
        line.state->setText(text);
        line.retry->setVisible(!online);
    }
}

} // namespace devman
