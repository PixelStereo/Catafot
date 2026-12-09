// The lists of the device manager: a row says what it is (a dot for its state, its name, then where it is), and an empty list says what to do.
#pragma once
#include <pxs/Theme.h>

#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>

namespace devman::rows {
enum Role { Id = Qt::UserRole, Online = Qt::UserRole + 1, Subtitle = Qt::UserRole + 2, Absent = Qt::UserRole + 3 };

class Delegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(0, 44); }
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect.adjusted(6, 2, -6, -2);
        if (option.state & QStyle::State_Selected) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(option.palette.color(QPalette::Midlight));
            painter->drawRoundedRect(r, 6, 6);
        }
        // The protocol's colour: a bar on the left of the row, full on the selected one
        if (const QColor tint = option.widget ? option.widget->property("protocolColor").value<QColor>() : QColor(); tint.isValid()) {
            QColor bar = tint;
            bar.setAlphaF(option.state & QStyle::State_Selected ? 1.0 : 0.55);
            painter->setPen(Qt::NoPen);
            painter->setBrush(bar);
            painter->drawRoundedRect(QRectF(r.left(), r.top() + 6, 3, r.height() - 12), 1.5, 1.5);
        }
        const bool online = index.data(Online).toBool();
        const QColor ok = pxs::current().ok; // the green the other lists of the family use for a device that is up
        painter->setPen(online ? QPen(ok, 2) : QPen(option.palette.color(QPalette::PlaceholderText), 1.5));
        painter->setBrush(online ? QBrush(ok) : QBrush(Qt::NoBrush));
        painter->drawEllipse(QPointF(r.left() + 12, r.center().y()), 4, 4);
        const int left = r.left() + 26, width = r.right() - left - 4;
        QFont title = option.font;
        title.setBold(true);
        painter->setFont(title);
        painter->setPen(option.palette.color(QPalette::Text));
        painter->drawText(QRect(left, r.top() + 4, width, 18), Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, width));
        QFont sub = option.font;
        sub.setPointSizeF(option.font.pointSizeF() * 0.9);
        const bool absent = index.data(Absent).toBool(); // where it is cannot be found: red italic
        sub.setItalic(absent);
        painter->setFont(sub);
        painter->setPen(absent ? pxs::current().bad : option.palette.color(QPalette::PlaceholderText));
        painter->drawText(QRect(left, r.top() + 22, width, 16), Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(index.data(Subtitle).toString(), Qt::ElideRight, width));
        painter->restore();
    }
};

// A list that says what to do while it is empty
class List : public QListWidget
{
public:
    explicit List(const QString &hint) : m_hint(hint) { setItemDelegate(new Delegate(this)); }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QListWidget::paintEvent(event);
        if (count()) return;
        QPainter painter(viewport());
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(viewport()->rect().adjusted(14, 14, -14, -14), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, m_hint);
    }

private:
    QString m_hint;
};
} // namespace devman::rows
