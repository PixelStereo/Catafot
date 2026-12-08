// The tree of an OSCQuery server with a search field, each parameter's widgets in its row (pxs::remoteview::NodeEditor, on
// oscquery::RemoteSource). A row gets them when it is first on screen, so that a large tree costs what is seen of it. The values pushed are
// collected and shown 30 times a second.
#pragma once
#include "Context.h"

#include <pxs/Client.h>

#include <QHash>
#include <QLineEdit>
#include <QPointer>
#include <QTimer>
#include <QTreeWidget>
#include <memory>

namespace pxs::remoteview {
class NodeEditor;
}

namespace devman {

class OscQueryView : public QWidget
{
    Q_OBJECT
public:
    OscQueryView(Context &context, const QString &host, quint16 port, QWidget *parent = nullptr);
    ~OscQueryView() override;

    bool loaded() const { return m_client.tree().loaded(); }
    bool select(const QString &path); // brings the row of an address on screen, with its widgets
    QWidget *editorAt(const QString &path) const; // the widgets in that row, none until it has been on screen

private:
    void fill();
    void add(const pxs::oscquery::RemoteNode &node, QTreeWidgetItem *parent);
    void filter();
    void flush();
    void furnish(); // gives its widgets to every row on screen that has none yet
    void furnish(QTreeWidgetItem *item);
    bool eventFilter(QObject *watched, QEvent *event) override;

    class Source; // RemoteSource, telling the context what is written
    pxs::oscquery::Client m_client;
    std::unique_ptr<Source> m_source;
    QString m_label;
    QLineEdit *m_search;
    QTreeWidget *m_tree;
    QHash<QString, QPointer<pxs::remoteview::NodeEditor>> m_editors; // by the address of the row
    QHash<QString, QTreeWidgetItem *> m_items;
    QHash<QString, QJsonArray> m_dirty;
    QTimer m_timer;
};

} // namespace devman
