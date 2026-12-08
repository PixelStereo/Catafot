// The Device Manager of Catafot: a rail of kinds (OSC, OSCQuery, MIDI, DMX, Timecode, Audio). Devices and ports are one thing here: a row is a
// device with the endpoint it is patched on, made and removed together. The page of a row shows what pxs-qt gives for its kind: an OSC receiver
// to write to, the tree of an OSCQuery server with its controls, a MIDI port and what comes in, the DMX outputs with the 512-channel grid to send
// and monitor, a timecode read from MIDI (MTC) or audio (LTC) or made here and sent as MTC, LTC and ATC, an audio device and its level.
#pragma once
#include "Common.h"
#include "LogPanel.h"
#include "Messages.h"
#include "Timecodes.h"
#include "Timeline.h"

#include <Fields.h>
#include <pxs/ChannelGrid.h>
#include <pxs/Client.h>
#include <pxs/Devices.h>
#include <pxs/DmxNet.h>
#include <pxs/DmxOut.h>
#include <pxs/Midi.h>
#include <pxs/OutputsPanel.h>
#include <pxs/Timecode.h>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMediaDevices>
#include <QKeyEvent>
#include <QNetworkInterface>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QRegularExpression>
#include <QShortcut>
#include <QUndoCommand>
#include <QUndoStack>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cmath>
#include <map>

namespace dev = pxs::devices;
using dev::Direction;
using dev::Kind;
using Patch = pxs::core::device::Patch;

inline QString q(const std::string &s) { return QString::fromStdString(s); }
inline QString json(const QJsonArray &v) { return QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); }
// What was made or changed by hand in the devices and the ports, undone as a whole: the registry before and after
class DevicesEdit : public QUndoCommand
{
public:
    DevicesEdit(dev::Devices &devices, dev::Devices::State before, dev::Devices::State after, const QString &text, std::function<void()> done)
        : QUndoCommand(text), m_dev(devices), m_before(std::move(before)), m_after(std::move(after)), m_done(std::move(done)) {}
    void undo() override { m_dev.restore(m_before); m_done(); }
    void redo() override { if (m_first) { m_first = false; return; } m_dev.restore(m_after); m_done(); } // pushed once it is done
private:
    dev::Devices &m_dev;
    dev::Devices::State m_before, m_after;
    std::function<void()> m_done;
    bool m_first = true;
};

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

private:
    static int listen(pxs::midi::SharedInput &in)
    {
        return in.listen([name = in.name()](const uint8_t *m, size_t n) {
            logEvent(EventLog::MidiIn, [&] { return name + QStringLiteral(" · ") + midiText(m, n); });
        });
    }
    void scan()
    {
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
    QTimer m_scan;
    QStringList m_tried;
    std::map<QString, std::pair<std::shared_ptr<pxs::midi::SharedInput>, int>> m_hardware;
    std::map<QString, std::pair<std::weak_ptr<pxs::midi::SharedInput>, int>> m_virtual;
};

// The tree of an OSCQuery server with its values, and the control of the selected parameter underneath. One widget per row would be
// repainted by every value pushed: the values are collected and shown 30 times a second, and only the selected row has a control.
class QueryView : public QWidget
{
public:
    QueryView(const QString &host, quint16 port, QWidget *parent = nullptr) : QWidget(parent)
    {
        auto *l = new QVBoxLayout(this);
        l->setContentsMargins(0, 0, 0, 0);
        m_search.setPlaceholderText(tr("Search addresses"));
        m_search.setClearButtonEnabled(true);
        m_tree.setHeaderLabels({tr("Address"), tr("Type"), tr("Value")});
        m_tree.setUniformRowHeights(true);
        m_tree.header()->setStretchLastSection(false);
        m_tree.header()->setSectionResizeMode(0, QHeaderView::Stretch);
        m_tree.header()->setSectionResizeMode(1, QHeaderView::Interactive);
        m_tree.header()->setSectionResizeMode(2, QHeaderView::Interactive);
        m_tree.setColumnWidth(1, 110);
        m_tree.setColumnWidth(2, 170);
        m_bar.setContentsMargins(0, 0, 0, 0);
        l->addWidget(&m_search);
        l->addWidget(&m_tree, 1);
        l->addLayout(&m_bar);
        connect(&m_search, &QLineEdit::textChanged, this, [this] { filter(); });
        connect(&m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *i) { showControl(i); });
        connect(&m_client, &pxs::oscquery::Client::ready, this, [this] { fill(); });
        connect(&m_client, &pxs::oscquery::Client::treeChanged, this, [this] { fill(); });
        connect(&m_client, &pxs::oscquery::Client::failed, this, [this](const QString &why) { m_tree.clear(); m_tree.addTopLevelItem(new QTreeWidgetItem({why})); });
        connect(&m_client, &pxs::oscquery::Client::valueChanged, this, [this](const QString &path, const QJsonArray &v) {
            m_dirty[path] = v;
            logEvent(EventLog::OscIn, [&] { return QStringLiteral("%1 %2 = %3").arg(m_label, path, json(v)); });
        });
        m_timer.setInterval(33);
        connect(&m_timer, &QTimer::timeout, this, [this] { flush(); });
        m_timer.start();
        m_label = QStringLiteral("%1:%2").arg(host).arg(port);
        m_client.open(host, port);
    }

