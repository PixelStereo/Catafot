// The Timeline page: the timelines of the project in the column on the left (each with its length and its tracks, a dot when it plays), and
// the selected one on the right, with its tracks under it. Each is a Timeline (Timeline.h) of its own, with its own transport.
#pragma once
#include <pxs/devicemanager/RowList.h>
#include <pxs/devicemanager/SideFrame.h>
#include "Timeline.h"

#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <functional>
#include <vector>

class Timelines : public QWidget
{
public:
    std::function<void()> changed; // what is to be saved
    // The DMX of every timeline goes through the same layer of the host
    std::function<void(int universe, int channel, int value)> dmx;
    std::function<void()> dmxDone;
    std::function<void(int universe, int channel)> dmxRelease;

    explicit Timelines(pxs::devicemanager::Context &context) : m_context(context)
    {
        auto *right = new QWidget;
        auto *v = new QVBoxLayout(right);
        v->setContentsMargins(0, 0, 0, 0);
        auto *named = new QHBoxLayout;
        m_name = new QLineEdit;
        m_name->setObjectName(QStringLiteral("name"));
        m_name->setPlaceholderText(tr("Name"));
        named->addWidget(new QLabel(tr("Name")));
        named->addWidget(m_name, 1);
        m_header = new QWidget;
        auto *h = new QHBoxLayout(m_header);
        h->setContentsMargins(0, 0, 0, 0);
        h->addLayout(named);
        m_stack = new QStackedWidget;
        m_none = new QLabel(tr("No timeline selected."));
        m_none->setEnabled(false);
        v->addWidget(m_header);
        v->addWidget(m_stack, 1);
        v->addWidget(m_none);
        v->addStretch(0);

        auto *column = pxs::devicemanager::sideFrame(this, right);
        m_list = new pxs::devicemanager::rows::List(tr("No timeline yet.\nPress + to make one: tracks of MIDI, OSC or DMX over time."));
        m_list->setObjectName(QStringLiteral("timelines"));
        auto *add = new QPushButton(QStringLiteral("+"));
        add->setObjectName(QStringLiteral("add"));
        m_remove = new QPushButton(QStringLiteral("−"));
        m_remove->setObjectName(QStringLiteral("remove"));
        auto *buttons = new QHBoxLayout;
        buttons->addWidget(add);
        buttons->addWidget(m_remove);
        column->addWidget(m_list, 1);
        column->addLayout(buttons);

        connect(add, &QPushButton::clicked, this, [this] { addOne(); if (changed) changed(); });
        connect(m_remove, &QPushButton::clicked, this, [this] { removeCurrent(); });
        connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) { show(row); });
        connect(m_name, &QLineEdit::editingFinished, this, [this] {
            Timeline *t = current();
            const QString name = m_name->text().trimmed();
            if (!t) return;
            if (name.isEmpty()) return m_name->setText(t->name());
            if (name != t->name()) t->setName(name);
        });
        auto *looking = new QTimer(this); // a timeline that plays, a track added: the rows follow
        connect(looking, &QTimer::timeout, this, [this] { if (isVisible()) refreshRows(); });
        looking->start(300);
        show(-1);
    }

    int count() const { return int(m_items.size()); }
    // The selected timeline (null when there is none)
    Timeline *current() const
    {
        const int row = m_list->currentRow();
        return row >= 0 && row < count() ? m_items[size_t(row)] : nullptr;
    }
    Timeline *at(int i) const { return i >= 0 && i < count() ? m_items[size_t(i)] : nullptr; }
    int trackCount() const
    {
        int n = 0;
        for (const Timeline *t : m_items) n += t->trackCount();
        return n;
    }
    Timeline *addOne()
    {
        auto *t = make();
        t->setName(tr("Timeline %1").arg(nextNumber()));
        m_items.push_back(t);
        m_stack->addWidget(t);
        refreshRows();
        m_list->setCurrentRow(count() - 1);
        return t;
    }

    // Each timeline as it saves itself; the project of before the timelines were many has the one, under "timeline"
    QJsonArray toJson() const
    {
        QJsonArray all;
        for (const Timeline *t : m_items) all.append(t->toJson());
        return all;
    }
    void fromJson(const QJsonObject &project)
    {
        QJsonArray all = project.value("timelines").toArray();
        if (all.isEmpty() && !project.value("timeline").toObject().isEmpty()) all.append(project.value("timeline").toObject());
        setAll(all);
    }
    void setAll(const QJsonArray &all)
    {
        const int keep = std::max(0, m_list->currentRow());
        while (count() > all.size()) drop(count() - 1);
        for (int i = 0; i < all.size(); ++i) {
            if (i >= count()) {
                auto *t = make();
                m_items.push_back(t);
                m_stack->addWidget(t);
            }
            m_items[size_t(i)]->fromJson(all[i].toObject());
        }
        refreshRows();
        if (count()) m_list->setCurrentRow(std::min(keep, count() - 1));
        show(m_list->currentRow());
    }

