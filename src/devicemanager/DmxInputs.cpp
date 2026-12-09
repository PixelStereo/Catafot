#include "DmxInputs.h"

#include "ProtocolColor.h"
#include "RowList.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>

namespace devman {

QSet<int> DmxInput::universeSet() const
{
    QSet<int> out;
    constexpr int most = 256; // what a show joins: far less than the 63999 there are
    for (const QString &part : universes.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts)) {
        const QStringList ends = part.split(QLatin1Char('-'));
        bool a = false, b = true;
        const int from = ends.value(0).toInt(&a), to = ends.size() > 1 ? ends.value(1).toInt(&b) : from;
        if (!a || !b || ends.size() > 2) continue;
        for (int u = std::max(1, std::min(from, to)); u <= std::min(63999, std::max(from, to)) && out.size() < most; ++u) out.insert(u);
    }
    return out;
}

QJsonObject DmxInput::toJson() const
{
    return {{"on", enabled}, {"interface", interfaceAddress}, {"merge", mode == pxs::dmx::MergeMode::LTP ? "ltp" : "htp"}, {"universes", universes}};
}

DmxInput DmxInput::fromJson(const QJsonObject &o, bool sacn)
{
    DmxInput in;
    in.sacn = sacn;
    in.enabled = o.value("on").toBool(true);
    in.interfaceAddress = o.value("interface").toString();
    in.mode = o.value("merge").toString() == QLatin1String("ltp") ? pxs::dmx::MergeMode::LTP : pxs::dmx::MergeMode::HTP;
    in.universes = o.value("universes").toString(QStringLiteral("1"));
    return in;
}

DmxInputs::DmxInputs(QObject *parent) : QObject(parent)
{
    m_inputs = {DmxInput{}, DmxInput{}};
    m_inputs[1].sacn = true;

    m_list = new rows::List(QString());
    m_list->setObjectName(QStringLiteral("dmxInputs"));
    m_list->setProperty("protocolColor", protocolColor(Kind::Dmx));
    m_list->setFixedHeight(2 * 44 + 6);
    for (int i = 0; i < 2; ++i) new QListWidgetItem(i ? QStringLiteral("sACN input") : QStringLiteral("Art-Net input"), m_list);
    auto *title = new QLabel(tr("Inputs"));
    title->setEnabled(false);
    m_side = new QWidget;
    auto *column = new QVBoxLayout(m_side);
    column->setContentsMargins(0, 0, 0, 0);
    column->addWidget(title);
    column->addWidget(m_list);

    m_form = new QWidget;
    auto *outer = new QVBoxLayout(m_form);
    outer->setContentsMargins(0, 0, 0, 0);
    m_none = new QLabel(tr("No input selected."));
    m_none->setEnabled(false);
    m_fields = new QWidget;
    m_layout = new QFormLayout(m_fields);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_enabled = new QCheckBox(tr("Listen"));
    m_enabled->setObjectName(QStringLiteral("dmxInputOn"));
    m_enabled->setToolTip(tr("An input that is off hears nothing"));
    m_interface = new QComboBox;
    m_interface->setObjectName(QStringLiteral("dmxInputInterface"));
    m_interface->setToolTip(tr("The network card to listen on. For local Art-Net choose 127.0.0.1"));
    m_mode = new QComboBox;
    m_mode->setObjectName(QStringLiteral("dmxInputMerge"));
    m_mode->addItems({QStringLiteral("HTP"), QStringLiteral("LTP")});
    m_mode->setToolTip(tr("Several sources on a universe: the highest level wins (HTP), or the last source to change a channel (LTP). "
                          "sACN priority comes first"));
    m_universes = new QLineEdit;
    m_universes->setObjectName(QStringLiteral("dmxInputUniverses"));
    m_universes->setPlaceholderText(QStringLiteral("1-4, 7"));
    m_universes->setToolTip(tr("The universes whose multicast group is joined, from 1. Art-Net hears them all"));
    m_layout->addRow(QString(), m_enabled);
    m_layout->addRow(tr("Network card"), m_interface);
    m_layout->addRow(tr("Merge"), m_mode);
    m_layout->addRow(tr("Universes"), m_universes);
    m_problem = new QLabel;
    m_problem->setObjectName(QStringLiteral("dmxInputProblem"));
    m_problem->setWordWrap(true);
    m_problem->setStyleSheet(QStringLiteral("color:#e0b25c;"));
    m_layout->addRow(m_problem);
    outer->addWidget(m_none);
    outer->addWidget(m_fields);
    outer->addStretch(1);
    m_fields->hide();

    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        refreshForm();
        emit selectionChanged(row);
    });
    connect(m_enabled, &QCheckBox::toggled, this, [this](bool on) {
        edit(QStringLiteral("Edit DMX Input"), [on](DmxInput &i) { i.enabled = on; });
    });
    connect(m_interface, &QComboBox::activated, this, [this] {
        const QString ip = m_interface->currentData().toString();
        edit(QStringLiteral("Input Network Card"), [ip](DmxInput &i) { i.interfaceAddress = ip; });
    });
    connect(m_mode, &QComboBox::activated, this, [this](int mode) {
        edit(QStringLiteral("Input Merge"), [mode](DmxInput &i) { i.mode = mode == 1 ? pxs::dmx::MergeMode::LTP : pxs::dmx::MergeMode::HTP; });
    });
    connect(m_universes, &QLineEdit::editingFinished, this, [this] {
        if (m_updating) return;
        const QString text = m_universes->text().trimmed();
        edit(QStringLiteral("Input Universes"), [text](DmxInput &i) { i.universes = text; });
    });
    refreshForm();
}

