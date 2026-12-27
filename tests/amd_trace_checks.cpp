#include "../desktop/amd_input_test.h"
#include "../desktop/diagnostics.h"
#include <cstdlib>
#include <iostream>

namespace
{
void Check(bool ok, const char *detail)
{
    if (!ok)
    {
        std::cerr << detail << '\n';
        std::exit(1);
    }
}

QByteArray Log()
{
    QFile log(qEnvironmentVariable("LG_AMD_TEST_LOG"));
    Check(log.open(QIODevice::ReadOnly), "Missing child process trace");
    return log.readAll();
}

QJsonObject Reading(bool brightness)
{
    return {{"status", "ok"}, {"manufacturer", "GSM"}, {"product_code", 0x1234},
            {"windows_display_number", 2}, {"private", "PRIVATE monitor path"},
            {"control", QJsonObject{{"read", true}, {"value", brightness ? 68 : 15}, {"name", "PRIVATE"}}}};
}
} // namespace

// Stand in for only the hardware-facing children. Exercise real subprocess boundaries and timeouts.
int SimulateAmdChild(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments().mid(1);
    QFile file(qEnvironmentVariable("LG_AMD_TEST_LOG"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append))
        return 2;
    const bool read = args.size() == 3 && args.first() == "--amd-input-sample";
    const bool brightness = read && args[2] == "brightness";
    if (!read && !ParseAmdInputTest(args))
        return 2;
    const int step = int(file.size());
    file.write(read ? (brightness ? "B" : "R") : "W");
    file.close();
    auto result = Reading(brightness);
    if (!read && args[3].startsWith('c'))
        result = {{"status", "target_unavailable"}, {"stage", "adl_selection"}, {"reason", "route_changed"}};
    else if (!read && args[3].startsWith('d'))
        result = {{"status", "target_unavailable"}, {"stage", "windows_selection"},
                  {"target", QJsonObject{{"status", "physical_unavailable"}, {"windows_error", 31}, {"id", "PRIVATE"}}}};
    else if (!read)
    {
        result = {{"status", "accepted"}, {"native_code", 0}, {"private", "PRIVATE"}};
        if (args[4] == "windows")
            result["target"] = Reading(false);
    }
    else if (args[1].startsWith('b'))
        result = {{"status", "ok"}, {"windows_display_number", "PRIVATE"}};
    else if (step == 4)
        QThread::msleep(6000); // Parent must retain driver result when this read exceeds its deadline.
    else if (step == 5)
        result["control"] = QJsonObject{{"read", false}, {"windows_error", 31}};
    else if (step == 10)
        result["control"] = QJsonObject{{"read", true}, {"value", 0x1111}};
    else if (step == 12 || step == 13)
        result = {{"status", "not_found"}};
    std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData();
    return 0;
}

void TestAmdTrace()
{
    QTemporaryDir dir;
    Check(dir.isValid(), "Could not create test folder");
    qputenv("LG_AMD_TEST_LOG", dir.filePath("operations").toUtf8());
    const QString identity(64, 'a');
    AmdInputTest test{6, 8, identity, "ddc2", AmdInput::DisplayPort, "HDMI 1",
                      {{"edid_valid", true}, {"manufacturer", "GSM"}, {"product_code", 0x1234}, {"id", "PRIVATE"}, {"adl_connector", "DisplayPort"}}};
    const auto first = RunAmdInputTest(test);
    Check(Log() == "RBWRBRB" && first["status"] == "accepted" && first["native_code"].toInt(-1) == 0 &&
              first["requested_packet"] == "0x6e 0x50 0x84 0x03 0xf4 0x00 0xd0 0x9d" &&
              first["adl_connector"] == "DisplayPort" && first["visible_before"] == "HDMI 1" && first["expected_standard_input"] == "0x0f",
          "DP return command or visible input lost after timeout");
    const auto before = first["before"].toObject();
    const auto after = first["after"].toObject();
    const auto settled = first["settled"].toObject();
    Check(before["0x60"].toObject()["value"] == 15 && before["windows_display_number"] == 2 &&
              before["product_code"] == "0x1234" && after["0x60"].toObject()["value"] == 15 &&
              after["brightness"].toObject()["process_status"] == "timed out" &&
              settled["0x60"].toObject()["windows_error"] == 31 &&
              settled["brightness"].toObject()["0x10"].toObject()["value"] == 68 &&
              before["end_ms"].toInteger() <= first["start_ms"].toInteger() &&
              first["end_ms"].toInteger() <= after["start_ms"].toInteger() &&
              after["end_ms"].toInteger() <= settled["start_ms"].toInteger(),
          "Lost raw readings, Windows errors or timing");
    test.method = "windows";
    test.destination = AmdInput::Hdmi1;
    const auto second = RunAmdInputTest(test);
    Check(Log() == "RBWRBRBRBWRBRB" && second["status"] == "accepted" && second["input"] == "0x11" &&
              second["windows_target"].toObject()["windows_display_number"] == 2 &&
              !second.contains("requested_packet") && second["after"].toObject()["0x60"].toObject()["value"] == 0x1111 &&
              second["settled"].toObject()["status"] == "not_found" &&
              second["settled"].toObject()["start_ms"].toInteger() - second["end_ms"].toInteger() >= 3000 &&
              second["physical_switch_verified"] == false, "Disappearance or nonstandard read misreported");
    test.destination = AmdInput::ReadOnly;
    const auto baseline = RunAmdInputTest(test);
    Check(AmdInputTestSummary(baseline).contains("0x0f"), "Baseline omitted the actual monitor reply");
    Check(Log() == "RBWRBRBRBWRBRBRB" && baseline["method"] == "read_only" && !baseline.contains("feature") &&
              baseline["baseline"].toObject()["0x60"].toObject()["value"] == 15,
          "Read-only test sent a switch or lost input");
    test.identity = QString(64, 'b');
    test.visibleBefore = "PRIVATE";
    const auto invalid = RunAmdInputTest(test);
    Check(AmdInputTestSummary(invalid).contains("Could not read") &&
              invalid["baseline"].toObject()["process_status"] == "invalid_response" &&
              !invalid["baseline"].toObject().contains("0x60"), "Malformed reply accepted as a reading");
    test.destination = AmdInput::Hdmi1;
    test.identity = QString(64, 'c');
    const auto moved = RunAmdInputTest(test);
    test.identity = QString(64, 'd');
    const auto unavailable = RunAmdInputTest(test);
    Check(moved["status"] == "target_unavailable" && moved["stage"] == "adl_selection" &&
              moved["reason"] == "route_changed" && !moved.contains("after") &&
              unavailable["status"] == "target_unavailable" && unavailable["stage"] == "windows_selection" &&
              unavailable["windows_target"].toObject()["windows_error"] == 31 && !unavailable.contains("after"),
          "Lost the reason for refusing a write");
    DiagnosticSnapshot snapshot;
    snapshot.amdInputTests = {first, second, baseline, invalid, moved, unavailable};
    const auto json = FormatDesktopDiagnostics(snapshot, {}, false);
    Check(!json.contains("PRIVATE") && !json.contains(identity) &&
              QJsonDocument::fromJson(json.toUtf8()).object()["amd_input_tests"].toArray() == snapshot.amdInputTests,
          "Exported trace lost data or leaked private driver output");
    qunsetenv("LG_AMD_TEST_LOG");
}