private:
    Timeline *make()
    {
        auto *t = new Timeline(m_context);
        t->dmx = [this](int u, int c, int v) { if (dmx) dmx(u, c, v); };
        t->dmxRelease = [this](int u, int c) { if (dmxRelease) dmxRelease(u, c); };
        t->dmxDone = [this] { if (dmxDone) dmxDone(); };
        t->changed = [this] {
            refreshRows();
            if (changed) changed();
        };
        return t;
    }
    int nextNumber() const
    {
        int n = count() + 1;
        for (;;) {
            bool taken = false;
            for (const Timeline *t : m_items) taken = taken || t->name() == tr("Timeline %1").arg(n);
            if (!taken) return n;
            ++n;
        }
    }
    void drop(int row)
    {
        Timeline *t = m_items[size_t(row)];
        m_items.erase(m_items.begin() + row);
        t->stop(); // what it holds of the DMX is let go
        m_stack->removeWidget(t);
        delete t;
    }
    void removeCurrent()
    {
        const int row = m_list->currentRow();
        if (row < 0 || row >= count()) return;
        drop(row);
        refreshRows();
        if (count()) m_list->setCurrentRow(std::min(row, count() - 1));
        show(m_list->currentRow());
        if (changed) changed();
    }
    void show(int row)
    {
        const bool any = row >= 0 && row < count();
        m_header->setVisible(any);
        m_stack->setVisible(any);
        m_none->setVisible(!any);
        m_remove->setEnabled(any);
        if (!any) return;
        m_stack->setCurrentWidget(m_items[size_t(row)]);
        if (!m_name->hasFocus()) m_name->setText(m_items[size_t(row)]->name());
    }
    // A row says the timeline, then its length and its tracks; its dot is green while it plays
    void refreshRows()
    {
        const int row = m_list->currentRow();
        const QSignalBlocker block(m_list);
        if (m_list->count() != count()) {
            m_list->clear();
            for (int i = 0; i < count(); ++i) new QListWidgetItem(m_list);
        }
        for (int i = 0; i < count(); ++i) {
            const Timeline *t = m_items[size_t(i)];
            QListWidgetItem *item = m_list->item(i);
            item->setText(t->name());
            item->setData(pxs::devicemanager::rows::Online, t->animation().state == AnimState::Playing);
            item->setData(pxs::devicemanager::rows::Subtitle,
                          tr("%1 · %n track(s)", nullptr, t->trackCount()).arg(QLocale().toString(t->animation().duration, 'f', 2) + QStringLiteral(" s")));
        }
        if (row >= 0 && row < count()) m_list->setCurrentRow(row);
        if (!m_name->hasFocus() && current()) m_name->setText(current()->name());
    }

    pxs::devicemanager::Context &m_context;
    std::vector<Timeline *> m_items;
    QListWidget *m_list = nullptr;
    QStackedWidget *m_stack = nullptr;
    QLineEdit *m_name = nullptr;
    QWidget *m_header = nullptr;
    QLabel *m_none = nullptr;
    QPushButton *m_remove = nullptr;
};
