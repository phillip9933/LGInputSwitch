#include "amd_input_test.h"
#include <QtWidgets>

namespace
{
QComboBox *AddPicker(QFormLayout &form, const QString &label)
{
    auto *picker = new QComboBox;
    picker->setAccessibleName(QString(label).remove('&'));
    form.addRow(label, picker);
    return picker;
}

QComboBox *AddMonitors(QFormLayout &form, const Discovery &discovery)
{
    auto *monitors = AddPicker(form, "&Monitor");
    monitors->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    monitors->setMinimumContentsLength(30);
    for (int i = 0; i < discovery.monitors.size(); ++i)
    {
        const auto &m = discovery.monitors[i];
        if (AmdTestTargetStatus({m.adapter, m.display, m.identity, "ddc2", AmdInput::Hdmi1}, discovery) == "ok")
            monitors->addItem(m.label, i);
    }
    return monitors;
}
} // namespace

std::optional<AmdInputTest> ChooseAmdInputTest(QWidget *parent, Discovery discovery)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Test AMD input switching");
    QFormLayout form(&dialog);
    form.setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *monitors = AddMonitors(form, discovery);
    auto *visible = AddPicker(form, "Now &showing");
    visible->addItems({"Not sure", "DisplayPort", "HDMI 1", "HDMI 2", "USB-C", "Other"});
    auto *action = AddPicker(form, "&Test");
    for (const auto input : {AmdInput::Hdmi1, AmdInput::Hdmi2, AmdInput::DisplayPort, AmdInput::ReadOnly})
    {
        const auto label = AmdDestinationName(input);
        action->addItem(input == AmdInput::ReadOnly ? label : "Switch to " + label, int(input));
    }
    auto *method = AddPicker(form, "M&ethod");
    method->addItem("AMD DDC2 · LG alternate", "ddc2");
    method->addItem("Windows DDC/CI · Standard", "windows");
    method->addItem("AMD default · LG alternate", "adl");
    auto *note = new QLabel;
    note->setWordWrap(true);
    note->setMinimumWidth(note->fontMetrics().horizontalAdvance("Read the input and brightness from this monitor."));
    form.addRow(note);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *send = buttons->addButton("Switch once", QDialogButtonBox::AcceptRole);
    send->setAutoDefault(false);
    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    form.addRow(buttons);
    const auto update = [=] {
        const bool readOnly = action->currentData().toInt() == int(AmdInput::ReadOnly);
        method->setEnabled(!readOnly);
        send->setText(readOnly ? "Read only" : "Switch once");
        send->setEnabled(monitors->count() > 0);
        note->setText(!monitors->count() ? "No unique LG monitor found on AMD. Check the connection and refresh."
            : readOnly ? "Read the input and brightness without switching. Reports include the last 12 tests across profiles."
                       : "Wait for the result question before switching back. If you cannot see the app, wait at least "
                         "15 seconds after the picture changes. Reports include the last 12 tests across profiles.");
    };
    QObject::connect(action, &QComboBox::currentIndexChanged, &dialog, update);
    update();
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || monitors->currentIndex() < 0)
        return {};
    const auto &m = discovery.monitors.at(monitors->currentData().toInt());
    return AmdInputTest{m.adapter, m.display, m.identity, method->currentData().toString(),
                        AmdInput(action->currentData().toInt()), visible->currentText(), m.hardware};
}

QString ObserveAmdInputTest(QWidget *parent, const AmdInputTest &test)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Record test result");
    QVBoxLayout layout(&dialog);
    auto *question = new QLabel("What did you see when switching to " + AmdDestinationName(test.destination) + "?");
    question->setWordWrap(true);
    question->setMinimumWidth(question->fontMetrics().horizontalAdvance("What happened on the selected monitor?"));
    question->setObjectName("section");
    layout.addWidget(question);
    QString observation = "unknown";
    const auto addChoice = [&](const QString &label, const QString &code) {
        auto *button = new QPushButton(label);
        button->setAutoDefault(false);
        layout.addWidget(button);
        QObject::connect(button, &QPushButton::clicked, &dialog, [&, code] {
            observation = code;
            dialog.accept();
        });
    };
    addChoice("Switched to " + AmdDestinationName(test.destination), "switched");
    addChoice("Brief black screen, then back", "blink_then_returned");
    addChoice("No visible change", "unchanged");
    addChoice("Stayed black or showed no signal", "no_signal");
    addChoice("Switched to another input", "other_input");
    auto *skip = new QPushButton("Skip");
    skip->setDefault(true);
    layout.addWidget(skip);
    skip->setFocus();
    QObject::connect(skip, &QPushButton::clicked, &dialog, &QDialog::reject);
    dialog.exec();
    return observation;
}

QString AmdInputTestSummary(const QJsonObject &result)
{
    const auto status = result["status"].toString();
    if (status == "read_only")
    {
        const auto input = result["baseline"].toObject()["0x60"].toObject();
        if (!input["read"].toBool())
            return "Could not read the input. The report includes the failed check.";
        const auto value = input["value"].toInteger();
        const auto code = QString("0x%1").arg(value, 2, 16, QChar('0'));
        return "The monitor reported input " + code + ". No switch command sent.";
    }
    if (status == "accepted")
        return "Driver accepted the request. The report records what you saw separately.";
    if (status == "target_unavailable")
        return "Monitor unavailable or ambiguous. No command sent.";
    if (status == "failed")
        return "Driver reported an error.";
    return "No valid reply from the switch test. Check the screen before retrying.";
}
