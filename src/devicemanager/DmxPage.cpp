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
    sideFrame(this, page)->addWidget(m_panel->side());
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(m_panel->form());
    auto *bottom = new QWidget;
    auto *v = new QVBoxLayout(bottom);
    v->setContentsMargins(0, 0, 0, 0);
    // What is heard: the interface, the protocol and the universe, as the network numbers them (Art-Net from 0, sACN from 1)
    auto *bar = new QHBoxLayout;
    m_iface = new QComboBox;
    m_proto = new QComboBox;
    m_proto->addItems({QStringLiteral("Art-Net"), QStringLiteral("sACN")});
    m_universe = new QSpinBox;
    m_universe->setPrefix(tr("Universe "));
    m_universe->setRange(0, 32767);
    m_mode = new QComboBox;
    m_mode->addItems({QStringLiteral("HTP"), QStringLiteral("LTP")});
    m_listen = new QCheckBox(tr("Listen"));
    m_listen->setChecked(true);
    m_activeOnly = new QCheckBox(tr("Active channels only"));
    auto *releaseAll = new QPushButton(tr("Release overrides"));
    releaseAll->setToolTip(tr("Every channel set here by hand follows the network again"));
    for (QWidget *w : std::initializer_list<QWidget *>{m_iface, m_proto, m_universe, m_mode, m_listen, m_activeOnly, releaseAll}) bar->addWidget(w);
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
    page->addWidget(scroll);
    page->addWidget(bottom);
    page->setSizes({300, 400});

    m_context.devices.setDmxSender(&m_sender);
    m_context.devices.setDmxStateSource([this](quint64 id) { return m_sender.state(id); });
    m_monitor.setOwnSource([this](const pxs::dmx::Frame &f, const QHostAddress &a, quint16 p) { return m_sender.ownsFrame(f, a, p); });
    m_monitor.setOwnLabel(tr("%1 output").arg(context.appName));
    connect(&m_monitor, &pxs::dmx::Monitor::logged, this, [this](const QString &line) { if (heard) heard(line); });

    auto *looking = new QTimer(this); // a cable plugged in is offered, one unplugged is let go
    connect(looking, &QTimer::timeout, this, [this] { if (fillInterfaces()) listen(); });
    looking->start(3000);
    connect(m_iface, &QComboBox::activated, this, [this] { listen(); });
    connect(m_listen, &QCheckBox::toggled, this, [this] { listen(); });
    connect(m_proto, &QComboBox::activated, this, [this](int protocol) { m_autoSelect = false; setProtocol(protocol); join(); show_(); });
    connect(m_universe, &QSpinBox::valueChanged, this, [this] { m_autoSelect = false; join(); show_(); });
    connect(m_mode, &QComboBox::activated, this, [this](int mode) { m_modes[netKey()] = mode; show_(); });
    connect(m_activeOnly, &QCheckBox::toggled, m_grid, &pxs::dmx::ChannelGrid::setActiveOnly);
    connect(m_sources, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        const int protocol = item->data(Qt::UserRole).toInt(), net = item->data(Qt::UserRole + 1).toInt();
        m_autoSelect = false;
        { const QSignalBlocker block(m_proto); m_proto->setCurrentIndex(protocol); }
        setProtocol(protocol);
        { const QSignalBlocker block(m_universe); m_universe->setValue(net); }
        join();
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
        listen();
        submit();
    });
    auto *refresh = new QTimer(this);
    connect(refresh, &QTimer::timeout, this, [this] { m_monitor.prune(); if (isVisible()) show_(); });
    refresh->start(100);
    fillInterfaces();
    listen();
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

void DmxPage::listen()
{
    m_monitor.stop();
    if (m_context.router.muted(Kind::Dmx)) { m_error = tr("Muted"); return; }
    if (!m_listen->isChecked()) { m_error = tr("Not listening"); return; }
    QString error;
    const auto net = QNetworkInterface::interfaceFromIndex(m_iface->currentData().toInt());
    if (!net.isValid() || !m_monitor.start(net, &error)) { m_error = error.isEmpty() ? tr("No network interface") : error; return; }
    m_error.clear();
    m_autoSelect = true;
    join();
}

void DmxPage::join()
{
    QString error;
    if (m_listen->isChecked() && m_proto->currentIndex() == 1 && !m_context.router.muted(Kind::Dmx) && !m_monitor.listenTo(m_universe->value(), &error))
        m_error = error;
}

void DmxPage::setProtocol(int protocol)
{
    const QSignalBlocker block(m_universe);
    m_universe->setRange(protocol ? 1 : 0, protocol ? 63999 : 32767);
}

