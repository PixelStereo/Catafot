#include "OscQueryView.h"

#include <pxs/NodeEditor.h>
#include <pxs/RemoteSource.h>

#include <QHeaderView>
#include <QJsonDocument>
#include <functional>

namespace devman {

class OscQueryView::Source final : public pxs::controls::ParameterSource
{
public:
    Source(OscQueryView &view, Context &context) : remote(&view.m_client), m_view(view), m_context(context) {}
    bool info(quint64 s, const QString &p, pxs::controls::ParamInfo *out) const override { return remote.info(s, p, out); }
    QJsonValue value(quint64 s, const QString &p) const override { return remote.value(s, p); }
    quint64 received(quint64 s, const QString &p) const override { return remote.received(s, p); }
    bool setNumber(quint64 s, const QString &p, double v) override { return told(remote.setNumber(s, p, v), p, QJsonArray{v}); }
    bool setJson(quint64 s, const QString &p, const QJsonValue &v) override { return told(remote.setJson(s, p, v), p, QJsonArray{v}); }
    bool told(bool ok, const QString &path, const QJsonArray &v)
    {
        if (ok && m_context.remoteWrote) m_context.remoteWrote(m_view.m_label, path, v);
        return ok;
    }
    pxs::oscquery::RemoteSource remote;

private:
    OscQueryView &m_view;
    Context &m_context;
};

static QString shown(const QJsonArray &v) { return v.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); }

OscQueryView::OscQueryView(Context &context, const QString &host, quint16 port, QWidget *parent)
    : QWidget(parent), m_source(std::make_unique<Source>(*this, context)), m_label(QStringLiteral("%1:%2").arg(host).arg(port))
{
    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    m_search = new QLineEdit;
    m_search->setObjectName(QStringLiteral("search"));
    m_search->setPlaceholderText(tr("Search addresses"));
    m_search->setClearButtonEnabled(true);
    m_tree = new QTreeWidget;
    m_tree->setHeaderLabels({tr("Address"), tr("Type"), tr("Value")});
    m_tree->setUniformRowHeights(true);
    m_tree->setMinimumHeight(220);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->setColumnWidth(1, 110);
    m_tree->setColumnWidth(2, 170);
    m_bar = new QVBoxLayout;
    m_bar->setContentsMargins(0, 0, 0, 0);
    l->addWidget(m_search);
    l->addWidget(m_tree, 1);
    l->addLayout(m_bar);

    connect(m_search, &QLineEdit::textChanged, this, [this] { filter(); });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *i) {
        showControl(i ? i->data(0, Qt::UserRole).toString() : QString());
    });
    connect(&m_client, &pxs::oscquery::Client::ready, this, [this] { fill(); });
    connect(&m_client, &pxs::oscquery::Client::treeChanged, this, [this] { fill(); });
    connect(&m_client, &pxs::oscquery::Client::failed, this, [this](const QString &why) {
        showControl(QString());
        m_items.clear();
        const QSignalBlocker block(m_tree);
        m_tree->clear();
        m_tree->addTopLevelItem(new QTreeWidgetItem(QStringList{why}));
    });
    connect(&m_client, &pxs::oscquery::Client::valueChanged, this, [this, &context](const QString &path, const QJsonArray &v) {
        m_dirty[path] = v;
        if (context.remoteReceived) context.remoteReceived(m_label, path, v);
    });
    m_timer.setInterval(33);
    connect(&m_timer, &QTimer::timeout, this, [this] { flush(); });
    m_timer.start();
    m_client.open(host, port);
}

OscQueryView::~OscQueryView()
{
    delete m_control; // before the source and the client it reads
    m_client.disconnect(this);
}

void OscQueryView::fill()
{
    // A tree that changed keeps the selection and its control
    const QString selected = m_controlPath;
    showControl(QString());
    {
        const QSignalBlocker block(m_tree);
        m_tree->clear();
        m_items.clear();
        add(m_client.tree().root(), m_tree->invisibleRootItem());
        m_tree->expandAll();
    }
    filter();
    if (!selected.isEmpty()) select(selected);
}

void OscQueryView::add(const pxs::oscquery::RemoteNode &node, QTreeWidgetItem *parent)
{
    for (const auto &[name, child] : node.children) {
        auto *item = new QTreeWidgetItem(parent, {name, child.type + (child.access == 2 ? tr(" (write only)") : QString()), shown(child.value)});
        item->setData(0, Qt::UserRole, child.path);
        item->setToolTip(0, child.description);
        if (child.isLeaf()) m_items[child.path] = item;
        if (child.isLeaf() && child.kind != QLatin1String("action") && (child.access & 1)) m_client.listen(child.path); // the client follows 256 at most
        add(child, item);
    }
}

bool OscQueryView::select(const QString &path)
{
    QTreeWidgetItem *item = m_items.value(path);
    if (!item) return false;
    m_tree->setCurrentItem(item);
    showControl(path);
    return true;
}

void OscQueryView::filter()
{
    const QString needle = m_search->text().trimmed();
    std::function<bool(QTreeWidgetItem *)> visible = [&](QTreeWidgetItem *i) {
        bool any = needle.isEmpty() || i->data(0, Qt::UserRole).toString().contains(needle, Qt::CaseInsensitive);
        for (int c = 0; c < i->childCount(); ++c) any |= visible(i->child(c));
        i->setHidden(!any);
        return any;
    };
    for (int c = 0; c < m_tree->topLevelItemCount(); ++c) visible(m_tree->topLevelItem(c));
}

void OscQueryView::flush()
{
    for (auto it = m_dirty.constBegin(); it != m_dirty.constEnd(); ++it) {
        if (auto *item = m_items.value(it.key())) item->setText(2, shown(it.value()));
        // A color's channels are told one by one, at their own addresses
        if (!m_control) continue;
        const QString bound = m_control->bound();
        if (it.key() == m_controlPath || (!bound.isEmpty() && (it.key() == bound || it.key().startsWith(bound + QLatin1Char('/'))))) m_control->refresh();
    }
    m_dirty.clear();
}

void OscQueryView::showControl(const QString &path)
{
    if (path == m_controlPath && m_control) return;
    if (m_control) {
        m_control->hide();
        m_control->deleteLater();
        m_control = nullptr;
    }
    m_controlPath.clear();
    const auto *node = path.isEmpty() ? nullptr : m_client.tree().find(path);
    if (!node || !node->isLeaf()) return;
    m_controlPath = path;
    std::function<void(const QJsonArray &)> write;
    if (node->access & 2)
        write = [this, path](const QJsonArray &v) { m_source->told(m_client.write(path, v), path, v); };
    const auto read = [this, path] {
        const auto *now = m_client.tree().find(path);
        return now ? now->value : QJsonArray();
    };
    m_control = new pxs::remoteview::NodeEditor(*m_source, *node, read, write);
    m_bar->addWidget(m_control);
}

} // namespace devman
