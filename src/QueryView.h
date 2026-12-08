#pragma once
#include "Aliases.h"
#include "Common.h"

#include <Fields.h>
#include <pxs/Client.h>

#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cmath>
#include <map>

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
