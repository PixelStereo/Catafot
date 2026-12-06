// The Device Manager of Lookoutix: a rail of kinds (OSC, OSCQuery, MIDI, DMX, Timecode, Audio). Devices and ports are one thing here: a row is a
// device with the endpoint it is patched on, made and removed together. The page of a row shows what pxs-qt gives for its kind: an OSC receiver
// to write to, the tree of an OSCQuery server with its controls, a MIDI port and what comes in, the DMX outputs with the 512-channel grid to send
// and monitor, a timecode read from MIDI (MTC) or audio (LTC), an audio device and its level.
#pragma once
#include <Fields.h>
#include <pxs/ChannelGrid.h>
#include <pxs/Client.h>
#include <pxs/Devices.h>
#include <pxs/DmxNet.h>
#include <pxs/DmxOut.h>
#include <pxs/Midi.h>
#include <pxs/OutputsPanel.h>
#include <pxs/Timecode.h>

#include <QAudioDevice>
#include <QAudioSource>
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
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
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

// A microphone or line input read as mono floats, whatever format the system offers
class AudioTap : public QObject
{
public:
    AudioTap(const QString &device, QObject *parent = nullptr) : QObject(parent)
    {
        QAudioDevice d = QMediaDevices::defaultAudioInput();
        for (const auto &x : QMediaDevices::audioInputs())
            if (x.description() == device) d = x;
        m_format = d.preferredFormat();
        m_source = new QAudioSource(d, m_format, this);
        if ((m_io = m_source->start())) connect(m_io, &QIODevice::readyRead, this, [this] { read(); });
    }
    int sampleRate() const { return m_format.sampleRate(); }
    void setCallback(std::function<void(const float *, size_t)> cb) { m_cb = std::move(cb); }

private:
    void read()
    {
        const QByteArray b = m_io->readAll();
        const int channels = std::max(1, m_format.channelCount()), width = m_format.bytesPerSample();
        const size_t frames = size_t(b.size()) / size_t(channels * width);
        m_buf.resize(frames);
        for (size_t i = 0; i < frames; ++i) {
            const char *p = b.constData() + i * size_t(channels * width);
            switch (m_format.sampleFormat()) {
            case QAudioFormat::Float: memcpy(&m_buf[i], p, sizeof(float)); break;
            case QAudioFormat::Int16: m_buf[i] = float(*reinterpret_cast<const qint16 *>(p)) / 32768.f; break;
            case QAudioFormat::Int32: m_buf[i] = float(*reinterpret_cast<const qint32 *>(p)) / 2147483648.f; break;
            case QAudioFormat::UInt8: m_buf[i] = (float(*reinterpret_cast<const quint8 *>(p)) - 128.f) / 128.f; break;
            default: m_buf[i] = 0;
            }
        }
        if (m_cb) m_cb(m_buf.data(), frames);
    }
    QAudioFormat m_format;
    QAudioSource *m_source = nullptr;
    QIODevice *m_io = nullptr;
    std::vector<float> m_buf;
    std::function<void(const float *, size_t)> m_cb;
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
        connect(&m_client, &pxs::oscquery::Client::valueChanged, this, [this](const QString &path, const QJsonArray &v) { m_dirty[path] = v; });
        m_timer.setInterval(33);
        connect(&m_timer, &QTimer::timeout, this, [this] { flush(); });
        m_timer.start();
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
        const auto send = [this, path](const QJsonArray &v) { m_client.write(path, v); };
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
    QString m_controlPath;
    QHash<QString, QTreeWidgetItem *> m_items;
    QHash<QString, QJsonArray> m_dirty;
    QTimer m_timer;
};

class Manager : public QWidget
{
public:
    std::function<void()> changed; // the DMX outputs were edited (the devices say it themselves)