int DmxInputs::selected() const { return m_list->currentRow(); }

void DmxInputs::select(int row) { m_list->setCurrentRow(row); }

void DmxInputs::clearSelection()
{
    const QSignalBlocker block(m_list);
    m_list->setCurrentRow(-1);
    m_list->clearSelection();
    refreshForm();
}

void DmxInputs::setInputs(const QList<DmxInput> &inputs)
{
    if (inputs.size() != 2) return;
    m_inputs = inputs;
    m_inputs[0].sacn = false;
    m_inputs[1].sacn = true;
    refreshForm();
}

void DmxInputs::setState(int row, const QString &text, bool online, bool problem)
{
    if (row < 0 || row >= m_list->count()) return;
    auto *item = m_list->item(row);
    const QString subtitle = QStringLiteral("%1 · %2").arg(row ? QStringLiteral("sACN") : QStringLiteral("Art-Net"), text);
    if (item->data(rows::Subtitle).toString() == subtitle && item->data(rows::Online).toBool() == online && item->data(rows::Absent).toBool() == problem)
        return;
    item->setData(rows::Online, online);
    item->setData(rows::Absent, problem);
    item->setData(rows::Subtitle, subtitle);
    item->setToolTip(text);
    m_list->viewport()->update();
}

void DmxInputs::edit(const QString &what, const std::function<void(DmxInput &)> &change)
{
    if (m_updating) return;
    const int row = selected();
    if (row < 0 || row >= m_inputs.size()) return;
    DmxInput changed = m_inputs[row];
    change(changed);
    if (changed == m_inputs[row]) return;
    m_inputs[row] = changed;
    refreshForm();
    emit inputsChanged(m_inputs, what);
}

void DmxInputs::refreshForm()
{
    const int row = selected();
    m_fields->setVisible(row >= 0);
    m_none->setVisible(row < 0);
    if (row < 0 || row >= m_inputs.size()) return;
    const DmxInput &in = m_inputs[row];
    m_updating = true;
    const QSignalBlocker b0(m_enabled), b1(m_interface), b2(m_mode);
    m_enabled->setChecked(in.enabled);
    m_interface->clear();
    m_interface->addItem(tr("Automatic (the first network card)"), QString());
    for (const QNetworkInterface &i : QNetworkInterface::allInterfaces()) {
        if (!(i.flags() & QNetworkInterface::IsUp)) continue;
        for (const QNetworkAddressEntry &e : i.addressEntries())
            if (e.ip().protocol() == QAbstractSocket::IPv4Protocol)
                m_interface->addItem(QStringLiteral("%1 · %2").arg(i.humanReadableName(), e.ip().toString()), e.ip().toString());
    }
    int at = m_interface->findData(in.interfaceAddress);
    if (at < 0) {
        m_interface->addItem(tr("%1 (not on this machine)").arg(in.interfaceAddress), in.interfaceAddress);
        at = m_interface->count() - 1;
    }
    m_interface->setCurrentIndex(at);
    m_mode->setCurrentIndex(in.mode == pxs::dmx::MergeMode::LTP ? 1 : 0);
    if (!m_universes->hasFocus()) m_universes->setText(in.universes);
    m_layout->setRowVisible(m_universes, in.sacn);
    const bool none = in.sacn && in.enabled && in.universeSet().isEmpty();
    m_problem->setText(none ? tr("No universe to join: write one, as 1 or 1-4, 7.") : QString());
    m_problem->setVisible(none);
    m_updating = false;
}

} // namespace devman
