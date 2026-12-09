#include "DmxPage.h"

#include "SideFrame.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QNetworkInterface>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <set>
#include <algorithm>

namespace devman {

namespace {

// "DMX 1", "DMX 2"…: what the panel names a new output ("Art-Net 1", "sACN 2") says a protocol that the output can change
bool numbered(QList<pxs::dmx::Output> &list)
{
    static const QRegularExpression generic(QStringLiteral("^(Art-Net|sACN) (\\d+)$"));
    bool renamed = false;
    for (auto &o : list)
        if (const auto m = generic.match(o.name); m.hasMatch()) {
            o.name = QStringLiteral("DMX %1").arg(m.captured(2));
            renamed = true;
        }
    return renamed;
}

} // namespace

DmxPage::DmxPage(Context &context, pxs::dmx::Sender &sender) : m_context(context), m_sender(sender)
{
    // As every page of the manager: the outputs in the column on the left, the selected one and what the network says on the right
    auto *page = new QSplitter(Qt::Vertical);
    m_panel = new DmxOutputs(this);
    m_panel->setDefaultSourceName(context.appName);
    m_panel->setStateSource([this](quint64 id) { return m_sender.state(id); });
    m_in = new DmxInputs(this);
    m_inputList = m_in->inputs();
    // The inputs over the outputs in the column; the settings of the one selected, an input or an output, on the right
    auto *column = sideFrame(this, page);
    column->addWidget(m_in->side());
    column->addWidget(m_panel->side(), 1);
    m_forms = new QStackedWidget;
    for (QWidget *form : {m_panel->form(), m_in->form()}) {
        auto *scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setWidget(form);
        m_forms->addWidget(scroll);
    }
    auto *bottom = new QWidget;
    auto *v = new QVBoxLayout(bottom);
    v->setContentsMargins(0, 0, 0, 0);
    // What is looked at: the universe, as the network numbers it (Art-Net from 0, sACN from 1) of the protocol of what is selected
    auto *bar = new QHBoxLayout;
    m_universe = new QSpinBox;
    m_universe->setPrefix(tr("Universe "));
    m_universe->setRange(0, 32767);
    m_activeOnly = new QCheckBox(tr("Active channels only"));
    auto *releaseAll = new QPushButton(tr("Release overrides"));
    releaseAll->setToolTip(tr("Every channel set here by hand follows the network again"));
    for (QWidget *w : std::initializer_list<QWidget *>{m_universe, m_activeOnly, releaseAll}) bar->addWidget(w);
    bar->addStretch(1);
    m_signal = new QLabel;
    bar->addWidget(m_signal);
    m_grid = new pxs::dmx::ChannelGrid;
    m_grid->setEditable(true);
    m_sources = new QListWidget;
    m_sources->setMaximumHeight(90);
    m_sources->setToolTip(tr("The universes heard: click one to look at it"));
    m_diag = new QLabel;
    m_diag->setWordWrap(true);
    v->addLayout(bar);
    v->addWidget(m_sources);
    v->addWidget(m_grid, 1);
    v->addWidget(m_diag);
    page->addWidget(m_forms);
    page->addWidget(bottom);
    page->setSizes({300, 400});

    m_context.devices.setDmxSender(&m_sender);
    m_context.devices.setDmxStateSource([this](quint64 id) { return m_sender.state(id); });
    for (auto &m : m_monitor) {
        m.setOwnSource([this](const pxs::dmx::Frame &f, const QHostAddress &a, quint16 p) { return m_sender.ownsFrame(f, a, p); });
        m.setOwnLabel(tr("%1 output").arg(context.appName));
        connect(&m, &pxs::dmx::Monitor::logged, this, [this](const QString &line) { if (heard) heard(line); });
    }

    auto *looking = new QTimer(this);
    connect(looking, &QTimer::timeout, this, [this] { checkInterfaces(); });
    looking->start(3000);
    connect(m_universe, &QSpinBox::valueChanged, this, [this] { m_autoSelect = false; show_(); });
    connect(m_activeOnly, &QCheckBox::toggled, m_grid, &pxs::dmx::ChannelGrid::setActiveOnly);
    connect(m_sources, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        const int protocol = item->data(Qt::UserRole).toInt(), net = item->data(Qt::UserRole + 1).toInt();
        m_autoSelect = false;
        m_in->select(protocol);
        setProtocol(protocol);
        { const QSignalBlocker block(m_universe); m_universe->setValue(net); }
        show_();
    });
    // One thing is selected at a time, in the inputs or in the outputs: its settings are shown
    connect(m_in, &DmxInputs::selectionChanged, this, [this](int row) {
        if (row < 0) return;
        m_autoSelect = false;
        m_panel->clearSelection();
        m_forms->setCurrentIndex(1);
        show_();
    });
    connect(m_panel, &DmxOutputs::selectionChanged, this, [this](int row) {
        if (row < 0) return;
        m_autoSelect = false;
        m_in->clearSelection();
        m_forms->setCurrentIndex(0);
        show_();
    });
    connect(m_in, &DmxInputs::inputsChanged, this, [this](const QList<DmxInput> &list, const QString &what) {
        const QList<DmxInput> before = m_inputList;
        m_inputList = list;
        m_context.history.step(what, [this, before] { setInputs(before); }, [this, after = list] { setInputs(after); });
        for (int i = 0; i < 2; ++i)
            if (before[i].enabled != list[i].enabled || before[i].interfaceAddress != list[i].interfaceAddress) startInput(i);
            else if (before[i].universes != list[i].universes) joinGroups();
        show_();
    });
    connect(releaseAll, &QPushButton::clicked, this, [this] {
        m_hand.clear();
        m_grid->closeEditor();
        submit();
        show_();
    });
    connect(m_panel, &DmxOutputs::outputsChanged, this, [this](const QList<pxs::dmx::Output> &list) {
        if (m_setting) return;
        const QList<pxs::dmx::Output> before = m_outputs;
        m_outputs = list;
        const bool renamed = numbered(m_outputs);
        if (before != m_outputs)
            m_context.history.step(tr("Edit DMX Outputs"), [this, before] { setOutputs(before); }, [this, after = m_outputs] { setOutputs(after); });
        m_context.devices.setDmxOutputs({m_outputs.begin(), m_outputs.end()});
        submit();
        if (renamed) QTimer::singleShot(0, this, [this] { m_panel->setOutputs(m_outputs); });
    });
    connect(m_grid, &pxs::dmx::ChannelGrid::outputChosen, this, [this](const QVector<int> &channels, int value) {
        Layer &layer = m_hand[universe()];
        for (const int c : channels) {
            layer.levels[c - 1] = char(value);
            layer.held.setBit(c - 1);
        }
        submit();
        show_();
    });
    connect(m_grid, &pxs::dmx::ChannelGrid::releaseRequested, this, [this](const QVector<int> &channels) {
        Layer &layer = m_hand[universe()];
        for (const int c : channels) {
            layer.held.clearBit(c - 1);
            layer.levels[c - 1] = 0;
        }
        submit();
        show_();
    });
    // Muted: no output at all and the network is not heard
    connect(&m_context.router, &Router::muteChanged, this, [this, was = false]() mutable {
        const bool muted = m_context.router.muted(Kind::Dmx);
        if (muted == was) return;
        was = muted;
        startInput(0);
        startInput(1);
        submit();
    });
    auto *refresh = new QTimer(this);
    connect(refresh, &QTimer::timeout, this, [this] { for (auto &m : m_monitor) m.prune(); if (isVisible()) show_(); });
    refresh->start(100);
    startInput(0);
    startInput(1);
    m_in->select(0); // the first thing there is to look at
    m_autoSelect = true;
}

