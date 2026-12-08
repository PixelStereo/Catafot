// The control of one parameter, as pxs's controls see it: what kind it is, its range and its choices come from controls::forParameter, its
// value from controls::fillBound, and what is done to it goes through controls::setBound… to the ParameterSource (an OSCQuery server's:
// oscquery::RemoteSource). Only the drawing is here. A node that is not one value (several arguments) is written as JSON.
#pragma once
#include <pxs/ControlList.h>

#include <QJsonArray>
#include <QString>
#include <QWidget>
#include <functional>

namespace devman {

class ParameterControl : public QWidget
{
    Q_OBJECT
public:
    // `writeArguments`: for a node that is not one value; none: it cannot be written
    ParameterControl(pxs::controls::ParameterSource &source, const QString &path,
                     std::function<void(const QJsonArray &)> writeArguments, const QString &type, QWidget *parent = nullptr);
    void refresh(); // from the source: what is being dragged or typed is not overwritten
    QString bound() const { return m_control.boundParam; } // the address it is a view of: a whole colour for one of its channels

private:
    pxs::controls::ParameterSource &m_source;
    pxs::controls::Control m_control;
    std::function<void()> m_show; // the widget, from m_control
};

} // namespace devman