private:
    static QString text(const QJsonArray &v) { return v.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); }
    void fill()
    {
        m_tree.clear();
        m_items.clear();
        add(m_client.tree().root(), m_tree.invisibleRootItem());
        m_tree.expandAll();
        filter();
    }
    void add(const pxs::oscquery::RemoteNode &node, QTreeWidgetItem *parent)
    {
        for (const auto &[name, child] : node.children) {
            auto *item = new QTreeWidgetItem(parent, {name, child.type + (child.access == 2 ? QStringLiteral(" (write only)") : QString()), text(child.value)});
            item->setData(0, Qt::UserRole, child.path);
            item->setToolTip(0, child.description);
            if (child.isLeaf()) m_items[child.path] = item;
            if (child.isLeaf() && child.kind.isEmpty() && (child.access & 1)) m_client.listen(child.path); // the client follows 256 at most
            add(child, item);
        }
    }
    void filter()
    {
        const QString needle = m_search.text().trimmed();
        std::function<bool(QTreeWidgetItem *)> show = [&](QTreeWidgetItem *i) {
            bool any = needle.isEmpty() || i->data(0, Qt::UserRole).toString().contains(needle, Qt::CaseInsensitive);
            for (int c = 0; c < i->childCount(); ++c) any |= show(i->child(c));
            i->setHidden(!any);
            return any;
        };
        for (int c = 0; c < m_tree.topLevelItemCount(); ++c) show(m_tree.topLevelItem(c));
    }
    void flush()
    {
        for (auto it = m_dirty.constBegin(); it != m_dirty.constEnd(); ++it) {
            if (auto *item = m_items.value(it.key())) item->setText(2, text(it.value()));
            if (it.key() == m_controlPath) follow(it.value());
        }
        m_dirty.clear();
    }
    void follow(const QJsonArray &v)
    {
        if (v.isEmpty() || !m_control) return;
        const QSignalBlocker block(m_control);
        if (auto *s = qobject_cast<SliderField *>(m_control)) s->setValue(v[0].toDouble());
        else if (auto *c = qobject_cast<QCheckBox *>(m_control)) c->setChecked(v[0].toBool());
        else if (auto *d = qobject_cast<QDoubleSpinBox *>(m_control)) d->setValue(v[0].toDouble());
        else if (auto *i = qobject_cast<QSpinBox *>(m_control)) i->setValue(v[0].toInt());
    }
    void showControl(QTreeWidgetItem *item)
    {
        delete m_control;
        m_control = nullptr;
        m_controlPath.clear();
        const auto *node = item ? m_client.tree().find(item->data(0, Qt::UserRole).toString()) : nullptr;
        if (!node || !node->isLeaf() || !(node->access & 2)) return;
        m_controlPath = node->path;
        m_control = control(*node);
        m_bar.addWidget(m_control);
    }
    // The widget that drives a parameter: a button for an action, a switch, a pxs slider over its range, a number, a text field, or JSON arguments
    QWidget *control(const pxs::oscquery::RemoteNode &n)
    {
        const QString path = n.path;
        const auto send = [this, path](const QJsonArray &v) {
            logEvent(EventLog::OscOut, [&] { return QStringLiteral("%1 %2 = %3").arg(m_label, path, json(v)); });
            m_client.write(path, v);
        };
        if (n.isMomentaryAction()) {
            auto *b = new QPushButton(tr("Send"));
            connect(b, &QPushButton::clicked, this, [send] { send({}); });
            return b;
        }
        if (n.type == QLatin1String("T") || n.type == QLatin1String("F")) {
            auto *c = new QCheckBox(path);
            c->setChecked(!n.value.isEmpty() && n.value[0].toBool());
            connect(c, &QCheckBox::toggled, this, [send](bool on) { send({on}); });
            return c;
        }
        if (n.type == QLatin1String("f") || n.type == QLatin1String("i")) {
            const bool integer = n.type == QLatin1String("i");
            const double now = n.value.isEmpty() ? 0 : n.value[0].toDouble();
            const QJsonObject r = n.range.isEmpty() ? QJsonObject() : n.range[0].toObject();
            if (r.contains(QStringLiteral("MIN")) && r.contains(QStringLiteral("MAX"))) {
                auto *s = new SliderField;
                s->setRange(r.value(QStringLiteral("MIN")).toDouble(), r.value(QStringLiteral("MAX")).toDouble());
                s->setDecimals(integer ? 0 : 3);
                s->setSingleStep(integer ? 1 : 0.01);
                s->setValue(now);
                connect(s, &SliderField::valueEdited, this, [send, integer](double v) { send({integer ? double(qRound(v)) : v}); });
                return s;
            }
            if (integer) {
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

    pxs::oscquery::Client m_client;
    QLineEdit m_search;
    QTreeWidget m_tree;
    QVBoxLayout m_bar;
    QPointer<QWidget> m_control;
    QString m_controlPath, m_label;
    QHash<QString, QTreeWidgetItem *> m_items;
    QHash<QString, QJsonArray> m_dirty;
    QTimer m_timer;
};

class Manager : public QWidget
{
public:
    std::function<void()> changed; // the DMX outputs were edited (the devices say it themselves)

    Manager(dev::Devices &devices, pxs::dmx::Sender &sender) : m_dev(devices), m_sender(sender), m_timecodes(devices)
    {
        m_devices_audio();
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        m_rail = new QListWidget;
        m_rail->setFixedWidth(130);
        m_stack = new QStackedWidget;
        layout->addWidget(m_rail);
        layout->addWidget(m_stack, 1);
        const struct { Kind kind; const char *name; } kinds[] = {{Kind::Osc, "OSC"}, {Kind::OscQuery, "OSCQuery"}, {Kind::Midi, "MIDI"}, {Kind::Dmx, "DMX"}, {Kind::Timecode, "Timecode"}, {Kind::Audio, "Audio"}};
        qApp->installEventFilter(this);
        for (const auto &k : kinds) {
            m_rail->addItem(k.name);
            m_stack->addWidget(k.kind == Kind::Dmx ? dmxPage() : listPage(k.kind));
        }
        m_rail->addItem(QStringLiteral("Timeline"));
        m_timeline = new Timeline(m_dev);
        m_timeline->changed = [this] { if (changed) changed(); };
        m_stack->addWidget(m_timeline);
        m_rail->addItem(QStringLiteral("Log"));
        m_stack->addWidget(new LogPanel);
        connect(m_rail, &QListWidget::currentRowChanged, m_stack, &QStackedWidget::setCurrentIndex);
        new QShortcut(QKeySequence::Undo, this, [this] { m_undo.undo(); });
        new QShortcut(QKeySequence::Redo, this, [this] { m_undo.redo(); });
        m_rail->setCurrentRow(1);
        connect(&m_dev, &dev::Devices::changed, this, [this] { for (auto &p : m_pages) refresh(p.first); });
        for (auto &p : m_pages) refresh(p.first);
    }

    QList<pxs::dmx::Output> outputs() const { return m_outputs; }
    Timecodes &timecodes() { return m_timecodes; }
    Timeline &timeline() { return *m_timeline; }
    QUndoStack &undoStack() { return m_undo; } // one step for each device or port made, edited or removed
    // "DMX 1", "DMX 2"…: what the panel names a new output ("Art-Net 1", "sACN 2") says a protocol that the output can change
    static bool numbered(QList<pxs::dmx::Output> &list)
    {
        static const QRegularExpression generic(QStringLiteral("^(Art-Net|sACN) (\\d+)$"));
        bool renamed = false;
        for (auto &o : list)
            if (const auto m = generic.match(o.name); m.hasMatch()) { o.name = QStringLiteral("DMX %1").arg(m.captured(2)); renamed = true; }
        return renamed;
    }
    void setOutputs(const QList<pxs::dmx::Output> &outputs)
    {
        m_outputs = outputs;
        numbered(m_outputs);
        m_panel->setOutputs(m_outputs);
        m_dev.setDmxOutputs({m_outputs.begin(), m_outputs.end()});
        submit();
    }

private:
    struct Page {
        QListWidget *list = nullptr;
        QVBoxLayout *inspector = nullptr;
        QPushButton *remove = nullptr;
        QPointer<QWidget> current;
    };
    void m_devices_audio()
    {
        m_dev.setAudioLister([](bool inputs) {
            QStringList names;
            for (const auto &d : inputs ? QMediaDevices::audioInputs() : QMediaDevices::audioOutputs()) names << d.description();
            return names;
        });
    }

    // ---- the lists: a row is a device and its endpoint (OSC, OSCQuery, MIDI, timecode) or an endpoint (audio)
    QWidget *listPage(Kind kind)
    {
        Page &p = m_pages[kind];
        auto *page = new QWidget;
        auto *h = new QHBoxLayout(page);
        auto *left = new QWidget;
        auto *lv = new QVBoxLayout(left);
        lv->setContentsMargins(0, 0, 0, 0);
        p.list = new QListWidget;
        auto *add = new QPushButton(QStringLiteral("+"));
        p.remove = new QPushButton(QStringLiteral("−"));
        auto *buttons = new QHBoxLayout;
        buttons->addWidget(add);
        buttons->addWidget(p.remove);
        lv->addWidget(p.list, 1);
        lv->addLayout(buttons);
        left->setFixedWidth(220);
        auto *holder = new QWidget;
        p.inspector = new QVBoxLayout(holder);
        p.inspector->setContentsMargins(0, 0, 0, 0);
        h->addWidget(left);
        h->addWidget(holder, 1);
        connect(p.list, &QListWidget::currentItemChanged, this, [this, kind] { inspect(kind); });
        connect(add, &QPushButton::clicked, this, [this, kind] { select(kind, create(kind)); });
        connect(p.remove, &QPushButton::clicked, this, [this, kind] { destroy(kind, current(kind)); });
        return page;
    }
    quint64 current(Kind kind) { auto *i = m_pages[kind].list->currentItem(); return i ? i->data(Qt::UserRole).toULongLong() : 0; }
    void select(Kind kind, quint64 id)
    {
        auto *list = m_pages[kind].list;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole).toULongLong() == id) list->setCurrentRow(i);
    }
    void refresh(Kind kind)
    {
        Page &p = m_pages[kind];
        if (!p.list) return;
        const quint64 now = current(kind);
        const QSignalBlocker block(p.list);
        p.list->clear();
        const auto add = [&](quint64 id, const QString &name, bool online) {
            auto *item = new QListWidgetItem((online ? QStringLiteral("● ") : QStringLiteral("○ ")) + name, p.list);
            item->setData(Qt::UserRole, qulonglong(id));
            if (id == now) p.list->setCurrentItem(item);
        };
        if (kind == Kind::Audio) {
            for (const auto *e : m_dev.endpoints())
                if (e->kind == Kind::Audio) add(e->id, q(e->name), m_dev.endpointOnline(e->id));
        } else {
            for (const auto *d : m_dev.all())
                if (d->kind == kind) add(d->id, q(d->name), m_dev.online(d->id));
        }
        p.remove->setEnabled(current(kind) != 0);
    }
    quint64 endpointOf(quint64 device) const
    {
        const auto *d = m_dev.find(device);
        return d && !d->patches.empty() ? d->patches.front().endpoint : 0;
    }
    quint64 create(Kind kind)
    {
        if (kind == Kind::OscQuery) {
            const QString hp = QInputDialog::getText(this, tr("OSCQuery server"), tr("host:port"));
            const int colon = hp.lastIndexOf(QLatin1Char(':'));
            quint64 id = 0;
            if (colon > 0) edit(tr("New OSCQuery Server"), [&] { id = m_dev.addOscQuery(hp.left(colon), hp.mid(colon + 1).toUShort()); });
            return id;
        }
        quint64 id = 0;
        edit(tr("New Device"), [&] { id = make(kind); });
        return id;
    }
    quint64 make(Kind kind)
    {
        auto endpoint = pxs::core::device::defaultEndpoint(kind);
        if (kind == Kind::Timecode) {
            auto device = pxs::core::device::defaultDevice(kind);
            return device ? m_dev.add(*device) : 0;
        }
        if (!endpoint) return 0;
        const quint64 eid = m_dev.addEndpoint(*endpoint);
        if (kind == Kind::Audio) return eid;
        auto device = pxs::core::device::defaultDevice(kind);
        if (!device) return 0;
        device->patches = {Patch{eid, Direction::Out}};
        if (kind == Kind::Midi) device->patches.push_back(Patch{eid, Direction::In});
        return m_dev.add(*device);
    }
    void destroy(Kind kind, quint64 id)
    {
        if (!id) return;
        edit(tr("Remove Device"), [&] {
            if (kind == Kind::Audio) return m_dev.removeEndpoint(id);
            const quint64 eid = endpointOf(id);
            m_dev.remove(id);
            if (eid && kind != Kind::Timecode) m_dev.removeEndpoint(eid);
        });
    }
    void editDevice(quint64 id, const std::function<void(pxs::core::device::Device &)> &change)
    {
        if (const auto *d = m_dev.find(id)) { auto copy = *d; change(copy); edit(tr("Edit Device"), [&] { m_dev.set(copy); }); }
    }
    void editEndpoint(quint64 id, const std::function<void(pxs::core::device::Endpoint &)> &change)
    {
        if (const auto *e = m_dev.endpoint(id)) { auto copy = *e; change(copy); edit(tr("Edit Port"), [&] { m_dev.setEndpoint(copy); }); }
    }
    // One undo step: what `change` did to the devices and the ports, named `what`
    void edit(const QString &what, const std::function<void()> &change)
    {
        if (m_editing) return change(); // inside a step already: it is part of it
        m_editing = true;
        auto before = m_dev.state();
        change();
        m_editing = false;
        auto after = m_dev.state();
        if (before != after) m_undo.push(new DevicesEdit(m_dev, std::move(before), std::move(after), what, [this] { for (const auto &p : m_pages) again(p.first); }));
    }
    void again(Kind kind) { QTimer::singleShot(0, this, [this, kind] { inspect(kind); }); } // the page of the row, made again

    // ---- the page of a row
    void inspect(Kind kind)
    {
        Page &p = m_pages[kind];
        delete p.current;
        p.remove->setEnabled(current(kind) != 0);
        const quint64 id = current(kind);
        if (!id) return;
        QWidget *w = kind == Kind::Osc ? oscPage(id) : kind == Kind::OscQuery ? queryPage(id) : kind == Kind::Midi ? midiPage(id)
                   : kind == Kind::Timecode ? timecodePage(id) : audioPage(id);
        p.current = w;
        p.inspector->addWidget(w);
    }
    // A name field that names the device and its endpoint alike
    QLineEdit *nameField(QFormLayout *form, quint64 id, Kind kind)
    {
        auto *name = new QLineEdit(q(kind == Kind::Audio ? m_dev.endpoint(id)->name : m_dev.find(id)->name));
        connect(name, &QLineEdit::editingFinished, this, [this, id, name, kind] {
            const std::string n = name->text().toStdString();
            edit(tr("Rename"), [&] { // the device and its port, one step
                if (kind == Kind::Audio) return editEndpoint(id, [&](auto &e) { e.name = n; });
                editDevice(id, [&](auto &d) { d.name = n; });
                if (const quint64 eid = endpointOf(id); eid && kind != Kind::Timecode) editEndpoint(eid, [&](auto &e) { e.name = n; });
            });
        });
        form->addRow(tr("Name"), name);
        return name;
    }
    void hostPort(QFormLayout *form, quint64 eid, Kind kind)
    {
        const auto *e = m_dev.endpoint(eid);
        if (!e) return;
        auto *host = new QLineEdit(q(e->host));
        auto *port = new QSpinBox;
        port->setRange(1, 65535);
        port->setValue(e->port);
        host->setEnabled(e->manual);
        port->setEnabled(e->manual);
        form->addRow(tr("Host"), host);
        form->addRow(tr("Port"), port);
        const auto apply = [this, eid, host, port, kind] {
            editEndpoint(eid, [&](auto &e) { e.host = host->text().toStdString(); e.port = quint16(port->value()); });
            if (kind == Kind::OscQuery) again(kind);
        };
        connect(host, &QLineEdit::editingFinished, this, apply);
        connect(port, &QSpinBox::editingFinished, this, apply);
    }
    QLabel *statusLabel(QWidget *page, QFormLayout *form, quint64 id, Kind kind)
    {
        auto *status = new QLabel;
        const auto update = [this, status, id, kind] {
            status->setText(kind == Kind::Audio ? m_dev.endpointStatus(id) : m_dev.status(id));
        };
        update();
        connect(&m_dev, &dev::Devices::changed, page, update);
        form->addRow(tr("State"), status);
        return status;
    }

    QWidget *oscPage(quint64 id)
    {
        auto *page = new QWidget;
        auto *form = new QFormLayout(page);
        const quint64 eid = endpointOf(id);
        nameField(form, id, Kind::Osc);
        hostPort(form, eid, Kind::Osc);
        statusLabel(page, form, id, Kind::Osc);
        auto *path = new QLineEdit(QStringLiteral("/test"));
        auto *value = new NumberBox;
        value->setRange(-1e9, 1e9);
        auto *send = new QPushButton(tr("Send"));
        auto *row = new QHBoxLayout;
        row->addWidget(path, 1);
        row->addWidget(value);
        row->addWidget(send);
        form->addRow(tr("Message"), row);
        const auto go = [this, eid, path, value] {
            logEvent(EventLog::OscOut, [&] { return QStringLiteral("%1 %2 = %3").arg(q(m_dev.endpoint(eid)->host) + QLatin1Char(':') + QString::number(m_dev.endpoint(eid)->port), path->text()).arg(value->value()); });
            m_dev.sendTo(eid, path->text(), 'f', value->value());
        };
        connect(send, &QPushButton::clicked, this, go);
        connect(path, &QLineEdit::returnPressed, this, go);
        return page;
    }

    QWidget *queryPage(quint64 id)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        const quint64 eid = endpointOf(id);
        nameField(form, id, Kind::OscQuery);
        hostPort(form, eid, Kind::OscQuery);
        statusLabel(page, form, id, Kind::OscQuery);
        v->addLayout(form);
        if (const auto *e = m_dev.endpoint(eid)) v->addWidget(new QueryView(q(e->host), e->port), 1);
        return page;
    }

    QWidget *midiPage(quint64 id)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        const quint64 eid = endpointOf(id);
        nameField(form, id, Kind::Midi);
        const auto *e = m_dev.endpoint(eid);
        auto *port = new QComboBox;
        QStringList names = pxs::midi::inputNames();
        for (const QString &n : pxs::midi::outputNames())
            if (!names.contains(n)) names << n;
        port->addItem(tr("First port of the machine"), QString());
        port->addItem(tr("Virtual port of Catafot"), QString::fromLatin1(pxs::core::device::kVirtualMidiPort));
        for (const QString &n : names) port->addItem(n, n);
        port->setCurrentIndex(std::max(0, port->findData(e ? q(e->midiPort) : QString())));
        form->addRow(tr("Port"), port);
        connect(port, &QComboBox::activated, this, [this, eid, port] { editEndpoint(eid, [&](auto &e) { e.midiPort = port->currentData().toString().toStdString(); }); again(Kind::Midi); });
        const auto *d = m_dev.find(id);
        auto *in = new QCheckBox(tr("In")), *out = new QCheckBox(tr("Out"));
        for (const auto &p : d->patches) (p.direction == Direction::In ? in : out)->setChecked(true);
        auto *directions = new QHBoxLayout;
        directions->addWidget(in);
        directions->addWidget(out);
        directions->addStretch(1);
        form->addRow(tr("Patched"), directions);
        const auto patch = [this, id, eid, in, out] {
            editDevice(id, [&](auto &d) {
                d.patches.clear();
                if (in->isChecked()) d.patches.push_back(Patch{eid, Direction::In});
                if (out->isChecked()) d.patches.push_back(Patch{eid, Direction::Out});
            });
        };
        connect(in, &QCheckBox::toggled, this, patch);
        connect(out, &QCheckBox::toggled, this, patch);
        statusLabel(page, form, id, Kind::Midi);
        v->addLayout(form);
        // A control change to send, to try a port (what comes in and goes out is in the Log)
        auto *channel = new QSpinBox, *number = new QSpinBox, *level = new QSpinBox;
        channel->setRange(1, 16);
        number->setRange(0, 127);
        level->setRange(0, 127);
        channel->setPrefix(tr("ch "));
        number->setPrefix(tr("CC "));
        auto *send = new QPushButton(tr("Send"));
        auto *row = new QHBoxLayout;
        for (QWidget *w : {static_cast<QWidget *>(channel), static_cast<QWidget *>(number), static_cast<QWidget *>(level), static_cast<QWidget *>(send)}) row->addWidget(w);
        row->addStretch(1);
        form->addRow(tr("Message"), row);
        auto *problem = new QLabel(pxs::midi::available() ? QString() : tr("This build has no MIDI backend."));
        form->addRow(QString(), problem);
        auto output = std::make_shared<std::shared_ptr<pxs::midi::Output>>();
        const QString portName = e ? q(e->midiPort) : QString();
        connect(send, &QPushButton::clicked, this, [this, eid, portName, channel, number, level, problem, output] {
            QString err;
            if (!*output) {
                const auto *e = m_dev.endpoint(eid);
                if (e && e->isVirtual()) *output = pxs::midi::virtualOutput(q(pxs::core::device::virtualPortName(*e, Direction::Out)), &err);
                else if (auto o = std::make_shared<pxs::midi::Output>(); o->open(portName, &err)) *output = o;
            }
            if (!*output) return problem->setText(err.isEmpty() ? tr("The port cannot be opened.") : err);
            problem->clear();
            const auto message = pxs::midi::controlChange(channel->value(), number->value(), level->value() / 127.0);
            (*output)->send(message);
            const auto *sent = m_dev.endpoint(eid);
            const QString to = sent && sent->isVirtual() ? q(pxs::core::device::virtualPortName(*sent, Direction::Out)) : portName;
            logEvent(EventLog::MidiOut, [&] { return to + QStringLiteral(" · ") + midiText(message.data(), message.size()); });
        });
        return page;
    }

    QWidget *timecodePage(quint64 id)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        nameField(form, id, Kind::Timecode);
        const auto *d = m_dev.find(id);
        if (!d) return page;
        quint64 in = 0;
        for (const auto &p : d->patches)
            if (p.direction == Direction::In) in = p.endpoint;

        auto *source = new QComboBox;
        source->addItem(tr("Generator"), qulonglong(0));
        const QStringList inputs = m_dev.audioDeviceNames(true), outputs = m_dev.audioDeviceNames(false);
        for (const auto *e : m_dev.endpoints()) {
            if (e->kind == Kind::Midi) source->addItem(tr("MTC · %1").arg(q(e->name)), qulonglong(e->id));
            if (e->kind == Kind::Audio && (e->audioDevice == "@default" || inputs.contains(q(e->audioDevice)))) source->addItem(tr("LTC · %1").arg(q(e->name)), qulonglong(e->id));
        }
        source->setCurrentIndex(std::max(0, source->findData(qulonglong(in))));
        form->addRow(tr("Source"), source);
        connect(source, &QComboBox::activated, this, [this, id, source] {
            const quint64 eid = source->currentData().toULongLong();
            editDevice(id, [&](auto &d) {
                d.patches.erase(std::remove_if(d.patches.begin(), d.patches.end(), [](const Patch &p) { return p.direction == Direction::In; }), d.patches.end());
                if (eid) d.patches.push_back(Patch{eid, Direction::In});
            });
            again(Kind::Timecode);
        });

        if (in) {
            form->addRow(tr("Listening to"), new QLabel(m_timecodes.listening(id)));
        } else {
            const auto s = m_timecodes.settings(id);
            auto *rate = new QComboBox;
            for (int r = 0; r < 4; ++r) rate->addItem(Timecode::rateName(TcRate(r)));
            rate->setCurrentIndex(int(s.rate));
            auto *start = new QLineEdit(s.start);
            auto *run = new QCheckBox(tr("Run"));
            run->setChecked(s.run);
            auto *back = new QPushButton(tr("Back to start"));
            auto *row = new QHBoxLayout;
            row->addWidget(run);
            row->addWidget(back);
            row->addStretch(1);
            form->addRow(tr("Rate"), rate);
            form->addRow(tr("Start"), start);
            form->addRow(QString(), row);
            const auto apply = [this, id, rate, start, run] {
                auto s = m_timecodes.settings(id);
                s.rate = TcRate(rate->currentIndex());
                if (Timecode::parse(start->text(), s.rate)) s.start = start->text();
                else start->setText(s.start);
                s.run = run->isChecked();
                m_timecodes.setSettings(id, s);
                if (changed) changed();
            };
            connect(rate, &QComboBox::activated, this, apply);
            connect(start, &QLineEdit::editingFinished, this, apply);
            connect(run, &QCheckBox::toggled, this, apply);
            connect(back, &QPushButton::clicked, this, [this, id] { m_timecodes.locate(id); });
        }
        v->addLayout(form);

        auto *clock = new QLabel(m_timecodes.text(id));
        QFont f = clock->font();
        f.setPointSize(48);
        f.setFamilies({QStringLiteral("Menlo"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
        clock->setFont(f);
        clock->setAlignment(Qt::AlignCenter);
        v->addWidget(clock, 1);

        // Where it is sent: MTC on MIDI ports, LTC on a channel of audio outputs, ATC in an NDI source
        auto *sends = new QFormLayout;
        v->addWidget(new QLabel(tr("Send to")));
        v->addLayout(sends);
        std::vector<std::pair<QLabel *, Patch>> states;
        bool anyAudio = false;
        for (const auto *e : m_dev.endpoints()) {
            const bool midi = e->kind == Kind::Midi;
            if (!midi && !(e->kind == Kind::Audio && (e->audioDevice == "@default" || outputs.contains(q(e->audioDevice))))) continue;
            anyAudio = anyAudio || !midi;
            Patch patch{e->id, Direction::Out};
            bool on = false;
            for (const auto &p : d->patches)
                if (p.direction == Direction::Out && p.endpoint == e->id) { patch = p; on = true; }
            auto *box = new QCheckBox((midi ? tr("MTC · %1") : tr("LTC · %1")).arg(q(e->name)));
            box->setChecked(on);
            auto *channel = new QSpinBox;
            channel->setRange(1, 64);
            channel->setPrefix(tr("channel "));
            channel->setValue(patch.channel);
            channel->setVisible(!midi);
            auto *state = new QLabel;
            auto *row = new QHBoxLayout;
            row->addWidget(channel);
            row->addWidget(state, 1);
            sends->addRow(box, row);
            if (on) states.push_back({state, patch});
            const quint64 eid = e->id;
            const auto apply = [this, id, eid, box, channel] {
                editDevice(id, [&](auto &d) {
                    d.patches.erase(std::remove_if(d.patches.begin(), d.patches.end(), [eid](const Patch &p) { return p.direction == Direction::Out && p.endpoint == eid; }), d.patches.end());
                    if (box->isChecked()) {
                        Patch p{eid, Direction::Out};
                        p.channel = channel->value();
                        d.patches.push_back(p);
                    }
                });
                again(Kind::Timecode);
            };
            connect(box, &QCheckBox::toggled, this, apply);
            connect(channel, &QSpinBox::editingFinished, this, [apply, box, channel, was = patch.channel] { if (box->isChecked() && channel->value() != was) apply(); });
        }
        auto *ndiBox = new QCheckBox(tr("ATC · NDI"));
        ndiBox->setChecked(m_timecodes.settings(id).ndi);
        auto *ndiState = new QLabel;
        sends->addRow(ndiBox, ndiState);
        connect(ndiBox, &QCheckBox::toggled, this, [this, id](bool on) {
            auto s = m_timecodes.settings(id);
            s.ndi = on;
            m_timecodes.setSettings(id, s);
            if (changed) changed();
        });
        if (!anyAudio) sends->addRow(new QLabel(tr("LTC: add an audio output in Audio")));

        auto *refresh = new QTimer(page);
        connect(refresh, &QTimer::timeout, page, [this, id, clock, states, ndiState] {
            clock->setText(m_timecodes.text(id));
            for (const auto &[label, patch] : states) label->setText(m_timecodes.status(id, patch));
            ndiState->setText(m_timecodes.ndiStatus(id));
        });
        refresh->start(40);
        return page;
    }

    QWidget *audioPage(quint64 eid)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        nameField(form, eid, Kind::Audio);
        auto *device = new QComboBox;
        device->addItem(tr("System default"), QStringLiteral("@default"));
        for (const QString &n : m_dev.audioDeviceNames(true)) device->addItem(tr("In · %1").arg(n), n);
        for (const QString &n : m_dev.audioDeviceNames(false)) device->addItem(tr("Out · %1").arg(n), n);
        const auto *e = m_dev.endpoint(eid);
        device->setCurrentIndex(std::max(0, device->findData(e ? q(e->audioDevice) : QString())));
        form->addRow(tr("Device"), device);
        statusLabel(page, form, eid, Kind::Audio);
        connect(device, &QComboBox::activated, this, [this, eid, device] { editEndpoint(eid, [&](auto &e) { e.audioDevice = device->currentData().toString().toStdString(); }); again(Kind::Audio); });
        v->addLayout(form);
        auto *level = new QProgressBar;
        level->setRange(0, 1000);
        level->setTextVisible(false);
        v->addWidget(new QLabel(tr("Input level")));
        v->addWidget(level);
        v->addStretch(1);
        if (e && device->currentData().toString() != QString() && !device->currentText().startsWith(tr("Out"))) {
            auto *tap = new AudioTap(q(e->audioDevice), page);
            tap->setCallback([level](const float *s, size_t n) {
                double sum = 0;
                for (size_t i = 0; i < n; ++i) sum += double(s[i]) * s[i];
                level->setValue(int(std::min(1.0, n ? std::sqrt(sum / double(n)) * 3 : 0) * 1000));
            });
        }
        return page;
    }

    // Every key press and release of the application, one line each
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) {
            const auto *k = static_cast<QKeyEvent *>(e);
            if (!(k->key() == Qt::Key_unknown && k->text().isEmpty()))
                logEvent(EventLog::Keyboard, [&] {
                    const QString name = QKeySequence(k->key() | int(k->modifiers() & ~Qt::KeypadModifier)).toString(QKeySequence::NativeText);
                    return QStringLiteral("%1 = %2%3").arg(name.isEmpty() ? QStringLiteral("0x%1").arg(k->key(), 0, 16) : name).arg(e->type() == QEvent::KeyPress ? 1 : 0).arg(k->isAutoRepeat() ? QStringLiteral(" (auto-repeat)") : QString());
                });
        }
        return QWidget::eventFilter(o, e);
    }

    // ---- DMX: the outputs, and the 512 channels of a universe to monitor and to send
    QWidget *dmxPage()
    {
        auto *page = new QSplitter(Qt::Vertical);
        m_panel = new pxs::dmx::OutputsPanel;
        m_panel->setDefaultSourceName(QStringLiteral("Catafot"));
        m_panel->setStateSource([this](quint64 id) { return m_sender.state(id); });
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(m_panel);
        auto *bottom = new QWidget;
        auto *v = new QVBoxLayout(bottom);
        // What is heard: the interface, the protocol and the universe, as the network numbers them (Art-Net from 0, sACN from 1)
        auto *bar = new QHBoxLayout;
        m_iface = new QComboBox;
        for (const auto &n : QNetworkInterface::allInterfaces()) {
            if (!n.flags().testFlag(QNetworkInterface::IsUp)) continue;
            for (const auto &e : n.addressEntries())
                if (e.ip().protocol() == QAbstractSocket::IPv4Protocol)
                    m_iface->addItem(QStringLiteral("%1 · %2").arg(n.humanReadableName(), e.ip().toString()), n.index());
        }
        for (int i = 0; i < m_iface->count(); ++i)
            if (!m_iface->itemText(i).contains(QLatin1String("127.0.0.1"))) { m_iface->setCurrentIndex(i); break; }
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
        releaseAll->setToolTip(tr("Every channel set here follows the network again"));
        for (QWidget *w : {static_cast<QWidget *>(m_iface), static_cast<QWidget *>(m_proto), static_cast<QWidget *>(m_universe), static_cast<QWidget *>(m_mode), static_cast<QWidget *>(m_listen), static_cast<QWidget *>(m_activeOnly), static_cast<QWidget *>(releaseAll)}) bar->addWidget(w);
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
        page->setSizes({240, 460});
        m_dev.setDmxSender(&m_sender);
        m_dev.setDmxStateSource([this](quint64 id) { return m_sender.state(id); });
        m_monitor.setOwnSource([this](const pxs::dmx::Frame &f, const QHostAddress &a, quint16 p) { return m_sender.ownsFrame(f, a, p); });
        m_monitor.setOwnLabel(tr("Catafot output"));
        connect(&m_monitor, &pxs::dmx::Monitor::logged, this, [](const QString &line) { logEvent(EventLog::DmxIn, [&] { return line; }); });
        const auto startListening = [this] {
            m_monitor.stop();
            if (!m_listen->isChecked()) { m_error = tr("Not listening"); return; }
            QString err;
            const auto net = QNetworkInterface::interfaceFromIndex(m_iface->currentData().toInt());
            if (!net.isValid() || !m_monitor.start(net, &err)) { m_error = err.isEmpty() ? tr("No network interface") : err; return; }
            m_error.clear();
            m_autoSelect = true;
            if (m_proto->currentIndex() == 1 && !m_monitor.listenTo(m_universe->value(), &err)) m_error = err;
        };
        const auto setProtocol = [this](int proto) {
            const QSignalBlocker block(m_universe);
            m_universe->setRange(proto ? 1 : 0, proto ? 63999 : 32767);
        };
        const auto join = [this] { QString e; if (m_listen->isChecked() && m_proto->currentIndex() == 1 && !m_monitor.listenTo(m_universe->value(), &e)) m_error = e; };
        connect(m_iface, &QComboBox::activated, this, startListening);
        connect(m_listen, &QCheckBox::toggled, this, startListening);
        connect(m_proto, &QComboBox::activated, this, [this, setProtocol, join](int proto) { m_autoSelect = false; setProtocol(proto); join(); showDmx(); });
        connect(m_universe, &QSpinBox::valueChanged, this, [this, join] { m_autoSelect = false; join(); showDmx(); });
        connect(m_mode, &QComboBox::activated, this, [this](int mode) { m_modes[netKey()] = mode; showDmx(); });
        connect(m_activeOnly, &QCheckBox::toggled, m_grid, &pxs::dmx::ChannelGrid::setActiveOnly);
        connect(m_sources, &QListWidget::itemClicked, this, [this, setProtocol, join](QListWidgetItem *item) {
            const int proto = item->data(Qt::UserRole).toInt(), net = item->data(Qt::UserRole + 1).toInt();
            m_autoSelect = false;
            { const QSignalBlocker block(m_proto); m_proto->setCurrentIndex(proto); }
            setProtocol(proto);
            { const QSignalBlocker block(m_universe); m_universe->setValue(net); }
            join();
            showDmx();
        });
        connect(releaseAll, &QPushButton::clicked, this, [this] {
            for (auto &[u, over] : m_over) {
                over.fill(false);
                if (m_level.count(u)) m_level[u] = QByteArray(512, 0);
            }
            m_grid->closeEditor();
            submit();
            showDmx();
        });
        startListening();
        connect(m_panel, &pxs::dmx::OutputsPanel::outputsChanged, this, [this](const QList<pxs::dmx::Output> &list) {
            m_outputs = list;
            const bool renamed = numbered(m_outputs);
            m_dev.setDmxOutputs({m_outputs.begin(), m_outputs.end()});
            submit();
            if (renamed) QTimer::singleShot(0, this, [this] { m_panel->setOutputs(m_outputs); });
            if (changed) changed();
        });
        connect(m_grid, &pxs::dmx::ChannelGrid::outputChosen, this, [this](const QVector<int> &channels, int level) {
            auto &lv = m_level[appUniverse()];
            auto &over = m_over[appUniverse()];
            if (lv.isEmpty()) { lv = QByteArray(512, 0); over = QBitArray(512); }
            for (int c : channels) { lv[c - 1] = char(level); over.setBit(c - 1); }
            submit();
            showDmx();
        });
        connect(m_grid, &pxs::dmx::ChannelGrid::releaseRequested, this, [this](const QVector<int> &channels) {
            auto &over = m_over[appUniverse()];
            auto &lv = m_level[appUniverse()];
            for (int c : channels) if (c - 1 < over.size()) { over.clearBit(c - 1); lv[c - 1] = 0; }
            submit();
            showDmx();
        });
        auto *refresh = new QTimer(this);
        connect(refresh, &QTimer::timeout, this, [this] { showDmx(); });
        refresh->start(100);
        return page;
    }
    // The universes of the grid onto the outputs: the levels, and the channels that are ours (an sACN source's per-channel priority)
    void submit()
    {
        pxs::dmx::AppUniverses frame, owned;
        for (const auto &[u, over] : m_over) {
            if (over.count(true) == 0) continue;
            QByteArray own(512, 0);
            for (int i = 0; i < 512; ++i) own[i] = over.testBit(i) ? 1 : 0;
            for (const auto &o : m_outputs) { frame[{o.id, u}] = m_level[u]; owned[{o.id, u}] = own; }
        }
        m_sender.follow({m_outputs.begin(), m_outputs.end()});
        m_sender.submit(pxs::dmx::toWire(frame, {m_outputs.begin(), m_outputs.end()}), pxs::dmx::toWire(owned, {m_outputs.begin(), m_outputs.end()}));
    }
    // The universe on screen as the application numbers it (from 1, Art-Net's wire number plus one)
    int appUniverse() const { return m_proto->currentIndex() == 0 ? m_universe->value() + 1 : m_universe->value(); }
    QString netKey() const { return QStringLiteral("%1/%2").arg(m_proto->currentIndex()).arg(m_universe->value()); }
    pxs::dmx::MergeMode mergeMode() const { return m_modes.value(netKey(), 0) == 1 ? pxs::dmx::MergeMode::LTP : pxs::dmx::MergeMode::HTP; }
    void showDmx()
    {
        m_monitor.prune();
        const auto stats = m_monitor.stats();
        // The universes heard, one line each
        QMap<QString, QList<const pxs::dmx::Stream *>> heard;
        for (const auto &st : m_monitor.streams()) heard[QStringLiteral("%1/%2").arg(int(st.frame.sacn)).arg(st.frame.universe)] << &st;
        if (m_autoSelect && m_listen->isChecked()) { // a single live universe is the one to look at
            const pxs::dmx::Stream *only = nullptr;
            int n = 0;
            for (const auto &group : heard)
                for (const auto *st : group) if (m_monitor.live(*st)) { only = st; ++n; break; }
            if (n == 1) {
                m_autoSelect = false;
                const int proto = only->frame.sacn ? 1 : 0;
                { const QSignalBlocker b(m_proto); m_proto->setCurrentIndex(proto); }
                { const QSignalBlocker b(m_universe); m_universe->setRange(proto ? 1 : 0, proto ? 63999 : 32767); m_universe->setValue(only->frame.universe); }
                QString e;
                if (proto) m_monitor.listenTo(only->frame.universe, &e);
            }
        }
        const QString current = netKey();
        {
            const QSignalBlocker b(m_sources);
            m_sources->clear();
            for (auto i = heard.cbegin(); i != heard.cend(); ++i) {
                int live = 0;
                QStringList origins;
                for (const auto *st : i.value()) {
                    if (m_monitor.live(*st)) ++live;
                    origins << st->ip + QStringLiteral(" · ") + st->frame.name;
                }
                const auto &f = i.value().first()->frame;
                auto *item = new QListWidgetItem(QStringLiteral("%1 · U%2  %3  %4 source(s), %5 live · %6")
                                                     .arg(f.sacn ? "sACN" : "Art-Net").arg(f.universe).arg(live ? "●" : "○").arg(i.value().size()).arg(live)
                                                     .arg(m_modes.value(i.key(), 0) ? "LTP" : "HTP"), m_sources);
                item->setData(Qt::UserRole, int(f.sacn));
                item->setData(Qt::UserRole + 1, f.universe);
                item->setToolTip(origins.join('\n'));
                if (i.key() == current) item->setSelected(true);
            }
        }
        { const QSignalBlocker b(m_mode); m_mode->setCurrentIndex(m_modes.value(current, 0)); }
        const bool sacn = m_proto->currentIndex() == 1;
        const int u = appUniverse();
        bool live = false;
        const QByteArray received = m_monitor.merged(sacn, m_universe->value(), mergeMode(), false, &live);
        pxs::dmx::ChannelGrid::State state;
        if (!received.isEmpty()) m_held[current] = received;
        state.received = received.isEmpty() ? m_held.value(current) : received;
        const QByteArray others = m_monitor.merged(sacn, m_universe->value(), mergeMode(), true);
        state.others = others.size() == 512 ? others : QByteArray();
        state.output = m_level.count(u) ? m_level[u] : QByteArray();
        state.overridden = m_over.count(u) ? m_over[u] : QBitArray(512);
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

    dev::Devices &m_dev;
    QUndoStack m_undo;
    bool m_editing = false;
    Timecodes m_timecodes;
    Timeline *m_timeline = nullptr;
    pxs::dmx::Sender &m_sender;
    pxs::dmx::Monitor m_monitor;
    MidiMonitor m_midiIn;
    QListWidget *m_rail = nullptr;
    QStackedWidget *m_stack = nullptr;
    std::map<Kind, Page> m_pages;
    QList<pxs::dmx::Output> m_outputs;
    pxs::dmx::OutputsPanel *m_panel = nullptr;
    pxs::dmx::ChannelGrid *m_grid = nullptr;
    QSpinBox *m_universe = nullptr;
    QComboBox *m_iface = nullptr, *m_proto = nullptr, *m_mode = nullptr;
    QCheckBox *m_listen = nullptr, *m_activeOnly = nullptr;
    QLabel *m_signal = nullptr, *m_diag = nullptr;
    QListWidget *m_sources = nullptr;
    QString m_error;
    bool m_autoSelect = true;
    QMap<QString, int> m_modes;
    QMap<QString, QByteArray> m_held;
    std::map<int, QByteArray> m_level;
    std::map<int, QBitArray> m_over;
};
