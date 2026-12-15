#include "amd_input_test.h"
#include "process.h"
#include <QtWidgets>

namespace
{
bool IsLg(const DesktopMonitor &monitor)
{
    const auto manufacturer = monitor.hardware["manufacturer"].toString();
    return monitor.transport.isEmpty() && !monitor.bus && monitor.adapter >= 0 && monitor.display >= 0 &&
           monitor.hardware["edid_valid"].toBool() && (manufacturer == "GSM" || manufacturer == "LGD") &&
           QRegularExpression("\\A[0-9a-f]{64}\\z").match(monitor.identity).hasMatch();
}
} // namespace

QStringList AmdInputTest::arguments() const
{
    return {"--amd-input-test", QString::number(adapter), QString::number(display), identity, method,
            QString::number(hdmi)};
}

std::optional<AmdInputTest> ParseAmdInputTest(const QStringList &args)
{
    if (args.size() != 6 || args[0] != "--amd-input-test" ||
        !QRegularExpression("\\A[0-9a-f]{64}\\z").match(args[3]).hasMatch() ||
        (args[4] != "ddc2" && args[4] != "windows" && args[4] != "adl"))
        return {};
    const AmdInputTest test{args[1].toInt(), args[2].toInt(), args[3], args[4], args[5].toInt()};
    if (test.adapter < 0 || test.display < 0 || (test.hdmi != 1 && test.hdmi != 2) || test.arguments() != args)
        return {};
    return test;
}

bool MatchesAmdTestMonitor(const AmdInputTest &test, const Discovery &live)
{
    bool found = false;
    for (const auto &monitor : live.monitors)
    {
        const bool route = monitor.transport.isEmpty() && monitor.adapter == test.adapter &&
                           monitor.display == test.display;
        if (!route && monitor.identity != test.identity)
            continue;
        if (found || !route || monitor.identity != test.identity || !IsLg(monitor))
            return false;
        found = true;
    }
    return found;
}

lg::InputCommand AmdInputTest::command() const
{
    if (method == "windows")
        return {0x51, 0x60, hdmi == 1 ? 0x11u : 0x12u};
    return {0x50, 0xf4, hdmi == 1 ? 0x90u : 0x91u};
}

QJsonObject AmdInputTest::report(const QString &status, std::optional<int> nativeCode) const
{
    const auto cmd = command();
    const auto hex = [](unsigned int value) { return QString("0x%1").arg(value, 2, 16, QChar('0')); };
    QJsonObject result{{"amd_adapter", adapter}, {"amd_display", display}, {"method", method},
                       {"hdmi", hdmi}, {"feature", hex(cmd.featureCode)}, {"input", hex(cmd.value)},
                       {"status", status}, {"physical_switch_verified", false}};
    if (method != "windows")
        result["source_address"] = hex(cmd.sourceAddress);
    if (nativeCode)
        result["native_code"] = *nativeCode;
    return result;
}

std::optional<AmdInputTest> ChooseAmdInputTest(QWidget *parent, Discovery discovery)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Test AMD input switching");
    auto *form = new QFormLayout(&dialog);
    auto *monitors = new QComboBox;
    monitors->setAccessibleName("AMD monitor");
    monitors->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    monitors->setMinimumContentsLength(28);
    for (int i = 0; i < discovery.monitors.size(); ++i)
    {
        const auto &m = discovery.monitors[i];
        if (IsLg(m) && MatchesAmdTestMonitor({m.adapter, m.display, m.identity, "ddc2", 2}, discovery))
            monitors->addItem(m.label, i);
    }
    form->addRow("&Monitor", monitors);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *input = new QComboBox;
    input->setAccessibleName("Switch to");
    input->addItems({"HDMI 1", "HDMI 2"});
    form->addRow("&Switch to", input);
    auto *method = new QComboBox;
    method->setAccessibleName("Method");
    method->addItem("AMD DDC2 · LG alternate", "ddc2");
    method->addItem("Windows DDC/CI · Standard", "windows");
    method->addItem("AMD default · LG alternate", "adl");
    form->addRow("M&ethod", method);
    auto *note = new QLabel(monitors->count()
        ? "Send one input command. The screen may switch away. Use the monitor controls to return. "
          "Your saved settings stay the same."
        : "No unique LG monitor found on AMD. Check the connection and refresh your monitors.");
    note->setWordWrap(true);
    form->addRow(note);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *send = buttons->addButton("Switch once", QDialogButtonBox::AcceptRole);
    send->setEnabled(monitors->count() > 0);
    send->setAutoDefault(false);
    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || monitors->currentIndex() < 0)
        return {};
    const auto &m = discovery.monitors.at(monitors->currentData().toInt());
    return AmdInputTest{m.adapter, m.display, m.identity, method->currentData().toString(), input->currentIndex() + 1};
}

QJsonObject RunAmdInputTest(const AmdInputTest &test)
{
    const auto child = RunDesktopProcess(QCoreApplication::applicationFilePath(), test.arguments(), 15000, 4096);
    if (child.status != "finished" || child.exitCode != 0)
        return test.report("unknown");
    const auto result = QJsonDocument::fromJson(child.output).object();
    if (result["status"] == "target_unavailable")
        return test.report("target_unavailable");
    if (!result["native_code"].isDouble())
        return test.report("unknown");
    const int code = result["native_code"].toInt(-1);
    if (result["status"] == "accepted" && code == 0)
        return test.report("accepted", code);
    if (result["status"] == "failed" && code != 0)
        return test.report("failed", code);
    return test.report("unknown");
}

#ifdef Q_OS_WIN
#include "windows_monitors.h"
#include "../platform/windows/adl_command.h"
#include <iostream>

int AmdInputTestChild(int argc, char **argv)
{
    if (argc != 7)
        return 2;
    QCoreApplication app(argc, argv);
    const auto test = ParseAmdInputTest(app.arguments().mid(1));
    if (!test)
        return 2;
    auto result = test->report("target_unavailable");
    if (MatchesAmdTestMonitor(*test, DiscoverAmdMonitors()))
    {
        const auto command = test->command();
        if (test->method == "windows")
        {
            const auto response = ProbeAmdStandardSwitch(test->identity, command.value);
            if (response)
                result = test->report(*response == 0 ? "accepted" : "failed", *response);
        }
        else
        {
            const int code = test->method == "ddc2"
                ? SendAdlDdc2Test(test->adapter, test->display, command)
                : SendAdlCommand(test->adapter, test->display, command);
            result = test->report(code == 0 ? "accepted" : "failed", code);
        }
    }
    std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData();
    return 0;
}
#endif
