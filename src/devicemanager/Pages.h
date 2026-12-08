// The pages of the kinds that need nothing but pxs: OSC, OSCQuery, MIDI.
#pragma once
#include "ListPage.h"
#include <vector>

namespace devman {

class OscPage : public ListPage
{
    Q_OBJECT
public:
    explicit OscPage(Context &context);

protected:
    std::vector<Row> list() const override;
    quint64 create() override;
    void destroy(quint64 id) override;
    QWidget *inspect(quint64 id) override;
};

class MidiPage : public ListPage
{
    Q_OBJECT
public:
    explicit MidiPage(Context &context);

protected:
    std::vector<Row> list() const override;
    quint64 create() override;
    void destroy(quint64 id) override;
    QWidget *inspect(quint64 id) override;
};

class OscQueryPage : public ListPage
{
    Q_OBJECT
public:
    explicit OscQueryPage(Context &context);
    quint64 addServer(const QString &hostPort); // as + does once the address is typed; 0: not an address

protected:
    std::vector<Row> list() const override;
    quint64 create() override;
    void destroy(quint64 id) override;
    QWidget *inspect(quint64 id) override;
    QString signature(quint64 id) const override;
    bool removable(quint64 id) const override; // a server found on the network leaves by itself

private:
    const Endpoint *server(quint64 id) const;
};

} // namespace devman
