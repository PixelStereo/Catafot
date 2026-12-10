#include "LogPanel.h"

#include <pxs/Theme.h>

#include <QCheckBox>
#include <QFrame>

#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QScrollBar>
#include <QTableView>
#include <QVBoxLayout>

LogPanel::LogPanel(QWidget *parent, EventLog *log) : QWidget(parent), m_log(log ? log : &EventLog::instance())
{
    // The table fills the page; what filters it, and what it says of itself, is the column beside it (side())
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_side = new QWidget(this);
    auto *filters = new QVBoxLayout(m_side);
    filters->setContentsMargins(0, 0, 0, 0);
    m_protocols = {{QStringLiteral("OSC"), {EventLog::OscIn, EventLog::OscOut}, nullptr},
                   {QStringLiteral("MIDI"), {EventLog::MidiIn, EventLog::MidiOut}, nullptr},
                   {QStringLiteral("DMX"), {EventLog::DmxIn}, nullptr},
                   {QStringLiteral("TIMECODE"), {EventLog::TimecodeIn}, nullptr},
                   {QStringLiteral("KEYBOARD"), {EventLog::Keyboard}, nullptr}};
    for (size_t i = 0; i < m_protocols.size(); ++i) {
        Protocol &p = m_protocols[i];
        p.button = new QPushButton(p.name + QStringLiteral("  ▾"), m_side);
        p.button->setObjectName(QStringLiteral("filter") + p.name);
        p.button->setToolTip(QStringLiteral("What of %1 is shown (hidden: not even recorded)").arg(p.name));
        connect(p.button, &QPushButton::clicked, this, [this, i] { openFilter(i); });
        showState(p);
        filters->addWidget(p.button);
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


// Outlined in the protocol's colour while something of it is shown
void LogPanel::showState(const Protocol &p)
{
    bool on = false;
    for (const int c : p.channels) on = on || m_log->wants(c);
    p.button->setStyleSheet(QStringLiteral("QPushButton { background:transparent; border:1px solid %1; border-radius:6px; padding:4px 10px; }")
                                .arg(on ? LogModel::channelColor(p.channels.front()).name() : pxs::current().border.name()));
}

void LogPanel::openFilter(size_t protocol)
{
    const Protocol &p = m_protocols[protocol];
    auto *popup = new QFrame(p.button, Qt::Popup);
    popup->setObjectName(QStringLiteral("filterPopup"));
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->setFrameShape(QFrame::StyledPanel);
    auto *column = new QVBoxLayout(popup);
    const bool both = p.channels.size() > 1;
    for (size_t k = 0; k < p.channels.size(); ++k) {
        const int c = p.channels[k];
        auto *box = new QCheckBox(!both ? QStringLiteral("Show") : k == 0 ? QStringLiteral("In") : QStringLiteral("Out"));
        box->setChecked(m_log->wants(c));
        column->addWidget(box);
        connect(box, &QCheckBox::toggled, popup, [this, c, protocol](bool on) {
            m_log->setWanted(c, on);
            showState(m_protocols[protocol]);
        });
    }
    const int first = p.channels.front();
    const QStringList names = devices ? devices(first) : QStringList();
    if (!names.isEmpty()) {
        auto *line = new QFrame;
        line->setFrameShape(QFrame::HLine);
        column->addWidget(line);
        for (const QString &name : names + QStringList{QString()}) {
            auto *box = new QCheckBox(name.isEmpty() ? QStringLiteral("Others") : name);
            box->setObjectName(QStringLiteral("filterDevice"));
            box->setChecked(m_log->sourceWanted(first, name));
            column->addWidget(box);
            connect(box, &QCheckBox::toggled, popup, [this, first, name](bool on) { m_log->setSourceWanted(first, name, on); });
        }
    }
    popup->adjustSize();
    popup->move(p.button->mapToGlobal(QPoint(0, p.button->height())));
    popup->show();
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
