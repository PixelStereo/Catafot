#include "LogPanel.h"

#include <pxs/Theme.h>

#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QScrollBar>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

LogPanel::LogPanel(QWidget *parent, EventLog *log) : QWidget(parent), m_log(log ? log : &EventLog::instance())
{
    // The table fills the page; what filters it, and what it says of itself, is the column beside it (side())
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_side = new QWidget(this);
    auto *filters = new QVBoxLayout(m_side);
    filters->setContentsMargins(0, 0, 0, 0);
    for (int c = 0; c < EventLog::ChannelCount; ++c) {
        const QString channel = EventLog::channelName(c);
        auto *button = new QToolButton(m_side);
        button->setText(channel);
        button->setCheckable(true);
        button->setChecked(m_log->wants(c));
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        // A channel shown is lit in its colour
        button->setStyleSheet(QStringLiteral("QToolButton:checked { background:%1; color:%2; border-color:%1; }")
                                  .arg(LogModel::channelColor(c).name(), pxs::current().dark.name()));
        button->setToolTip(QStringLiteral("Show or hide %1 events (hidden: not even recorded)").arg(channel));
        connect(button, &QToolButton::toggled, this, [this, c](bool on) { m_log->setWanted(c, on); });
        m_filters.insert(channel, button);
        filters->addWidget(button);
    }
    auto *clear = new QPushButton(QStringLiteral("Clear"), m_side);
    filters->addWidget(clear);
    m_status = new QLabel(m_side);
    m_status->setWordWrap(true);
    filters->addWidget(m_status);

    m_model = new LogModel(this);
    m_view = new QTableView(this);
    m_view->setModel(m_model);
    m_view->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_view->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_view->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_view->verticalHeader()->hide();
    m_view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed); // no row measured: rows stay cheap
    m_view->verticalHeader()->setDefaultSectionSize(m_view->fontMetrics().height() + 4);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setAlternatingRowColors(true);
    m_view->setWordWrap(false);
    layout->addWidget(m_view, 1);
    connect(clear, &QPushButton::clicked, this, [this] {
        m_log->clear();
        refresh();
    });

    // 10 times a second at most, and only when the ring changed
    m_timer.setInterval(100);
    connect(&m_timer, &QTimer::timeout, this, &LogPanel::refresh);
    m_timer.start();
}


void LogPanel::refresh()
{
    const quint64 g = m_log->generation();
    if (g == m_seen) return;
    m_seen = g;
    QScrollBar *bar = m_view->verticalScrollBar();
    const bool atEnd = bar->value() >= bar->maximum() - 2; // following the end (or nothing to scroll yet)
    const bool added = m_model->update(m_log->entries());
    if (added && atEnd) m_view->scrollToBottom();
    const EventLog::Counters c = m_log->counters();
    QStringList info;
    if (c.discarded) info << QStringLiteral("%1 over the rate, not kept").arg(c.discarded);
    if (c.overwritten) info << QStringLiteral("%1 older lines out").arg(c.overwritten);
    m_status->setText(info.join(QStringLiteral(" · ")));
    m_status->setToolTip(QStringLiteral("%1 events received").arg(c.received));
}