DmxPage::~DmxPage()
{
    m_context.devices.setDmxSender(nullptr);
    m_context.devices.setDmxStateSource({});
}

void DmxPage::setOutputs(const QList<pxs::dmx::Output> &outputs)
{
    m_setting = true;
    m_outputs = outputs;
    numbered(m_outputs);
    m_panel->setOutputs(m_outputs);
    m_context.devices.setDmxOutputs({m_outputs.begin(), m_outputs.end()});
    m_setting = false;
    submit();
}

void DmxPage::setInputs(const QList<DmxInput> &inputs)
{
    if (inputs.size() != 2) return;
    m_inputList = inputs;
    m_inputList[0].sacn = false;
    m_inputList[1].sacn = true;
    m_in->setInputs(m_inputList);
    startInput(0);
    startInput(1);
}

// The network card an input asks for: the one with that address, or without one the first that is not the machine itself
QNetworkInterface DmxPage::inputInterface(const QString &address, QString *error) const
{
    QNetworkInterface first, loopback;
    for (const auto &n : QNetworkInterface::allInterfaces()) {
        if (!n.flags().testFlag(QNetworkInterface::IsUp)) continue;
        for (const auto &e : n.addressEntries()) {
            if (e.ip().protocol() != QAbstractSocket::IPv4Protocol) continue;
            if (!address.isEmpty() && e.ip().toString() == address) return n;
            if (e.ip() == QHostAddress::LocalHost) { if (!loopback.isValid()) loopback = n; }
            else if (!first.isValid()) first = n;
        }
    }
    if (!address.isEmpty()) {
        if (error) *error = tr("%1 is not on this machine").arg(address);
        return {};
    }
    if (first.isValid()) return first;
    if (!loopback.isValid() && error) *error = tr("No network interface");
    return loopback;
}

