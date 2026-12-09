// A vertical rail of pages, each a tab with its icon over its name, in the colours of the palette. Written to be moved to pxs-qt as it is:
// nothing here knows the application (the icons are functions the application gives, the actions are callbacks).
//  - the page shown is a tab joined to the page beside the rail (its colour, its left corners rounded);
//  - an entry that can be switched off is struck through when it is, and an Alt-click (⌥, or ⌘) switches it without opening it;
//  - a right-click asks the application for a menu; the arrows of the keyboard move through the rail;
//  - a badge (a count at the corner) and a dot (that the entry is doing something) are the application's to set.
#pragma once
#include <pxs/Theme.h>

#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QWidget>
#include <algorithm>
#include <functional>
#include <vector>

namespace devman {

class IconRail : public QWidget
{
public:
    using Icon = std::function<void(QPainter &, const QRectF &)>; // draws in the box with the painter's pen
    struct Item {
        QString name;
        Icon icon;
        bool switchable = false; // an Alt-click can switch it off
        QString tip;             // beyond the name, a line about what it does
        QColor color;            // what tells it from the others (its icon, the tab's bar); none: the accent
    };
    std::function<void(int)> picked;                      // a click or an arrow: show it
    std::function<void(int)> switchRequested;             // Alt-click on one that is switchable
    std::function<void(int, const QPoint &)> menuRequested; // right-click, in global coordinates

