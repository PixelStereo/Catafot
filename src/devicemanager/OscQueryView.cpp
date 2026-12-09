#include "OscQueryView.h"

#include <pxs/NodeEditor.h>
#include <pxs/RemoteSource.h>

#include <QCoreApplication>
#include <QEvent>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QWheelEvent>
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
    m_tree->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel); // rows can be tall: a colour, a pad
    m_tree->setMinimumHeight(220);
    m_tree->header()->setStretchLastSection(true);
    m_tree->setColumnWidth(0, 180);
    m_tree->setColumnWidth(1, 60);
    l->addWidget(m_search);
    l->addWidget(m_tree, 1);

    connect(m_search, &QLineEdit::textChanged, this, [this] { filter(); });
    connect(&m_client, &pxs::oscquery::Client::ready, this, [this] { fill(); });
    connect(&m_client, &pxs::oscquery::Client::treeChanged, this, [this] { fill(); });
    connect(&m_client, &pxs::oscquery::Client::failed, this, [this](const QString &why) {
        m_items.clear();
        m_editors.clear();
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
    m_client.disconnect(this);
    delete m_tree; // its widgets, before the source and the client they read
}

void OscQueryView::fill()
{
    // A tree that changed keeps the selection and where it was scrolled to
    const QString selected = m_tree->currentItem() ? m_tree->currentItem()->data(0, Qt::UserRole).toString() : QString();
    const int scrolled = m_tree->verticalScrollBar()->value();
    m_tree->clear();
    m_items.clear();
    m_editors.clear();
    add(m_client.tree().root(), m_tree->invisibleRootItem());
    m_tree->expandAll();
    filter();
    if (auto *item = m_items.value(selected)) m_tree->setCurrentItem(item);
    furnish();
    m_tree->verticalScrollBar()->setValue(scrolled);
}

void OscQueryView::add(const pxs::oscquery::RemoteNode &node, QTreeWidgetItem *parent)
{
    for (const auto &[name, child] : node.children) {
        auto *item = new QTreeWidgetItem(parent, {name, child.type + (child.access == 2 ? tr(" (write only)") : QString()), shown(child.value)});
        item->setData(0, Qt::UserRole, child.path);
        item->setToolTip(0, child.description);
        m_items[child.path] = item;
        if (child.isLeaf() && child.kind != QLatin1String("action") && (child.access & 1)) m_client.listen(child.path); // the client follows 256 at most
        add(child, item);
    }
}

bool OscQueryView::select(const QString &path)
{
    QTreeWidgetItem *item = m_items.value(path);
    if (!item) return false;
    m_tree->setCurrentItem(item);
    m_tree->scrollToItem(item);
    furnish(item);
    return true;
}

QWidget *OscQueryView::editorAt(const QString &path) const { return m_editors.value(path); }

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
    for (auto it = m_dirty.constBegin(); it != m_dirty.constEnd(); ++it)
        if (auto *item = m_items.value(it.key()); item && !m_editors.contains(it.key())) item->setText(2, shown(it.value()));
    for (auto e = m_editors.constBegin(); e != m_editors.constEnd() && !m_dirty.isEmpty(); ++e) {
        if (!e.value()) continue;
        // A color's channels are told one by one, at their own addresses
        const QString bound = e.value()->bound();
        bool changed = m_dirty.contains(e.key());
        for (auto it = m_dirty.constBegin(); !changed && !bound.isEmpty() && it != m_dirty.constEnd(); ++it)
            changed = it.key() == bound || it.key().startsWith(bound + QLatin1Char('/'));
        if (changed) e.value()->refresh();
    }
    m_dirty.clear();
    furnish();
}

void OscQueryView::furnish()
{
    if (!isVisible()) return;
    const int bottom = m_tree->viewport()->height();
    for (auto *item = m_tree->itemAt(0, 0); item && m_tree->visualItemRect(item).top() < bottom; item = m_tree->itemBelow(item)) furnish(item);
}

// A colour published one node for each channel
static bool channel(const pxs::oscquery::RemoteNode &node)
{
    return node.isLeaf() && node.extendedType.value(0).startsWith(QLatin1String("color.rgb."));
}

void OscQueryView::furnish(QTreeWidgetItem *item)
{
    const QString row = item->data(0, Qt::UserRole).toString();
    if (m_editors.contains(row)) return;
    const auto *node = m_client.tree().find(row);
    if (!node) return;
    // Such a colour is one picker, in the row above its channels, which keep their numbers
    if (channel(*node) && item->parent()) return;
    if (!node->isLeaf()) {
        const pxs::oscquery::RemoteNode *first = nullptr;
        for (const auto &[name, child] : node->children)
            if (!first && channel(child)) first = &child;
        node = first;
    }
    if (!node) return;
    const QString path = node->path;
    std::function<void(const QJsonArray &)> write;
    if (node->access & 2)
        write = [this, path](const QJsonArray &v) { m_source->told(m_client.write(path, v), path, v); };
    const auto read = [this, path] {
        const auto *now = m_client.tree().find(path);
        return now ? now->value : QJsonArray();
    };
    auto *editor = new pxs::remoteview::NodeEditor(*m_source, *node, read, write);
    // The row is already named: the editor's own name, its first label, is not repeated
    auto *name = editor->findChild<QLabel *>(QString(), Qt::FindDirectChildrenOnly);
    if (!name)
        if (auto *inner = editor->findChild<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) name = inner->findChild<QLabel *>(QString(), Qt::FindDirectChildrenOnly);
    if (name) name->hide();
    for (auto *text : editor->findChildren<QPlainTextEdit *>()) text->setFixedHeight(text->fontMetrics().lineSpacing() * 2 + 12);
    // The wheel scrolls the tree: it does not move a value passing under it
    editor->installEventFilter(this);
    for (auto *w : editor->findChildren<QWidget *>())
        if (w->window() == editor->window()) w->installEventFilter(this); // not those of a menu's list
    m_editors.insert(row, editor);
    item->setText(2, QString());
    m_tree->setItemWidget(item, 2, editor);
}

bool OscQueryView::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::Wheel) return QWidget::eventFilter(watched, event);
    const auto *wheel = static_cast<QWheelEvent *>(event);
    QWidget *view = m_tree->viewport();
    QWheelEvent copy(view->mapFromGlobal(wheel->globalPosition()), wheel->globalPosition(), wheel->pixelDelta(), wheel->angleDelta(),
                     wheel->buttons(), wheel->modifiers(), wheel->phase(), wheel->inverted(), wheel->source());
    QCoreApplication::sendEvent(view, &copy);
    event->accept();
    return true;
}

} // namespace devman
