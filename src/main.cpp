// Lookoutix: what the network, the MIDI ports and the DMX universes of this machine are saying, in one window.
//  - OSCQuery: devices found by mDNS (or typed as host:port), their tree with live values, write to a parameter.
//  - MIDI:     every message of every input.
//  - DMX:      Art-Net and sACN streams heard on the network, as the 512-channel grid.
// Modules shown: pxs::oscclient (Discovery, Client), pxs::midi (Inputs), pxs::dmxnet (Monitor), pxs::dmxview, pxs::theme.
#include <Fields.h>
#include <pxs/ChannelGrid.h>
#include <pxs/Client.h>
#include <pxs/Discovery.h>
#include <pxs/DmxNet.h>
#include <pxs/Midi.h>
#include <pxs/Theme.h>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <functional>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace pxs;

class Lookoutix : public QTabWidget
{
public:
    Lookoutix()
    {
        // --- OSCQuery ---
        auto *devices = new QListWidget;
        auto *host = new QWidget;
        auto *add = new QLineEdit;
        add->setPlaceholderText(tr("host:port, Enter"));
        auto *left = new QVBoxLayout(host);
        left->setContentsMargins(0, 0, 0, 0);
        left->addWidget(devices);
        left->addWidget(add);
        m_tree.setHeaderLabels({tr("Address"), tr("Type"), tr("Value")});
        m_tree.header()->setStretchLastSection(false);
        m_tree.header()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int c : {1, 2}) m_tree.header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
        auto *right = new QWidget;
        auto *rl = new QVBoxLayout(right);
        rl->setContentsMargins(0, 0, 0, 0);
        m_search.setPlaceholderText(tr("Search addresses"));
        m_search.setClearButtonEnabled(true);
        rl->addWidget(&m_search);
        rl->addWidget(&m_tree);
        auto *split = new QSplitter;
        split->addWidget(host);
        split->addWidget(right);
        split->setSizes({220, 700});
        addTab(split, tr("OSCQuery"));

        connect(&m_search, &QLineEdit::textChanged, this, &Lookoutix::filter);
        m_discovery.start();
        connect(&m_discovery, &oscquery::Discovery::deviceFound, devices, [devices](const oscquery::Device &d) {
            auto *item = new QListWidgetItem(d.name, devices);
            item->setData(Qt::UserRole, d.address.toString() + QLatin1Char(':') + QString::number(d.port));
        });
        connect(&m_discovery, &oscquery::Discovery::deviceLost, devices, [devices](const oscquery::Device &d) { delete devices->takeItem(devices->row(devices->findItems(d.name, Qt::MatchExactly).value(0))); });
        connect(devices, &QListWidget::itemClicked, this, [this](QListWidgetItem *i) { open(i->data(Qt::UserRole).toString()); });
        connect(add, &QLineEdit::returnPressed, this, [this, add] { open(add->text()); });
        connect(&m_client, &oscquery::Client::ready, this, &Lookoutix::fill);
        connect(&m_client, &oscquery::Client::treeChanged, this, &Lookoutix::fill);
        connect(&m_client, &oscquery::Client::failed, this, [this](const QString &why) { m_tree.clear(); m_tree.addTopLevelItem(new QTreeWidgetItem({why})); });
        connect(&m_client, &oscquery::Client::valueChanged, this, [this](const QString &path, const QJsonArray &v) {
            if (auto *item = m_items.value(path)) item->setText(2, text(v));
            QWidget *w = m_controls.value(path);
            const QSignalBlocker block(w);
            if (auto *s = qobject_cast<SliderField *>(w); s && !v.isEmpty()) s->setValue(v[0].toDouble());
            else if (auto *c = qobject_cast<QCheckBox *>(w); c && !v.isEmpty()) c->setChecked(v[0].toBool());
            else if (auto *d = qobject_cast<QDoubleSpinBox *>(w); d && !v.isEmpty()) d->setValue(v[0].toDouble());
            else if (auto *i = qobject_cast<QSpinBox *>(w); i && !v.isEmpty()) i->setValue(v[0].toInt());
        });

