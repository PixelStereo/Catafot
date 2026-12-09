// The pages that need audio: Timecode and Audio.
#pragma once
#include <pxs/devicemanager/ListPage.h>
#include "Timecodes.h"

#include <QMediaDevices>
#include <optional>
#include <set>
#include <vector>

namespace pxs::devicemanager {

class TimecodePage : public ListPage
{
    Q_OBJECT
public:
    TimecodePage(Context &context, Timecodes &timecodes);

    // What the choices and the boxes of the page do; each one step to undo
    void setSource(quint64 id, const std::optional<Endpoint> &from); // none: made here
    void setOutput(quint64 id, const Endpoint &to, bool on, int channel = 1);

protected:
    std::vector<Row> list() const override;
    quint64 create() override;
    void destroy(quint64 id) override;
    QWidget *inspect(quint64 id) override;
    QString signature(quint64 id) const override;

private:
    std::vector<Endpoint> midiPorts(bool inputs) const;
    std::vector<Endpoint> audioPorts(bool inputs) const;
    // Connects the clock; an audio port made for it is remembered, and goes when the clock leaves it with nothing else on it
    void connectClock(quint64 id, const Endpoint &to, Direction direction, int channel = 1);
    void forget(quint64 endpoint);
    Timecodes &m_timecodes;
    std::set<quint64> m_made;
};

class AudioPage : public ListPage
{
    Q_OBJECT
public:
    explicit AudioPage(Context &context);

protected:
    std::vector<Row> list() const override;
    quint64 create() override;
    void destroy(quint64 id) override;
    QWidget *inspect(quint64 id) override;
    QString signature(quint64 id) const override;
    bool removable(quint64 id) const override; // not while something is connected to it

private:
    bool there(const Endpoint &e) const;
    QMediaDevices m_media;
};

} // namespace pxs::devicemanager