void DmxPage::startInput(int row)
{
    auto &m = m_monitor[row];
    m.stop();
    m_listening[row] = -1;
    m_error[row].clear();
    const DmxInput &in = m_inputList[row];
    if (!in.enabled) return;
    if (m_context.router.muted(Kind::Dmx)) { m_error[row] = tr("Muted"); return; }
    QString error;
    const auto net = inputInterface(in.interfaceAddress, &error);
    if (!net.isValid() || !m.start(net, &error, row == 0, row == 1)) { m_error[row] = error.isEmpty() ? tr("No network interface") : error; return; }
    m_listening[row] = net.index();
    if (row == 1) joinGroups();
}

void DmxPage::joinGroups()
{
    if (m_listening[1] < 0) return;
    QString error;
    if (!m_monitor[1].listenToUniverses(m_inputList[1].universeSet(), &error)) m_error[1] = error;
    else m_error[1].clear();
}

// A cable plugged in is offered, one unplugged is let go
void DmxPage::checkInterfaces()
{
    for (int i = 0; i < 2; ++i) {
        if (!m_inputList[i].enabled || m_context.router.muted(Kind::Dmx)) continue;
        QString ignored;
        const auto net = inputInterface(m_inputList[i].interfaceAddress, &ignored);
        if ((net.isValid() ? net.index() : -1) != m_listening[i]) startInput(i);
    }
}

void DmxPage::setProtocol(int protocol)
{
    m_shownProtocol = protocol;
    const QSignalBlocker block(m_universe);
    m_universe->setRange(protocol ? 1 : 0, protocol ? 63999 : 32767);
}

// What is looked at follows what is selected: an input, or an output, each of a protocol
int DmxPage::viewProtocol()
{
    if (const int row = m_in->selected(); row >= 0) m_viewProtocol = row;
    else if (const int p = m_panel->selectedProtocol(); p >= 0) m_viewProtocol = p;
    if (m_viewProtocol != m_shownProtocol) setProtocol(m_viewProtocol);
    return m_viewProtocol;
}

DmxPage::Layer DmxPage::merged(int u) const
{
    Layer out;
    for (const auto *layers : {&m_hand, &m_played}) { // the played one over the one set by hand
        const auto it = layers->find(u);
        if (it == layers->end()) continue;
        for (int i = 0; i < 512; ++i)
            if (it->second.held.testBit(i)) {
                out.levels[i] = it->second.levels[i];
                out.held.setBit(i);
            }
    }
    return out;
}

int DmxPage::level(int u, int channel) const
{
    if (channel < 1 || channel > 512) return -1;
    const Layer layer = merged(u);
    return layer.held.testBit(channel - 1) ? int(quint8(layer.levels[channel - 1])) : -1;
}