        // --- MIDI ---
        m_log.setReadOnly(true);
        m_log.setMaximumBlockCount(500);
        addTab(&m_log, tr("MIDI"));
        if (!midi::available()) m_log.appendPlainText(tr("This build has no MIDI backend (see PXS_RTMIDI_TARGET)."));
        m_midi.setCallback([this](const InteractionEvent &e) { QMetaObject::invokeMethod(this, [this, e] { onMidi(e); }, Qt::QueuedConnection); });
        m_midi.setWanted(true);

        // --- DMX ---
        auto *dmx = new QWidget;
        auto *dl = new QVBoxLayout(dmx);
        auto *bar = new QWidget;
        auto *bl = new QHBoxLayout(bar);
        bl->setContentsMargins(0, 0, 0, 0);
        m_universe.setRange(1, 63999);
        m_universe.setPrefix(tr("sACN universe "));
        bl->addWidget(&m_universe);
        bl->addWidget(&m_streams, 1);
        m_grid.setEditable(false);
        dl->addWidget(bar);
        dl->addWidget(&m_grid);
        addTab(dmx, tr("DMX"));
        QNetworkInterface net;
        for (const auto &n : QNetworkInterface::allInterfaces())
            if (!net.isValid() && n.flags().testFlag(QNetworkInterface::IsUp) && n.flags().testFlag(QNetworkInterface::CanMulticast) && !n.flags().testFlag(QNetworkInterface::IsLoopBack)) net = n;
        QString err;
        if (!m_monitor.start(net, &err)) m_streams.addItem(err);
        m_monitor.listenTo(m_universe.value(), &err);
        connect(&m_universe, &QSpinBox::valueChanged, this, [this](int u) { QString e; m_monitor.listenTo(u, &e); });
        connect(&m_monitor, &dmx::Monitor::frameReceived, this, [this] { showDmx(); });
        connect(&m_streams, &QComboBox::currentIndexChanged, this, [this] { showDmx(); });
    }