// The interfaces that are up. True when the one chosen is not the one that was (it went away): listening starts again
bool DmxPage::fillInterfaces()
{
    QStringList labels;
    QList<int> indexes;
    for (const auto &n : QNetworkInterface::allInterfaces()) {
        if (!n.flags().testFlag(QNetworkInterface::IsUp)) continue;
        for (const auto &e : n.addressEntries())
            if (e.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                labels << QStringLiteral("%1 · %2").arg(n.humanReadableName(), e.ip().toString());
                indexes << n.index();
            }
    }
    QStringList have;
    for (int i = 0; i < m_iface->count(); ++i) have << m_iface->itemText(i);
    if (labels == have) return false;
    const QString kept = m_iface->currentText();
    const QSignalBlocker block(m_iface);
    m_iface->clear();
    for (int i = 0; i < labels.size(); ++i) m_iface->addItem(labels[i], indexes[i]);
    int at = labels.indexOf(kept);
    for (int i = 0; i < labels.size() && at < 0; ++i)
        if (!labels[i].contains(QLatin1String("127.0.0.1"))) at = i; // the first that is not the machine itself
    m_iface->setCurrentIndex(std::max(0, int(at)));
    return m_iface->currentText() != kept;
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

int DmxPage::universe() const { return m_proto->currentIndex() == 0 ? m_universe->value() + 1 : m_universe->value(); }
QString DmxPage::netKey() const { return QStringLiteral("%1/%2").arg(m_proto->currentIndex()).arg(m_universe->value()); }

void DmxPage::show_()
{
    const auto stats = m_monitor.stats();
    // The universes heard, one line each
    const auto streams = m_monitor.streams();
    QMap<QString, QList<const pxs::dmx::Stream *>> heardNow;
    for (const auto &st : streams) heardNow[QStringLiteral("%1/%2").arg(int(st.frame.sacn)).arg(st.frame.universe)] << &st;
    if (m_autoSelect && m_listen->isChecked()) { // a single live universe is the one to look at
        const pxs::dmx::Stream *only = nullptr;
        int n = 0;
        for (const auto &group : heardNow)
            for (const auto *st : group)
                if (m_monitor.live(*st)) { only = st; ++n; break; }
        if (n == 1) {
            m_autoSelect = false;
            const int protocol = only->frame.sacn ? 1 : 0;
            { const QSignalBlocker b(m_proto); m_proto->setCurrentIndex(protocol); }
            setProtocol(protocol);
            { const QSignalBlocker b(m_universe); m_universe->setValue(only->frame.universe); }
            join();
        }
    }
    const QString current = netKey();
    {
        QStringList lines;
        for (auto i = heardNow.cbegin(); i != heardNow.cend(); ++i) {
            int live = 0;
            for (const auto *st : i.value())
                if (m_monitor.live(*st)) ++live;
            const auto &f = i.value().first()->frame;
            lines << tr("%1 · U%2  %3  %4 source(s), %5 live · %6").arg(QString::fromLatin1(f.sacn ? "sACN" : "Art-Net")).arg(f.universe)
                         .arg(QString::fromUtf8(live ? "●" : "○")).arg(i.value().size()).arg(live).arg(QString::fromLatin1(m_modes.value(i.key(), 0) ? "LTP" : "HTP"));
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
    { const QSignalBlocker b(m_mode); m_mode->setCurrentIndex(m_modes.value(current, 0)); }
    const bool sacn = m_proto->currentIndex() == 1;
    const auto mode = m_modes.value(current, 0) == 1 ? pxs::dmx::MergeMode::LTP : pxs::dmx::MergeMode::HTP;
    bool live = false;
    const QByteArray received = m_monitor.merged(sacn, m_universe->value(), mode, false, &live);
    pxs::dmx::ChannelGrid::State state;
    if (!received.isEmpty()) m_held[current] = received;
    state.received = received.isEmpty() ? m_held.value(current) : received;
    const QByteArray others = m_monitor.merged(sacn, m_universe->value(), mode, true);
    state.others = others.size() == 512 ? others : QByteArray();
    const Layer layer = merged(universe());
    state.output = layer.levels;
    state.overridden = layer.held;
    state.following = true;
    m_grid->setState(state);
    live = live && m_listen->isChecked();
    const bool has = state.received.size() == 512;
    m_signal->setText(live ? tr("● Live input") : has ? tr("○ Stale input") : tr("○ No signal"));
    QString hint = m_error;
    if (hint.isEmpty() && m_listen->isChecked()) {
        if (!stats.datagrams) hint = tr("No UDP packets. For local Art-Net choose 127.0.0.1, and check the sender's destination.");
        else if (!stats.received && stats.otherInterface) hint = tr("Traffic arrived on another interface: choose the sender's adapter.");
        else if (!stats.received) hint = tr("UDP traffic, but no DMX packets.");
        else if (!has) hint = tr("DMX sources heard: click a universe above to look at it.");
    }
    m_diag->setText(tr("UDP %1 · DMX %2 · other interface %3 · unsupported %4 · sequence drops %5 · active channels %6\n%7")
                        .arg(stats.datagrams).arg(stats.received).arg(stats.otherInterface).arg(stats.invalid).arg(stats.reordered).arg(m_grid->activeCount()).arg(hint));
}

} // namespace devman