void DmxPage::play(int u, int channel, int value)
{
    if (channel < 1 || channel > 512) return;
    Layer &layer = m_played[u];
    layer.levels[channel - 1] = char(value);
    layer.held.setBit(channel - 1);
    m_touched = true;
}

void DmxPage::release(int u, int channel)
{
    const auto it = m_played.find(u);
    if (it == m_played.end() || channel < 1 || channel > 512) return;
    it->second.held.clearBit(channel - 1);
    it->second.levels[channel - 1] = 0;
    m_touched = true;
}

void DmxPage::flush()
{
    if (!m_touched) return;
    m_touched = false;
    submit();
}

// The universes onto the outputs: the levels, and the channels that are ours (an sACN source's per-channel priority)
void DmxPage::submit()
{
    if (m_context.router.muted(Kind::Dmx)) return m_sender.follow({}); // no output at all: they are let go
    pxs::dmx::AppUniverses frame, owned;
    std::set<int> universes;
    for (const auto &[u, layer] : m_hand) universes.insert(u);
    for (const auto &[u, layer] : m_played) universes.insert(u);
    for (const int u : universes) {
        const Layer layer = merged(u);
        if (layer.held.count(true) == 0) continue;
        QByteArray own(512, 0);
        for (int i = 0; i < 512; ++i) own[i] = layer.held.testBit(i) ? 1 : 0;
        for (const auto &o : m_outputs) {
            frame[{o.id, u}] = layer.levels;
            owned[{o.id, u}] = own;
        }
    }
    const QList<pxs::dmx::Output> &outputs = m_outputs;
    m_sender.follow({outputs.begin(), outputs.end()});
    m_sender.submit(pxs::dmx::toWire(frame, {outputs.begin(), outputs.end()}), pxs::dmx::toWire(owned, {outputs.begin(), outputs.end()}));
}

int DmxPage::universe() const { return m_viewProtocol == 0 ? m_universe->value() + 1 : m_universe->value(); }
QString DmxPage::netKey() const { return QStringLiteral("%1/%2").arg(m_viewProtocol).arg(m_universe->value()); }