    explicit IconRail(QWidget *parent = nullptr) : QWidget(parent)
    {
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setAttribute(Qt::WA_Hover);
        setFixedWidth(kWidth);
    }
    void setItems(std::vector<Item> items)
    {
        m_items = std::move(items);
        m_state.assign(m_items.size(), State());
        updateGeometry();
        update();
    }
    int count() const { return int(m_items.size()); }
    int current() const { return m_current; }
    void setCurrent(int i)
    {
        if (i < 0 || i >= count() || i == m_current) return;
        m_current = i;
        update();
        if (picked) picked(i);
    }
    void setOff(int i, bool off) { if (valid(i) && m_state[size_t(i)].off != off) { m_state[size_t(i)].off = off; update(); } }
    bool off(int i) const { return valid(i) && m_state[size_t(i)].off; }
    void setBadge(int i, int badge) { if (valid(i) && m_state[size_t(i)].badge != badge) { m_state[size_t(i)].badge = badge; update(); } }
    void setActive(int i, bool active) { if (valid(i) && m_state[size_t(i)].active != active) { m_state[size_t(i)].active = active; update(); } }
    QColor accent(int i, const pxs::Palette &pal) const { return m_items[size_t(i)].color.isValid() ? m_items[size_t(i)].color : pal.link; }
    QSize sizeHint() const override { return QSize(kWidth, int(m_items.size()) * kStep + 2 * kMargin); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const pxs::Palette pal = pxs::current();
        p.fillRect(rect(), pal.base);
        p.setPen(QPen(pal.border, 1));
        p.drawLine(width() - 1, 0, width() - 1, height());
        for (int i = 0; i < count(); ++i) {
            const QRectF r = tab(i);
            const State &s = m_state[size_t(i)];
            const bool current = i == m_current, hover = i == m_hover;
            if (current) { // joined to the page: its colour, rounded on the rail's side, open on the page's
                QPainterPath path;
                const double rad = kRadius;
                path.moveTo(r.right() + 1, r.top());
                path.lineTo(r.left() + rad, r.top());
                path.quadTo(r.left(), r.top(), r.left(), r.top() + rad);
                path.lineTo(r.left(), r.bottom() - rad);
                path.quadTo(r.left(), r.bottom(), r.left() + rad, r.bottom());
                path.lineTo(r.right() + 1, r.bottom());
                path.closeSubpath();
                p.setPen(Qt::NoPen);
                p.setBrush(pal.window);
                p.drawPath(path);
                p.setBrush(accent(i, pal));
                p.drawRoundedRect(QRectF(r.left() + 1.5, r.top() + 12, 2.5, r.height() - 24), 1.2, 1.2);
            } else if (hover) {
                p.setPen(Qt::NoPen);
                p.setBrush(pal.alternate);
                p.drawRoundedRect(r.adjusted(0, 0, -4, 0), kRadius, kRadius);
            }
            QColor ink = current ? pal.text : hover ? pal.text : pal.muted;
            if (s.off) ink = pal.placeholder;
            const QRectF box(r.center().x() - 10, r.top() + 9, 20, 20);
            // At rest the icon already leans to its colour, so that the pages are told apart without being opened
            const QColor tint = accent(i, pal);
            const QColor leaning = QColor::fromRgbF(ink.redF() * 0.45 + tint.redF() * 0.55, ink.greenF() * 0.45 + tint.greenF() * 0.55, ink.blueF() * 0.45 + tint.blueF() * 0.55);
            p.setPen(QPen(s.off ? ink : current ? tint : leaning, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            if (m_items[size_t(i)].icon) m_items[size_t(i)].icon(p, box);
            QFont f = font();
            f.setPixelSize(10);
            f.setStrikeOut(s.off);
            p.setFont(f);
            p.setPen(ink);
            p.drawText(QRectF(r.left(), r.top() + 32, r.width(), 14), Qt::AlignHCenter | Qt::AlignVCenter, m_items[size_t(i)].name);
            if (s.off) { // struck through, cut out of the rail so that it reads over the icon
                const QPointF a(box.left() - 3, box.bottom() + 2), b(box.right() + 3, box.top() - 2);
                p.setPen(QPen(current ? pal.window : pal.base, 4.5, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(a, b);
                p.setPen(QPen(pal.bad, 1.8, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(a, b);
            }
            if (s.active && !s.off) { // doing something
                p.setPen(Qt::NoPen);
                p.setBrush(pal.ok);
                p.drawEllipse(QPointF(r.left() + 10, r.top() + 10), 3, 3);
            }
            if (s.badge > 0) {
                const QString t = QString::number(s.badge);
                QFont bf = font();
                bf.setPixelSize(9);
                p.setFont(bf);
                const double w = std::max(15.0, QFontMetricsF(bf).horizontalAdvance(t) + 7);
                const QRectF badge(r.right() - 6 - w, r.top() + 4, w, 14);
                p.setPen(Qt::NoPen);
                p.setBrush(s.off ? pal.button : pal.fill);
                p.drawRoundedRect(badge, 7, 7);
                p.setPen(s.off ? pal.placeholder : pxs::textOnFill(pal));
                p.drawText(badge, Qt::AlignCenter, t);
            }
            if (hasFocus() && current) {
                p.setPen(QPen(pal.link, 1));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(r.adjusted(3, 3, -3, -3), kRadius - 3, kRadius - 3);
            }
        }
    }
    void mousePressEvent(QMouseEvent *e) override
    {
        const int i = at(e->position().toPoint());
        if (i < 0) return;
        if (e->button() == Qt::RightButton) {
            if (menuRequested) menuRequested(i, e->globalPosition().toPoint());
        } else if (e->button() == Qt::LeftButton) {
            if (m_items[size_t(i)].switchable && (e->modifiers() & (Qt::AltModifier | Qt::MetaModifier))) {
                if (switchRequested) switchRequested(i);
            } else {
                setCurrent(i);
            }
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override { hover(at(e->position().toPoint())); }
    void leaveEvent(QEvent *) override { hover(-1); }
    void keyPressEvent(QKeyEvent *e) override
    {
        if (e->key() == Qt::Key_Down || e->key() == Qt::Key_Up) setCurrent(std::clamp(m_current + (e->key() == Qt::Key_Down ? 1 : -1), 0, count() - 1));
        else QWidget::keyPressEvent(e);
    }
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::ToolTip) {
            const int i = at(static_cast<QHelpEvent *>(e)->pos());
            if (i >= 0) {
                const Item &it = m_items[size_t(i)];
                QString text = it.name + (m_state[size_t(i)].off ? tr(" — off") : QString());
                if (!it.tip.isEmpty()) text += QLatin1Char('\n') + it.tip;
                if (it.switchable) text += tr("\n⌥-click (Alt): switch it %1 without leaving this page").arg(m_state[size_t(i)].off ? tr("on") : tr("off"));
                QToolTip::showText(static_cast<QHelpEvent *>(e)->globalPos(), text, this);
            } else {
                QToolTip::hideText();
            }
            return true;
        }
        return QWidget::event(e);
    }

private:
    static constexpr int kWidth = 84, kStep = 62, kMargin = 8, kRadius = 12;
    struct State { bool off = false, active = false; int badge = 0; };
    bool valid(int i) const { return i >= 0 && i < count(); }
    QRectF tab(int i) const { return QRectF(kMargin / 2.0, kMargin + i * kStep, kWidth - kMargin / 2.0 - 1, kStep - 4); }
    int at(const QPoint &pos) const
    {
        for (int i = 0; i < count(); ++i)
            if (tab(i).contains(pos)) return i;
        return -1;
    }
    void hover(int i) { if (i != m_hover) { m_hover = i; update(); } }

    std::vector<Item> m_items;
    std::vector<State> m_state;
    int m_current = -1, m_hover = -1;
};

} // namespace devman
