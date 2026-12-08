// The tree of an OSCQuery server with its values and a search field, and the control of the selected parameter underneath (pxs::remoteview::NodeEditor,
// on oscquery::RemoteSource). The values pushed are collected and shown 30 times a second, and only the selected row has a control.
#pragma once
#include "Context.h"

#include <pxs/Client.h>

#include <QHash>
#include <QLineEdit>
#include <QPointer>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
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
    bool select(const QString &path); // the row of an address, and its control

private:
    void fill();
    void add(const pxs::oscquery::RemoteNode &node, QTreeWidgetItem *parent);
    void filter();
    void flush();
    void showControl(const QString &path);

    class Source; // RemoteSource, telling the context what is written
    pxs::oscquery::Client m_client;
    std::unique_ptr<Source> m_source;
    QString m_label;
    QLineEdit *m_search;
    QTreeWidget *m_tree;
    QVBoxLayout *m_bar;
    QPointer<pxs::remoteview::NodeEditor> m_control;
    QString m_controlPath;
    QHash<QString, QTreeWidgetItem *> m_items;
    QHash<QString, QJsonArray> m_dirty;
    QTimer m_timer;
};

} // namespace devman
