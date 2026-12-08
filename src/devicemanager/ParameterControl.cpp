#include "ParameterControl.h"

#include <Fields.h>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <array>
#include <climits>
#include <cmath>

namespace devman {

namespace controls = pxs::controls;
using Kind = controls::Control::Kind;

ParameterControl::ParameterControl(controls::ParameterSource &source, const QString &path,
                                   std::function<void(const QJsonArray &)> writeArguments, const QString &type, QWidget *parent)
    : QWidget(parent), m_source(source)
{
    auto *h = new QHBoxLayout(this);
    h->setContentsMargins(0, 0, 0, 0);
    const auto made = controls::forParameter(source, 0, path, 0);
    if (!made) {
        if (!writeArguments) return;
        auto *field = new QLineEdit;
        field->setObjectName(QStringLiteral("arguments"));
        field->setPlaceholderText(tr("JSON arguments (%1), Enter").arg(type));
        h->addWidget(field);
        connect(field, &QLineEdit::returnPressed, this, [field, writeArguments] {
            const QJsonDocument doc = QJsonDocument::fromJson(field->text().toUtf8());
            if (doc.isArray()) writeArguments(doc.array());
            field->setStyleSheet(QString());
            if (!doc.isArray()) field->selectAll();
        });
        return;
    }
    m_control = *made;
    controls::ParamInfo info;
    source.info(0, m_control.boundParam, &info);
    auto *name = new QLabel(m_control.name);
    h->addWidget(name);

    if (m_control.readOnly) {
        auto *readout = new QLabel;
        readout->setObjectName(QStringLiteral("readout"));
        h->addWidget(readout, 1);
        m_show = [this, readout] {
            switch (m_control.kind) {
            case Kind::Toggle: readout->setText(m_control.value >= 0.5 ? tr("On") : tr("Off")); break;
            case Kind::Text: readout->setText(m_control.text); break;
            case Kind::Choice: readout->setText(m_control.choices.value(int(m_control.value))); break;
            case Kind::Button: readout->setText(tr("%1 received").arg(qulonglong(m_control.value))); break;
            default: readout->setText(QString::number(m_control.value) + m_control.unit); break;
            }
        };
    } else if (m_control.kind == Kind::Slider && !info.unbounded) {
        auto *slider = new SliderField;
        const bool whole = info.type == controls::ParamInfo::Type::Int;
        slider->setRange(m_control.min, m_control.max);
        slider->setDecimals(whole ? 0 : 3);
        slider->setSingleStep(m_control.step);
        slider->setSuffix(m_control.unit);
        h->addWidget(slider, 1);
        connect(slider, &SliderField::valueEdited, this, [this](double v) {
            m_control.value = v;
            controls::setBound(m_control, m_source, v);
        });
        m_show = [this, slider] { if (!slider->isEditing()) slider->setValue(m_control.value); };
    } else if (m_control.kind == Kind::Slider) {
        // No range announced: a number typed or dragged, not held within one
        auto *box = new NumberBox;
        box->setRange(-1e12, 1e12);
        box->setDecimals(info.type == controls::ParamInfo::Type::Int ? 0 : 4);
        box->setKeyboardTracking(false);
        h->addWidget(box, 1);
        connect(box, &QDoubleSpinBox::valueChanged, this, [this](double v) {
            m_control.value = v;
            m_source.setNumber(0, m_control.boundParam, v);
        });
        m_show = [this, box] {
            if (box->hasFocus()) return;
            const QSignalBlocker block(box);
            box->setValue(m_source.value(0, m_control.boundParam).toDouble());
        };
    } else if (m_control.kind == Kind::Toggle) {
        auto *check = new QCheckBox;
        h->addWidget(check);
        h->addStretch(1);
        connect(check, &QCheckBox::toggled, this, [this](bool on) { controls::setBound(m_control, m_source, on ? 1 : 0); });
        m_show = [this, check] {
            const QSignalBlocker block(check);
            check->setChecked(m_control.value >= 0.5);
        };
    } else if (m_control.kind == Kind::Choice) {
        auto *combo = new QComboBox;
        combo->addItems(m_control.choices);
        h->addWidget(combo, 1);
        connect(combo, &QComboBox::activated, this, [this](int i) { controls::setBound(m_control, m_source, i); });
        m_show = [this, combo] {
            const QSignalBlocker block(combo);
            combo->setCurrentIndex(int(m_control.value));
        };
    } else if (m_control.kind == Kind::Button) {
        auto *button = new QPushButton(tr("Send"));
        h->addWidget(button);
        h->addStretch(1);
        connect(button, &QPushButton::clicked, this, [this] { controls::setBound(m_control, m_source, 1); });
    } else if (m_control.kind == Kind::Color) {
        auto *channels = new QVBoxLayout;
        std::array<SliderField *, 3> sliders{};
        for (int k = 0; k < 3; ++k) {
            sliders[size_t(k)] = new SliderField;
            sliders[size_t(k)]->setRange(0, 1);
            sliders[size_t(k)]->setDecimals(3);
            sliders[size_t(k)]->setCompact(true);
            channels->addWidget(sliders[size_t(k)]);
        }
        h->addLayout(channels, 1);
        for (int k = 0; k < 3; ++k)
            connect(sliders[size_t(k)], &SliderField::valueEdited, this, [this, k](double v) {
                m_control.rgb[size_t(k)] = v;
                controls::setBoundColor(m_control, m_source, m_control.rgb[0], m_control.rgb[1], m_control.rgb[2]);
            });
        m_show = [this, sliders] {
            for (int k = 0; k < 3; ++k)
                if (!sliders[size_t(k)]->isEditing()) sliders[size_t(k)]->setValue(m_control.rgb[size_t(k)]);
        };
    } else if (m_control.kind == Kind::Text) {
        auto *field = new QLineEdit;
        field->setPlaceholderText(tr("text, Enter"));
        h->addWidget(field, 1);
        connect(field, &QLineEdit::returnPressed, this, [this, field] {
            controls::setBoundText(m_control, m_source, field->text());
            field->setModified(false);
        });
        m_show = [this, field] { if (!field->hasFocus() || !field->isModified()) field->setText(m_control.text); };
    }

    // What the server says a reset puts back
    if (!m_control.readOnly && m_control.kind == Kind::Slider && !info.defaultValue.isNil()) {
        auto *reset = new QPushButton(tr("Reset"));
        h->addWidget(reset);
        const double def = m_control.def;
        connect(reset, &QPushButton::clicked, this, [this, def] {
            m_control.value = def;
            controls::setBound(m_control, m_source, def);
            if (m_show) m_show();
        });
    }
    if (m_show) m_show();
}

void ParameterControl::refresh()
{
    if (!m_show) return;
    controls::fillBound(m_control, m_source);
    m_show();
}

} // namespace devman