private:
    void open(const QString &hostPort)
    {
        const int colon = hostPort.lastIndexOf(QLatin1Char(':'));
        m_tree.clear();
        m_items.clear();
        m_controls.clear();
        if (colon > 0) m_client.open(hostPort.left(colon), hostPort.mid(colon + 1).toUShort());
    }
    void fill()
    {
        m_tree.clear();
        m_items.clear();
        m_controls.clear();
        add(m_client.tree().root(), m_tree.invisibleRootItem());
        m_tree.expandAll();
        filter();
    }
    // Shows the addresses that contain the text, with the branches that lead to them
    void filter()
    {
        const QString q = m_search.text().trimmed();
        std::function<bool(QTreeWidgetItem *)> show = [&](QTreeWidgetItem *i) {
            bool any = q.isEmpty() || i->data(0, Qt::UserRole).toString().contains(q, Qt::CaseInsensitive);
            for (int c = 0; c < i->childCount(); ++c) any |= show(i->child(c));
            i->setHidden(!any);
            return any;
        };
        for (int c = 0; c < m_tree.topLevelItemCount(); ++c) show(m_tree.topLevelItem(c));
    }
    void add(const oscquery::RemoteNode &node, QTreeWidgetItem *parent)
    {
        for (const auto &[name, child] : node.children) {
            auto *item = new QTreeWidgetItem(parent, {name, child.type + (child.access == 2 ? QStringLiteral(" (write only)") : QString()), text(child.value)});
            item->setData(0, Qt::UserRole, child.path);
            item->setToolTip(0, child.description);
            if (child.isLeaf()) m_items[child.path] = item;
            if (child.isLeaf() && (child.access & 2)) m_tree.setItemWidget(item, 2, m_controls[child.path] = control(child));
            if (child.isLeaf() && child.kind.isEmpty() && (child.access & 1)) m_client.listen(child.path); // a parameter you can read (the client follows 256 at most)
            add(child, item);
        }
    }
    // The widget that drives a parameter: a button for an action, a switch, a slider over its range, a text field, or JSON arguments
    QWidget *control(const oscquery::RemoteNode &n)
    {
        const QString path = n.path;
        const auto send = [this, path](const QJsonArray &v) { m_client.write(path, v); };
        if (n.isMomentaryAction()) {
            auto *b = new QPushButton(tr("Send"));
            connect(b, &QPushButton::clicked, this, [send] { send({}); });
            return b;
        }
        if (n.type == QLatin1String("T") || n.type == QLatin1String("F")) {
            auto *c = new QCheckBox;
            c->setChecked(!n.value.isEmpty() && n.value[0].toBool());
            connect(c, &QCheckBox::toggled, this, [send](bool on) { send({on}); });
            return c;
        }
        if (n.type == QLatin1String("f") || n.type == QLatin1String("i")) {
            const bool integer = n.type == QLatin1String("i");
            const double now = n.value.isEmpty() ? 0 : n.value[0].toDouble();
            const QJsonObject r = n.range.isEmpty() ? QJsonObject() : n.range[0].toObject();
            if (r.contains(QStringLiteral("MIN")) && r.contains(QStringLiteral("MAX"))) { // a range: the bar of pxs
                auto *s = new SliderField;
                s->setRange(r.value(QStringLiteral("MIN")).toDouble(), r.value(QStringLiteral("MAX")).toDouble());
                s->setDecimals(integer ? 0 : 3);
                s->setSingleStep(integer ? 1 : 0.01);
                s->setValue(now);
                connect(s, &SliderField::valueEdited, this, [send, integer](double v) { send({integer ? double(qRound(v)) : v}); });
                return s;
            }
            if (integer) { // no range: the number alone, dragged sideways
                auto *b = new IntBox;
                b->setRange(INT_MIN, INT_MAX);
                b->setValue(int(now));
                connect(b, &QSpinBox::valueChanged, this, [send](int v) { send({v}); });
                return b;
            }
            auto *b = new NumberBox;
            b->setRange(-1e9, 1e9);
            b->setValue(now);
            connect(b, &QDoubleSpinBox::valueChanged, this, [send](double v) { send({v}); });
            return b;
        }
        auto *e = new QLineEdit;
        const bool word = n.type == QLatin1String("s");
        e->setPlaceholderText(word ? tr("text, Enter") : tr("JSON arguments (%1), Enter").arg(n.type));
        connect(e, &QLineEdit::returnPressed, this, [e, send, word] { send(word ? QJsonArray{e->text()} : QJsonDocument::fromJson(e->text().toUtf8()).array()); });
        return e;
    }
    void onMidi(const InteractionEvent &e)
    {
        m_log.appendPlainText(QStringLiteral("%1 · %2 · %3").arg(e.port, e.describe()).arg(e.value, 0, 'f', 3));
    }
    static QString text(const QJsonArray &v) { return v.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); }
    void showDmx()
    {
        const auto &streams = m_monitor.streams();
        for (auto it = streams.begin(); it != streams.end(); ++it)
            if (m_streams.findData(it.key()) < 0)
                m_streams.addItem(QStringLiteral("%1 · U%2 · %3").arg(it->frame.sacn ? "sACN" : "Art-Net").arg(it->frame.universe).arg(it->ip), it.key());
        const auto it = streams.constFind(m_streams.currentData().toString());
        if (it == streams.constEnd()) return;
        dmx::ChannelGrid::State state;
        state.received = it->frame.values;
        m_grid.setState(state);
    }

    oscquery::Discovery m_discovery;
    oscquery::Client m_client;
    QTreeWidget m_tree;
    QLineEdit m_search;
    QHash<QString, QWidget *> m_controls;
    QHash<QString, QTreeWidgetItem *> m_items;
    QPlainTextEdit m_log;
    midi::Inputs m_midi;
    dmx::Monitor m_monitor;
    dmx::ChannelGrid m_grid;
    QComboBox m_streams;
    QSpinBox m_universe;
};

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Lookoutix"));
    pxs::apply(app, pxs::graphite());
    ignoreWheelOnFields(&app); // the wheel scrolls the tree, it never changes a value
    Lookoutix window;
    window.resize(1000, 640);
    window.show();
    if (app.arguments().contains(QStringLiteral("--check"))) return 0; // builds, starts and opens its window
    return app.exec();
}
