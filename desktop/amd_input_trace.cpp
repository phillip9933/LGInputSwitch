#include "amd_input_test.h"
#include "process.h"
#include <limits>

namespace
{
// Rebuild the report from bounded values. Driver output or error text can contain private paths and IDs.
QJsonObject Control(const QJsonValue &value)
{
    const auto control = value.toObject();
    if (!control["read"].isBool())
        return {};
    const bool read = control["read"].toBool();
    const QString key = read ? "value" : "windows_error";
    const auto number = control[key].toInteger(-1);
    if (number < 0 || number > 0xffffffffLL)
        return {};
    return {{"read", read}, {key, number}};
}

QJsonObject WindowsTarget(const QJsonObject &data)
{
    const auto status = data["status"].toString();
    if (!QStringList{"ok", "not_found", "ambiguous", "invalid_target", "physical_unavailable"}.contains(status))
        return {};
    QJsonObject sample{{"status", status}};
    const auto error = data["windows_error"].toInteger(-1);
    if (error >= 0 && error <= 0xffffffffLL)
        sample["windows_error"] = error;
    if (data.contains("windows_display_number") || status == "ok")
    {
        const auto number = data["windows_display_number"].toInt();
        const auto manufacturer = data["manufacturer"].toString();
        const auto product = data["product_code"].toInt(-1);
        if (number < 1 || number > 9999 || (manufacturer != "GSM" && manufacturer != "LGD") ||
            product < 0 || product > 65535)
            return {};
        sample["windows_display_number"] = number;
        sample["manufacturer"] = manufacturer;
        sample["product_code"] = QString("0x%1").arg(product, 4, 16, QChar('0'));
    }
    return sample;
}

QJsonObject Sample(const QJsonObject &data, bool brightness)
{
    auto sample = WindowsTarget(data);
    if (sample.value("status") == "ok")
    {
        const auto control = Control(data["control"]);
        if (control.isEmpty())
            return {};
        sample[brightness ? "0x10" : "0x60"] = control;
    }
    return sample;
}

QJsonObject WriteResult(const AmdInputTest &test, const QJsonObject &data)
{
    const auto status = data["status"].toString();
    const auto stage = data["stage"].toString();
    if (status == "target_unavailable" && stage == "adl_selection")
    {
        const auto reason = data["reason"].toString();
        if (!QStringList{"not_found", "ambiguous", "identity_changed", "route_changed", "invalid_target"}.contains(reason))
            return {};
        auto result = test.report(status);
        result["stage"] = stage;
        result["reason"] = reason;
        return result;
    }
    QJsonObject target;
    if (test.method == "windows")
    {
        target = WindowsTarget(data["target"].toObject());
        if (target.isEmpty())
            return {};
        if (target["status"] != "ok")
        {
            if (status != "target_unavailable" || stage != "windows_selection")
                return {};
            auto result = test.report(status);
            result["stage"] = stage;
            result["windows_target"] = target;
            return result;
        }
    }
    const auto code = data["native_code"].toInteger(std::numeric_limits<qint64>::min());
    if (code < std::numeric_limits<int>::min() || code > std::numeric_limits<int>::max())
        return {};
    if (!((status == "accepted" && code == 0) || (status == "failed" && code != 0)))
        return {};
    auto result = test.report(status, static_cast<int>(code));
    if (!target.isEmpty())
        result["windows_target"] = target;
    return result;
}

enum class Operation { Input, Brightness, Write };

QJsonObject Step(const AmdInputTest &test, Operation operation, const QElapsedTimer &timer)
{
    const bool write = operation == Operation::Write;
    const bool brightness = operation == Operation::Brightness;
    const auto start = timer.elapsed();
    const QStringList args = write ? test.arguments() :
        QStringList{"--amd-input-sample", test.identity, brightness ? "brightness" : "input"};
    const auto child = RunDesktopProcess(QCoreApplication::applicationFilePath(), args, write ? 15000 : 3000, 4096);
    auto process = child.status;
    QJsonObject result;
    if (child.status == "finished" && child.exitCode == 0)
    {
        const auto data = QJsonDocument::fromJson(child.output).object();
        result = write ? WriteResult(test, data) : Sample(data, brightness);
        if (result.isEmpty())
            process = "invalid_response";
    }
    if (result.isEmpty())
        result = write ? test.report("unknown") : QJsonObject{{"status", "unknown"}};
    result["process_status"] = process;
    result["exit_code"] = child.exitCode;
    result["start_ms"] = start;
    result["end_ms"] = timer.elapsed();
    return result;
}

QJsonObject ReadPair(const AmdInputTest &test, const QElapsedTimer &timer)
{
    auto result = Step(test, Operation::Input, timer);
    result["brightness"] = Step(test, Operation::Brightness, timer);
    return result;
}
} // namespace

QJsonObject RunAmdInputTest(const AmdInputTest &test)
{
    QElapsedTimer timer;
    timer.start();
    // Each read has its own process and timeout. A disconnected display cannot erase the write result.
    const auto before = ReadPair(test, timer);
    if (test.destination == AmdInput::ReadOnly)
    {
        auto result = test.report("read_only");
        result["baseline"] = before;
        return result;
    }
    auto result = Step(test, Operation::Write, timer);
    result["before"] = before;
    if (result["status"] == "target_unavailable")
        return result;

    // ADL already waits 700 ms inside the write process. Record actual sample windows, not assumed timings.
    result["after"] = ReadPair(test, timer);
    constexpr int settleMs = 3000;
    const auto deadline = result["end_ms"].toInteger() + settleMs;
    for (auto now = timer.elapsed(); now < deadline; now = timer.elapsed())
        QThread::msleep(static_cast<unsigned long>(deadline - now));
    result["settled"] = ReadPair(test, timer);
    return result;
}
