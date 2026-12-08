// What is not there is written in red italic, wherever it is named: a line of a list, a choice, a box.
#pragma once
#include <pxs/Theme.h>

#include <QApplication>
#include <QBrush>
#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QStyledItemDelegate>

#include <algorithm>

namespace devman::absent {
inline QString style(const char *widget)
{
    return QStringLiteral("%1 { color: %2; font-style: italic; }").arg(QLatin1String(widget), pxs::current().bad.name());
}

inline void mark(QCheckBox *box) { box->setStyleSheet(style("QCheckBox")); }

// The lines of a list as high as the others of the application
class Lines : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QSize size = QStyledItemDelegate::sizeHint(option, index);
        return QSize(size.width() + 12, std::max(size.height(), 24));
    }
};

constexpr int kGone = Qt::UserRole + 40; // set on the lines of a choice that are not there

// One line of a choice. follow() makes the closed choice look like the line chosen
inline void mark(QComboBox *combo, int index)
{
    QFont italic = combo->font();
    italic.setItalic(true);
    combo->setItemData(index, true, kGone);
    combo->setItemData(index, QBrush(pxs::current().bad), Qt::ForegroundRole);
    combo->setItemData(index, italic, Qt::FontRole);
}

inline void follow(QComboBox *combo)
{
    const auto apply = [combo] {
        const bool gone = combo->currentData(kGone).toBool();
        if (gone) // the style of the closed choice would spill on the list: the lines that are there say their own
            for (int i = 0; i < combo->count(); ++i) {
                if (combo->itemData(i, kGone).toBool()) continue;
                QFont upright = combo->font();
                upright.setItalic(false);
                combo->setItemData(i, QBrush(QApplication::palette().color(QPalette::Text)), Qt::ForegroundRole);
                combo->setItemData(i, upright, Qt::FontRole);
            }
        const QString look = gone ? style("QComboBox") : QString();
        if (combo->styleSheet() != look) combo->setStyleSheet(look);
    };
    combo->setItemDelegate(new Lines(combo)); // the menu look of a combo ignores the colour of a line
    QObject::connect(combo, &QComboBox::currentIndexChanged, combo, apply);
    apply();
}
} // namespace devman::absent
