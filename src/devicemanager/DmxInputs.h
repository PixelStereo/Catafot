// The DMX inputs of the manager: one for Art-Net and one for sACN, always there (a port can be bound once). Each has its own network card and
// its own merge of the sources it hears; the sACN one also has the universes whose group it joins. As DmxOutputs, it keeps no state of its
// own: the page hands the inputs over (setInputs) and is told each change (inputsChanged).
#pragma once
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <functional>
#include <pxs/DmxNet.h>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QWidget;

namespace devman {

struct DmxInput {
    bool sacn = false;
    bool enabled = true;
    QString interfaceAddress;                                   // "": the first network card that is not the machine itself
    pxs::dmx::MergeMode mode = pxs::dmx::MergeMode::HTP;        // how the sources it hears make one level
    QString universes = QStringLiteral("1");                    // sACN: the universes to join, "1-4, 7"

    bool operator==(const DmxInput &) const = default;
    QSet<int> universeSet() const; // 1 to 63999
    QJsonObject toJson() const;
    static DmxInput fromJson(const QJsonObject &o, bool sacn);
};

class DmxInputs : public QObject
{
    Q_OBJECT
public:
    explicit DmxInputs(QObject *parent = nullptr);

    QWidget *side() const { return m_side; } // the two rows
    QWidget *form() const { return m_form; } // the settings of the selected one

    void setInputs(const QList<DmxInput> &inputs); // always two: Art-Net, then sACN
    QList<DmxInput> inputs() const { return m_inputs; }
    int selected() const; // 0 Art-Net, 1 sACN, -1 none
    void select(int row);
    void clearSelection();
    // What an input is doing, under its name
    void setState(int row, const QString &text, bool online, bool problem);

signals:
    void inputsChanged(const QList<DmxInput> &inputs, const QString &what);
    void selectionChanged(int row); // -1 when none

private:
    void edit(const QString &what, const std::function<void(DmxInput &)> &change);
    void refreshForm();

    QList<DmxInput> m_inputs;
    bool m_updating = false;
    QWidget *m_side = nullptr, *m_form = nullptr, *m_fields = nullptr;
    QListWidget *m_list = nullptr;
    QFormLayout *m_layout = nullptr;
    QCheckBox *m_enabled = nullptr;
    QComboBox *m_interface = nullptr, *m_mode = nullptr;
    QLineEdit *m_universes = nullptr;
    QLabel *m_none = nullptr, *m_problem = nullptr;
};

} // namespace devman
