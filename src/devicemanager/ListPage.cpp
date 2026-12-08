#include "ListPage.h"

#include "RowList.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <string>

namespace devman {

ListPage::ListPage(Context &context, const QString &emptyHint, QWidget *parent) : QWidget(parent), m_context(context)
{
    auto *h = new QHBoxLayout(this);
    auto *left = new QWidget;
    auto *lv = new QVBoxLayout(left);
    lv->setContentsMargins(0, 0, 0, 0);
    m_list = new rows::List(emptyHint);
    auto *add = new QPushButton(QStringLiteral("+"));
    add->setObjectName(QStringLiteral("add"));
    m_remove = new QPushButton(QStringLiteral("−"));
    m_remove->setObjectName(QStringLiteral("remove"));
    m_remove->setEnabled(false);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(m_remove);
    lv->addWidget(m_list, 1);
    lv->addLayout(buttons);
    left->setFixedWidth(230);
    auto *holder = new QWidget;
    m_inspector = new QVBoxLayout(holder);
    m_inspector->setContentsMargins(0, 0, 0, 0);
    h->addWidget(left);
    h->addWidget(holder, 1);

    connect(add, &QPushButton::clicked, this, [this] { this->add(); });
    connect(m_remove, &QPushButton::clicked, this, [this] { removeCurrent(); });
    connect(m_list, &QListWidget::currentItemChanged, this, [this] { remake(); });
    connect(&m_context.devices, &dev::Devices::changed, this, [this] { refresh(); });
    connect(&m_context.history, &History::restored, this, [this] {
        QTimer::singleShot(0, this, [this] { refresh(); remake(); });
    });
    // Ports that are plugged in or pulled out are not told: looked for while the page is on screen
    auto *looking = new QTimer(this);
    connect(looking, &QTimer::timeout, this, [this] { if (isVisible()) refresh(); });
    looking->start(1000);
}

void ListPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    refresh();
}

quint64 ListPage::current() const
{
    const auto *item = m_list->currentItem();
    return item ? item->data(rows::Id).toULongLong() : 0;
}

void ListPage::select(quint64 id)
{
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->data(rows::Id).toULongLong() == id) m_list->setCurrentRow(i);
}

void ListPage::add()
{
    const quint64 id = create();
    refresh();
    if (id) select(id);
}

void ListPage::removeCurrent()
{
    const quint64 id = current();
    if (!id || !removable(id)) return;
    destroy(id);
    refresh();
}

void ListPage::refresh()
{
    const std::vector<Row> now = list();
    if (!(now == m_rows) || m_list->count() != int(now.size())) {
        m_rows = now;
        const quint64 selected = current();
        const QSignalBlocker block(m_list);
        m_list->clear();
        for (const Row &row : now) {
            auto *item = new QListWidgetItem(row.name, m_list);
            item->setData(rows::Id, qulonglong(row.id));
            item->setData(rows::Online, row.online);
            item->setData(rows::Subtitle, row.subtitle);
            item->setData(rows::Absent, row.absent);
            if (row.id == selected) m_list->setCurrentItem(item);
        }
    }
    const quint64 id = current();
    m_remove->setEnabled(id && removable(id));
    if (id != m_shown || (id && signature(id) != m_signature)) remake();
}

void ListPage::remake()
{
    if (m_page) {
        for (QObject *o : m_page->findChildren<QObject *>()) o->blockSignals(true);
        m_page->hide();
        m_page->deleteLater();
        m_page = nullptr;
    }
    m_shown = current();
    m_remove->setEnabled(m_shown && removable(m_shown));
    if (!m_shown) return;
    m_signature = signature(m_shown);
    QWidget *content = inspect(m_shown);
    if (!content) return;
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(content);
    m_page = scroll;
    m_inspector->addWidget(scroll);
}

QLineEdit *ListPage::nameField(QFormLayout *form, std::function<QString()> name, std::function<void(const QString &)> rename)
{
    auto *field = new QLineEdit(name());
    field->setObjectName(QStringLiteral("name"));
    connect(field, &QLineEdit::editingFinished, this, [field, name, rename] {
        const QString typed = field->text().trimmed();
        if (typed.isEmpty()) return field->setText(name());
        if (typed != name()) rename(typed);
    });
    connect(&m_context.devices, &dev::Devices::changed, field, [field, name] {
        if (!field->hasFocus() || !field->isModified()) field->setText(name());
    });
    form->addRow(tr("Name"), field);
    return field;
}

void ListPage::stateRow(QFormLayout *form, quint64 device)
{
    auto *state = new QLabel(m_context.devices.status(device));
    state->setObjectName(QStringLiteral("state"));
    connect(&m_context.devices, &dev::Devices::changed, state, [this, state, device] { state->setText(m_context.devices.status(device)); });
    form->addRow(tr("State"), state);
}

std::vector<ListPage::Row> ListPage::deviceRows(Kind kind, const std::function<QString(const Device &, bool &absent)> &subtitle) const
{
    std::vector<Row> out;
    for (const Device *d : m_context.devices.all()) {
        if (d->kind != kind) continue;
        bool online = m_context.devices.online(d->id); // which looks at the first output only
        for (const Patch &p : d->patches) online = online || m_context.devices.patchOnline(p);
        bool absent = false;
        const QString where = subtitle(*d, absent);
        out.push_back({d->id, qs(d->name), where, online, absent});
    }
    return out;
}

void ListPage::renameDevice(quint64 id, const QString &name)
{
    const Device *d = m_context.devices.find(id);
    if (!d) return;
    m_context.history.edit(tr("Rename"), [&] {
        Device copy = *d;
        const std::string was = copy.name;
        copy.name = ss(name);
        if (!m_context.devices.set(copy)) return;
        const Device *now = m_context.devices.find(id);
        std::vector<Patch> patches = now->patches;
        for (const Patch &p : patches) {
            const Endpoint *e = m_context.devices.endpoint(p.endpoint);
            if (!e || !e->isVirtual() || e->name != was || ports::users(m_context.devices, e->id).size() != 1) continue;
            Endpoint renamed = *e;
            renamed.name = m_context.devices.find(id)->name;
            if (!ports::find(m_context.devices, renamed)) m_context.devices.setEndpoint(renamed);
        }
    });
}

} // namespace devman
