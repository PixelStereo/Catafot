// The device manager: a rail of pages. The host adds the pages it wants, in the order it wants: the ones of the kinds (Pages.h, DmxPage.h,
// MediaPages.h) and any of its own. A page with a kind can be muted from the rail (Alt-click, or its menu): nothing of that kind is then sent or
// heard, and the page says so. Undo and redo are here, over the history of the context.
#pragma once
#include "Context.h"
#include "IconRail.h"

#include <QString>
#include <QWidget>
#include <functional>
#include <optional>
#include <vector>

class QStackedWidget;

namespace devman {

class Manager : public QWidget
{
    Q_OBJECT
public:
    struct Page {
        QString name, tip;
        IconRail::Icon icon;
        QWidget *widget = nullptr;
        std::optional<Kind> kind;      // what muting it silences; none: it cannot be muted
        QString mutedText;             // what muting it does, said on the page
        std::function<int()> count;    // the badge of the rail
        std::function<bool()> active;  // its dot
    };

    explicit Manager(Context &context, QWidget *parent = nullptr);

    int addPage(Page page); // its row on the rail
    void showPage(int row);
    int pageCount() const { return int(m_pages.size()); }
    QWidget *page(int row) const;
    IconRail &rail() { return *m_rail; }
    void updateRail();

private:
    void applyMute();
    void railMenu(int row, const QPoint &at);

    Context &m_context;
    IconRail *m_rail;
    QStackedWidget *m_stack;
    struct Entry {
        Page page;
        QStackedWidget *holder; // the page, or what says it is muted
    };
    std::vector<Entry> m_pages;
};

} // namespace devman