    Manager(dev::Devices &devices, pxs::dmx::Sender &sender) : m_dev(devices), m_sender(sender)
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
        for (const auto &k : kinds) {
            m_rail->addItem(k.name);
            m_stack->addWidget(k.kind == Kind::Dmx ? dmxPage() : listPage(k.kind));
        }
        connect(m_rail, &QListWidget::currentRowChanged, m_stack, &QStackedWidget::setCurrentIndex);
        m_rail->setCurrentRow(1);
        connect(&m_dev, &dev::Devices::changed, this, [this] { for (auto &p : m_pages) refresh(p.first); });
        for (auto &p : m_pages) refresh(p.first);
    }

    QList<pxs::dmx::Output> outputs() const { return m_outputs; }
    void setOutputs(const QList<pxs::dmx::Output> &outputs)
    {
        m_outputs = outputs;
        m_panel->setOutputs(outputs);
        m_dev.setDmxOutputs({outputs.begin(), outputs.end()});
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
            return colon > 0 ? m_dev.addOscQuery(hp.left(colon), hp.mid(colon + 1).toUShort()) : 0;
        }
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
        if (kind == Kind::Audio) return m_dev.removeEndpoint(id);
        const quint64 eid = endpointOf(id);
        m_dev.remove(id);
        if (eid && kind != Kind::Timecode) m_dev.removeEndpoint(eid);
    }
    void editDevice(quint64 id, const std::function<void(pxs::core::device::Device &)> &change)
    {
        if (const auto *d = m_dev.find(id)) { auto copy = *d; change(copy); m_dev.set(copy); }
    }
    void editEndpoint(quint64 id, const std::function<void(pxs::core::device::Endpoint &)> &change)
    {
        if (const auto *e = m_dev.endpoint(id)) { auto copy = *e; change(copy); m_dev.setEndpoint(copy); }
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
            if (kind == Kind::Audio) return editEndpoint(id, [&](auto &e) { e.name = n; });
            editDevice(id, [&](auto &d) { d.name = n; });
            if (const quint64 eid = endpointOf(id); eid && kind != Kind::Timecode) editEndpoint(eid, [&](auto &e) { e.name = n; });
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
        const auto go = [this, eid, path, value] { m_dev.sendTo(eid, path->text(), 'f', value->value()); };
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
        port->addItem(tr("Virtual port of Lookoutix"), QString::fromLatin1(pxs::core::device::kVirtualMidiPort));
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
        auto *log = new QPlainTextEdit;
        log->setReadOnly(true);
        log->setMaximumBlockCount(500);
        v->addWidget(log, 1);
        const QString name = port->currentData().toString();
        QString err;
        if (name != QLatin1String(pxs::core::device::kVirtualMidiPort)) {
            if (auto input = pxs::midi::openInput(name, &err)) {
                QPointer<QPlainTextEdit> target = log;
                const int token = input->listen([target](const uint8_t *msg, size_t len) {
                    InteractionEvent ev;
                    const QString line = pxs::midi::parse(msg, len, ev) ? QStringLiteral("%1 · %2").arg(ev.describe()).arg(ev.value, 0, 'f', 3) : QStringLiteral("status 0x%1").arg(len ? msg[0] : 0, 2, 16, QLatin1Char('0'));
                    if (target) QMetaObject::invokeMethod(target, [target, line] { if (target) target->appendPlainText(line); }, Qt::QueuedConnection);
                });
                connect(page, &QObject::destroyed, [input, token] { input->stop(token); });
            } else log->appendPlainText(err.isEmpty() ? tr("This port cannot be listened to.") : err);
        }
        return page;
    }

    QWidget *timecodePage(quint64 id)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        nameField(form, id, Kind::Timecode);
        auto *source = new QComboBox;
        source->addItem(tr("None"), qulonglong(0));
        const auto *d = m_dev.find(id);
        const quint64 now = d && !d->patches.empty() ? d->patches.front().endpoint : 0;
        for (const auto *e : m_dev.endpoints())
            if (e->kind == Kind::Midi || e->kind == Kind::Audio) source->addItem(QStringLiteral("%1 · %2").arg(e->kind == Kind::Midi ? QStringLiteral("MTC") : QStringLiteral("LTC"), q(e->name)), qulonglong(e->id));
        source->setCurrentIndex(std::max(0, source->findData(qulonglong(now))));
        form->addRow(tr("Read from"), source);
        v->addLayout(form);
        auto *clock = new QLabel(QStringLiteral("--:--:--:--"));
        QFont f = clock->font();
        f.setPointSize(48);
        f.setFamilies({QStringLiteral("Menlo"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
        clock->setFont(f);
        clock->setAlignment(Qt::AlignCenter);
        v->addWidget(clock, 1);
        connect(source, &QComboBox::activated, this, [this, id, source] {
            const quint64 eid = source->currentData().toULongLong();
            editDevice(id, [&](auto &d) { d.patches.clear(); if (eid) d.patches.push_back(Patch{eid, Direction::In}); });
            again(Kind::Timecode);
        });
        const auto *e = m_dev.endpoint(now);
        if (e && e->kind == Kind::Midi && !e->isVirtual()) {
            QString err;
            if (auto input = pxs::midi::openInput(q(e->midiPort), &err)) {
                auto decoder = std::make_shared<mtc::Decoder>();
                QPointer<QLabel> target = clock;
                const int token = input->listen([decoder, target](const uint8_t *msg, size_t len) {
                    if (!decoder->push(msg, len) || !decoder->current()) return;
                    const QString text = decoder->current()->toString();
                    if (target) QMetaObject::invokeMethod(target, [target, text] { if (target) target->setText(text); }, Qt::QueuedConnection);
                });
                connect(page, &QObject::destroyed, [input, token] { input->stop(token); });
            }
        } else if (e && e->kind == Kind::Audio) {
            auto *tap = new AudioTap(q(e->audioDevice), page);
            auto decoder = std::make_shared<ltc::Decoder>(tap->sampleRate());
            tap->setCallback([decoder, clock](const float *samples, size_t n) {
                decoder->push(samples, n);
                if (const auto tc = decoder->take()) clock->setText(tc->toString());
            });
        }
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

    // ---- DMX: the outputs, and the 512 channels of a universe to monitor and to send
    QWidget *dmxPage()
    {
        auto *page = new QSplitter(Qt::Vertical);
        m_panel = new pxs::dmx::OutputsPanel;
        m_panel->setDefaultSourceName(QStringLiteral("Lookoutix"));
        m_panel->setStateSource([this](quint64 id) { return m_sender.state(id); });
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(m_panel);
        auto *bottom = new QWidget;
        auto *v = new QVBoxLayout(bottom);
        m_universe = new QSpinBox;
        m_universe->setRange(1, 63999);
        m_universe->setPrefix(tr("Universe "));
        m_grid = new pxs::dmx::ChannelGrid;
        m_grid->setEditable(true);
        v->addWidget(m_universe);
        v->addWidget(m_grid, 1);
        page->addWidget(scroll);
        page->addWidget(bottom);
        page->setSizes({260, 420});
        m_dev.setDmxSender(&m_sender);
        m_dev.setDmxStateSource([this](quint64 id) { return m_sender.state(id); });
        m_monitor.setOwnSource([this](const pxs::dmx::Frame &f, const QHostAddress &a, quint16 p) { return m_sender.ownsFrame(f, a, p); });
        QNetworkInterface net;
        for (const auto &n : QNetworkInterface::allInterfaces())
            if (!net.isValid() && n.flags().testFlag(QNetworkInterface::IsUp) && n.flags().testFlag(QNetworkInterface::CanMulticast) && !n.flags().testFlag(QNetworkInterface::IsLoopBack)) net = n;
        QString err;
        m_monitor.start(net, &err);
        m_monitor.listenTo(m_universe->value(), &err);
        connect(m_universe, &QSpinBox::valueChanged, this, [this](int u) { QString e; m_monitor.listenTo(u, &e); showDmx(); });
        connect(m_panel, &pxs::dmx::OutputsPanel::outputsChanged, this, [this](const QList<pxs::dmx::Output> &list) {
            m_outputs = list;
            m_dev.setDmxOutputs({list.begin(), list.end()});
            submit();
            if (changed) changed();
        });
        connect(m_grid, &pxs::dmx::ChannelGrid::outputChosen, this, [this](const QVector<int> &channels, int level) {
            auto &lv = m_level[m_universe->value()];
            auto &over = m_over[m_universe->value()];
            if (lv.isEmpty()) { lv = QByteArray(512, 0); over = QBitArray(512); }
            for (int c : channels) { lv[c - 1] = char(level); over.setBit(c - 1); }
            submit();
            showDmx();
        });
        connect(m_grid, &pxs::dmx::ChannelGrid::releaseRequested, this, [this](const QVector<int> &channels) {
            auto &over = m_over[m_universe->value()];
            auto &lv = m_level[m_universe->value()];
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
    void showDmx()
    {
        const int u = m_universe->value();
        const bool sacn = !m_outputs.isEmpty() && m_outputs.front().protocol == pxs::dmx::Protocol::Sacn;
        const int wire = sacn ? u : u - 1;
        pxs::dmx::ChannelGrid::State state;
        state.received = m_monitor.merged(sacn, wire, pxs::dmx::MergeMode::HTP, false);
        state.others = m_monitor.merged(sacn, wire, pxs::dmx::MergeMode::HTP, true);
        state.output = m_level.count(u) ? m_level[u] : QByteArray();
        state.overridden = m_over.count(u) ? m_over[u] : QBitArray(512);
        m_grid->setState(state);
    }

    dev::Devices &m_dev;
    pxs::dmx::Sender &m_sender;
    pxs::dmx::Monitor m_monitor;
    QListWidget *m_rail = nullptr;
    QStackedWidget *m_stack = nullptr;
    std::map<Kind, Page> m_pages;
    QList<pxs::dmx::Output> m_outputs;
    pxs::dmx::OutputsPanel *m_panel = nullptr;
    pxs::dmx::ChannelGrid *m_grid = nullptr;
    QSpinBox *m_universe = nullptr;
    std::map<int, QByteArray> m_level;
    std::map<int, QBitArray> m_over;
};
