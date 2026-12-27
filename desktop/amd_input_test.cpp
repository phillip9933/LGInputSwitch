#include "amd_input_test.h"
#include "monitor_identity.h"
#include "../core/ddc_packet.h"
#ifdef Q_OS_WIN
#include "windows_monitors.h"
#include "../platform/windows/adl_command.h"
#include <iostream>
#endif

namespace
{
bool ValidIdentity(const QString &value)
{
    static const QRegularExpression pattern("\\A[0-9a-f]{64}\\z");
    return pattern.match(value).hasMatch();
}

bool IsLg(const DesktopMonitor &monitor)
{
    const auto manufacturer = monitor.hardware["manufacturer"].toString();
    return monitor.transport.isEmpty() && !monitor.bus && monitor.adapter >= 0 && monitor.display >= 0 &&
           monitor.hardware["edid_valid"].toBool() && (manufacturer == "GSM" || manufacturer == "LGD") &&
           ValidIdentity(monitor.identity);
}

struct Destination
{
    AmdInput input;
    const char *argument;
    const char *name;
    unsigned int alternate, standard;
};
constexpr Destination destinations[] = {
    {AmdInput::Hdmi1, "1", "HDMI 1", 0x90, 0x11},
    {AmdInput::Hdmi2, "2", "HDMI 2", 0x91, 0x12},
    {AmdInput::DisplayPort, "dp", "DisplayPort", 0xd0, 0x0f}
};
const Destination *FindDestination(AmdInput input)
{
    for (const auto &item : destinations)
        if (item.input == input)
            return &item;
    return nullptr;
}
} // namespace

QString AmdDestinationName(AmdInput input)
{
    const auto *item = FindDestination(input);
    return item ? item->name : "Read input only";
}

QStringList AmdInputTest::arguments() const
{
    const auto *item = FindDestination(destination);
    if (!item)
        return {"--amd-input-sample", identity, "input"};
    return {"--amd-input-test", QString::number(adapter), QString::number(display), identity, method, item->argument};
}

std::optional<AmdInputTest> ParseAmdInputTest(const QStringList &args)
{
    if (args.size() != 6 || args[0] != "--amd-input-test" || !ValidIdentity(args[3]) ||
        (args[4] != "ddc2" && args[4] != "windows" && args[4] != "adl"))
        return {};
    for (const auto &item : destinations)
    {
        AmdInputTest test{args[1].toInt(), args[2].toInt(), args[3], args[4], item.input};
        if (test.adapter >= 0 && test.display >= 0 && test.arguments() == args)
            return test;
    }
    return {};
}

QString AmdTestTargetStatus(const AmdInputTest &test, const Discovery &live)
{
    const DesktopMonitor *found = nullptr;
    for (const auto &monitor : live.monitors)
    {
        const bool route = monitor.transport.isEmpty() && monitor.adapter == test.adapter &&
                           monitor.display == test.display;
        if (!route && monitor.identity != test.identity)
            continue;
        if (found)
            return "ambiguous";
        found = &monitor;
    }
    if (!found)
        return "not_found";
    if (found->identity != test.identity)
        return "identity_changed";
    if (!found->transport.isEmpty() || found->adapter != test.adapter || found->display != test.display)
        return "route_changed";
    return IsLg(*found) ? "ok" : "invalid_target";
}

lg::InputCommand AmdInputTest::command() const
{
    const auto *item = FindDestination(destination);
    if (!item)
        return {0, 0, 0};
    if (method == "windows")
        return {0x51, 0x60, item->standard};
    return {0x50, 0xf4, item->alternate};
}

QJsonObject AmdInputTest::report(const QString &status, std::optional<int> nativeCode) const
{
    const auto *item = FindDestination(destination);
    const auto visible = QStringList{"DisplayPort", "HDMI 1", "HDMI 2", "USB-C", "Other"}.contains(visibleBefore)
                             ? visibleBefore : QStringLiteral("unknown");
    QJsonObject result{{"amd_adapter", adapter}, {"amd_display", display}, {"status", status},
                       {"hardware", SafeMonitorHardware(hardware)}, {"visible_before", visible},
                       {"method", item ? method : QStringLiteral("read_only")}, {"physical_switch_verified", false}};
    const auto connector = hardware["adl_connector"].toString();
    if (QStringList{"DisplayPort", "USB-C", "HDMI", "other_or_unknown"}.contains(connector))
        result["adl_connector"] = connector;
    if (!item)
        return result;
    const auto cmd = command();
    const auto hex = [](unsigned int value) { return QString("0x%1").arg(value, 2, 16, QChar('0')); };
    result["destination"] = item->name;
    result["feature"] = hex(cmd.featureCode);
    result["input"] = hex(cmd.value);
    result["expected_standard_input"] = hex(item->standard);
    if (method != "windows")
    {
        result["source_address"] = hex(cmd.sourceAddress);
        result["adl_option"] = method == "ddc2" ? "SWITCHDDC2" : "default";
        if (const auto bytes = lg::EncodeDdcWrite(cmd))
        {
            QStringList packet;
            for (const auto byte : *bytes)
                packet.append(hex(byte));
            result["requested_packet"] = packet.join(' ');
        }
    }
    if (nativeCode)
        result["native_code"] = *nativeCode;
    return result;
}

#ifdef Q_OS_WIN
int AmdInputTestChild(int argc, char **argv)
{
    if (argc != 7 && argc != 4)
        return 2;
    QCoreApplication app(argc, argv);
    const auto args = app.arguments().mid(1);
    if (args.size() == 3 && args[0] == "--amd-input-sample" && ValidIdentity(args[1]) &&
        (args[2] == "input" || args[2] == "brightness"))
    {
        const auto sample = ProbeAmdInputSample(args[1], args[2] == "brightness");
        std::cout << QJsonDocument(sample).toJson(QJsonDocument::Compact).constData();
        return 0;
    }
    const auto test = ParseAmdInputTest(args);
    if (!test)
        return 2;
    const auto target = AmdTestTargetStatus(*test, DiscoverAmdMonitors());
    QJsonObject result{{"status", "target_unavailable"}, {"stage", "adl_selection"}, {"reason", target}};
    if (target == "ok")
    {
        const auto command = test->command();
        if (test->method == "windows")
            result = ProbeAmdStandardSwitch(test->identity, command.value);
        else
        {
            const int code = test->method == "ddc2" ? SendAdlDdc2Test(test->adapter, test->display, command)
                                                    : SendAdlCommand(test->adapter, test->display, command);
            result = {{"status", code == 0 ? "accepted" : "failed"}, {"native_code", code}};
        }
    }
    std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData();
    return 0;
}
#endif