void DmxPage::show_()
{
    if (m_inShow) return; // a selection made here shows again by itself
    m_inShow = true;
    struct Done { bool &flag; ~Done() { flag = false; } } done{m_inShow};
    // The universes heard, one line each, of both inputs
    QMap<QString, QList<const pxs::dmx::Stream *>> heardNow;
    for (int p = 0; p < 2; ++p)
        for (const auto &st : m_monitor[p].streams()) heardNow[QStringLiteral("%1/%2").arg(int(st.frame.sacn)).arg(st.frame.universe)] << &st;
    const auto isLive = [this](const pxs::dmx::Stream *st) { return monitor(st->frame.sacn).live(*st); };
    const bool anyOn = m_inputList[0].enabled || m_inputList[1].enabled;
    if (m_autoSelect && anyOn) { // a single live universe is the one to look at
        const pxs::dmx::Stream *only = nullptr;
        int n = 0;
        for (const auto &group : heardNow)
            for (const auto *st : group)
                if (isLive(st)) { only = st; ++n; break; }
        if (n == 1) {
            m_autoSelect = false;
            const int protocol = only->frame.sacn ? 1 : 0;
            m_in->select(protocol);
            setProtocol(protocol);
            m_viewProtocol = protocol;
            { const QSignalBlocker b(m_universe); m_universe->setValue(only->frame.universe); }
        }
    }
    const bool sacn = viewProtocol() == 1;
    const DmxInput &input = m_inputList[sacn ? 1 : 0];
    const QString current = netKey();
    int liveUniverses[2] = {0, 0};
    {
        QStringList lines;
        for (auto i = heardNow.cbegin(); i != heardNow.cend(); ++i) {
            int live = 0;
            for (const auto *st : i.value())
                if (isLive(st)) ++live;
            const auto &f = i.value().first()->frame;
            if (live) ++liveUniverses[f.sacn ? 1 : 0];
            lines << tr("%1 · U%2  %3  %4 source(s), %5 live · %6").arg(QString::fromLatin1(f.sacn ? "sACN" : "Art-Net")).arg(f.universe)
                         .arg(QString::fromUtf8(live ? "●" : "○")).arg(i.value().size()).arg(live)
                         .arg(QString::fromLatin1(m_inputList[f.sacn ? 1 : 0].mode == pxs::dmx::MergeMode::LTP ? "LTP" : "HTP"));
        }
        QStringList shown;
        for (int i = 0; i < m_sources->count(); ++i) shown << m_sources->item(i)->text();
        if (lines != shown) { // made again only when it says something else: the scroll and the tooltip stay
            const QSignalBlocker b(m_sources);
            m_sources->clear();
            int row = 0;
            for (auto i = heardNow.cbegin(); i != heardNow.cend(); ++i, ++row) {
                QStringList origins;
                for (const auto *st : i.value()) origins << st->ip + QStringLiteral(" · ") + st->frame.name;
                const auto &f = i.value().first()->frame;
                auto *item = new QListWidgetItem(lines[row], m_sources);
                item->setData(Qt::UserRole, int(f.sacn));
                item->setData(Qt::UserRole + 1, f.universe);
                item->setToolTip(origins.join(QLatin1Char('\n')));
                if (i.key() == current) item->setSelected(true);
            }
        }
    }
    // What each input is doing, under its name
    for (int i = 0; i < 2; ++i) {
        const DmxInput &in = m_inputList[i];
        QString text;
        if (!in.enabled) text = tr("Off");
        else if (!m_error[i].isEmpty()) text = tr("Error: %1").arg(m_error[i]);
        else if (m_listening[i] < 0) text = tr("Not listening");
        else if (!liveUniverses[i]) text = tr("Listening · nothing heard");
        else text = tr("Listening · %n universe(s) live", nullptr, liveUniverses[i]);
        m_in->setState(i, text, in.enabled && m_listening[i] >= 0 && liveUniverses[i], in.enabled && !m_error[i].isEmpty());
    }
    auto &mon = monitor(sacn);
    const auto stats = mon.stats();
    bool live = false;
    const QByteArray received = mon.merged(sacn, m_universe->value(), input.mode, false, &live);
    pxs::dmx::ChannelGrid::State state;
    if (!received.isEmpty()) m_held[current] = received;
    state.received = received.isEmpty() ? m_held.value(current) : received;
    const QByteArray others = mon.merged(sacn, m_universe->value(), input.mode, true);
    state.others = others.size() == 512 ? others : QByteArray();
    const Layer layer = merged(universe());
    state.output = layer.levels;
    state.overridden = layer.held;
    state.following = true;
    m_grid->setState(state);
    live = live && input.enabled;
    const bool has = state.received.size() == 512;
    m_signal->setText(live ? tr("● Live input") : has ? tr("○ Stale input") : tr("○ No signal"));
    QString hint = m_error[sacn ? 1 : 0];
    if (hint.isEmpty() && !input.enabled) hint = tr("This input is off: switch it on to hear the network.");
    else if (hint.isEmpty()) {
        if (sacn && !input.universeSet().contains(m_universe->value())) hint = tr("Universe %1 is not joined: add it to the sACN input.").arg(m_universe->value());
        else if (!stats.datagrams) hint = tr("No UDP packets. For local Art-Net choose 127.0.0.1, and check the sender's destination.");
        else if (!stats.received && stats.otherInterface) hint = tr("Traffic arrived on another interface: choose the sender's adapter.");
        else if (!stats.received) hint = tr("UDP traffic, but no DMX packets.");
        else if (!has) hint = tr("DMX sources heard: click a universe above to look at it.");
    }
    m_diag->setText(tr("UDP %1 · DMX %2 · other interface %3 · unsupported %4 · sequence drops %5 · active channels %6\n%7")
                        .arg(stats.datagrams).arg(stats.received).arg(stats.otherInterface).arg(stats.invalid).arg(stats.reordered).arg(m_grid->activeCount()).arg(hint));
}

} // namespace devman
