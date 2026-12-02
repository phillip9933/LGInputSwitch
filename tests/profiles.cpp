#include "../desktop/profiles.h"
#include "../desktop/diagnostics.h"
#include "../desktop/monitor_inputs.h"
#include "../desktop/input_models.h"
#include "../desktop/windows_monitors.h"
#include <QApplication>
#include <iostream>

static void check(bool value, const char *message)
{
    if (!value)
    {
        std::cerr << message << '\n';
        std::exit(1);
    }
}
static DesktopWorkspace fixture()
{
    auto w = MigrateDesktopConfig(DesktopConfig{});
    auto &first = w.monitors[0];
    first.identity = QString(64, 'a');
    first.route = {"Main", 0, 3, true, first.identity};
    const auto firstId = first.id;
    auto second = first;
    second.id = "monitor-2";
    second.name = "Side";
    second.identity = QString(64, 'b');
    second.route = {"Side", 0, 9, true, second.identity};
    second.source = "0x50"; // retained LG source is ignored by standard switching
    second.method = "standard";
    second.inputs[0].code = "0x11";
    w.monitors.push_back(second);
    auto &p = w.profiles[0];
    p.monitors.push_back(second.id);
    for (auto &a : p.actions)
        a.inputs[second.id] = second.inputs[0].id;
    auto side = p;
    side.id = "side";
    side.name = "Side only";
    side.monitors = {second.id};
    side.cycleShortcut.clear();
    side.previousShortcut.clear();
    for (auto &a : side.actions)
    {
        a.inputs.remove(firstId);
        a.shortcut.clear();
    }
    w.profiles.push_back(side);
    return w;
}
static void temporaryInputRecovery()
{
    auto w = MigrateDesktopConfig(DesktopConfig{});
    auto &monitor = w.monitors[0];
    const auto monitorId = monitor.id;
    const auto inputs = monitor.inputs;
    auto &profile = w.profiles[0];
    profile.actions[0].name = "Work PC"; // Custom scene names must survive.
    profile.actions[0].shortcut = "CTRL+ALT+F10";
    profile.actions[1].enabled = false;
    const auto actionId = profile.actions[0].id;
    const auto actionKey = profile.actions[0].shortcut;
    auto subset = inputs.mid(2);
    check(ApplyMonitorInputs(w, monitorId, {subset, "Synthetic subset", true}), "Missing inputs did not apply");
    check(!profile.actions[0].enabled && profile.actions[0].autoDisabled &&
              !profile.actions[1].enabled && !profile.actions[1].autoDisabled,
          "Automatic retirement lost the user's enabled/disabled choice");
    QString error;
    DesktopWorkspace loaded;
    check(ParseWorkspace(WorkspaceJson(w), loaded, error), "Missing-input recovery did not survive a save/load");
    check(ApplyMonitorInputs(loaded, monitorId, {inputs, "Synthetic full list", true}), "Returning inputs did not apply");
    const auto &restored = loaded.profiles[0].actions;
    check(restored[0].enabled && !restored[0].autoDisabled && restored[0].id == actionId &&
              restored[0].name == "Work PC" && restored[0].shortcut == actionKey &&
              !restored[1].enabled && restored.size() == inputs.size(),
          "Input return lost a custom action or re-enabled an intentionally disabled action");
    check(ValidateWorkspace(loaded, error), qPrintable(error));
    // A shortcut may have been assigned to another action while this one was hidden.
    w.profiles[0].actions[2].shortcut = actionKey;
    check(ApplyMonitorInputs(w, monitorId, {inputs, "Full list", true}) &&
              !w.profiles[0].actions[0].enabled && w.profiles[0].actions[0].autoDisabled &&
              ValidateWorkspace(w, error), "Recovery stole a shortcut or made the workspace invalid");
    // Recover groups only when all of their missing mappings return.
    auto group = fixture();
    const auto firstId = group.monitors[0].id, secondId = group.monitors[1].id;
    const auto firstInputs = group.monitors[0].inputs, secondInputs = group.monitors[1].inputs;
    ApplyMonitorInputs(group, firstId, {firstInputs.mid(1), "Subset", true});
    ApplyMonitorInputs(group, secondId, {secondInputs.mid(1), "Subset", true});
    ApplyMonitorInputs(group, firstId, {firstInputs, "Full", true});
    check(!group.profiles[0].actions[0].enabled, "Group re-enabled before every target returned");
    DesktopWorkspace reloaded;
    check(ParseWorkspace(WorkspaceJson(group), reloaded, error), qPrintable(error));
    ApplyMonitorInputs(reloaded, secondId, {secondInputs, "Full", true});
    check(reloaded.profiles[0].actions[0].enabled && ValidateWorkspace(reloaded, error),
          "Grouped action did not recover after all inputs returned");
}
static void automaticInputs()
{
    auto caps = [](const QByteArray &text) {
        auto value = ParseDiagnosticCapabilities(text);
        value["read"] = true;
        return value;
    };
    auto w = MigrateDesktopConfig(DesktopConfig{});
    auto &dell = w.monitors[0];
    dell.name = "DELL S2722QC";
    dell.route.label = dell.name;
    dell.method = "standard";
    dell.inputs = DefaultMonitorInputs("standard");
    auto &profile = w.profiles[0];
    profile.actions.clear();
    for (const auto &input : dell.inputs)
        profile.actions.push_back({NewDesktopId(), input.label, {}, true, {{dell.id, input.id}}});
    profile.actions[2].shortcut = "CTRL+ALT+9";
    const auto hdmiId = dell.inputs[2].id, actionId = profile.actions[2].id;
    const auto read = InputsFromCapabilities(dell, caps("(vcp(60(1B 11 12)))"));
    check(read.complete && read.inputs.size() == 3 && read.inputs[2].label == "USB-C",
          "Dell advertised USB-C/HDMI inputs were not recognized");
    check(ApplyMonitorInputs(w, dell.id, read), "Auto setup did not replace the generic input list");
    check(w.monitors[0].inputs.size() == 3 && w.monitors[0].inputs[0].id == hdmiId,
          "Existing HDMI input ID was discarded");
    check(w.profiles[0].actions[2].id == actionId && w.profiles[0].actions[2].shortcut == "CTRL+ALT+9",
          "Existing action/shortcut was lost");
    check(!w.profiles[0].actions[0].enabled && w.profiles[0].actions[0].inputs.value(dell.id).isEmpty(),
          "Missing DisplayPort action was left active");
    QString error;
    check(ValidateWorkspace(w, error), "Retired actions cannot be saved for later review");
    const auto persisted = WorkspaceJson(w);
    DesktopWorkspace roundtrip;
    check(ParseWorkspace(persisted, roundtrip, error) && roundtrip.monitors[0].autoInputs,
          "Automatic-input preference did not roundtrip");
    check(!ApplyMonitorInputs(w, dell.id, read) && WorkspaceJson(w) == persisted,
          "Repeated reads recreate IDs/actions or dirty unchanged settings");
    auto unavailable = InputsFromCapabilities(w.monitors[0], QJsonObject{{"read", false}});
    check(!ApplyMonitorInputs(w, dell.id, unavailable) && WorkspaceJson(w) == persisted,
          "Failed capability read damaged existing mappings");
    auto empty = InputsFromCapabilities(w.monitors[0], caps("(vcp(60()))"));
    check(!empty.complete && !ApplyMonitorInputs(w, dell.id, empty),
          "Empty list erased known input mappings");
    w.monitors[0].autoInputs = false;
    check(!ApplyMonitorInputs(w, dell.id, read), "Automatic reads overwrote a manual mapping");
    auto generic = w.monitors[0];
    generic.name = generic.route.label = "Other brand";
    generic.inputs = DefaultMonitorInputs("standard");
    check(InputsFromCapabilities(generic, caps("(vcp(60(1b)))")).inputs[0].label != "USB-C",
          "Dell USB-C code was treated as universal");
    auto lg = MigrateDesktopConfig(DesktopConfig{});
    const auto lgRead = InputsFromCapabilities(lg.monitors[0], caps("(vcp(60(11 12 0F 10) F4))"));
    check(lgRead.complete && lgRead.inputs.size() == 4 && lgRead.inputs[1].label == "USB-C" &&
              lgRead.inputs[1].code == "0xd1",
          "LG standard port list did not retain configured alternate mapping");
    check(!InputsFromCapabilities(lg.monitors[0], caps("(vcp(60(0F 1B)))")).complete,
          "Unmapped LG input received a guessed alternate code");
    check(InputsFromCapabilities(lg.monitors[0], caps("(vcp(F4(90 D0 E0)))"))
              .inputs[2]
              .label.startsWith("Input 0x"),
          "Unknown advertised LG value was assigned a guessed port name");
    auto custom = DesktopConfig{};
    custom.inputs[0].code = "0x1234";
    check(!MigrateDesktopConfig(custom).monitors[0].autoInputs,
          "Custom legacy mapping was opted into destructive automatic replacement");
    QByteArray tooMany("(vcp(60(");
    for (int i = 0; i < 65; ++i)
        tooMany += QByteArray::number(i, 16) + ' ';
    tooMany += ")))";
    check(!InputsFromCapabilities(generic, caps(tooMany)).complete, "Oversized input list was applied");
}
static void thunderboltInputs()
{
    auto caps = [](const QByteArray &text) {
        auto value = ParseDiagnosticCapabilities(text);
        value["read"] = true;
        return value;
    };
    auto edid = [](const QByteArray &model, unsigned int manufacturer = 0x1e6d, int product = 0) {
        QByteArray bytes(128, '\0');
        bytes.replace(0, 8, QByteArray::fromHex("00ffffffffffff00"));
        bytes[8] = char(manufacturer >> 8);
        bytes[9] = char(manufacturer & 0xff);
        bytes[10] = char(product & 0xff);
        bytes[11] = char(product >> 8);
        bytes.replace(54, 5, QByteArray::fromHex("000000fc00"));
        bytes.replace(59, 13, model.leftJustified(13, ' '));
        unsigned int sum = 0;
        for (int i = 0; i < 127; ++i)
            sum += static_cast<unsigned char>(bytes[i]);
        bytes[127] = char(-sum);
        return bytes;
    };
    check(MonitorInputProfileFromEdid(edid("40U990A-W\n")) == Lg40U990AInputProfile &&
              MonitorInputProfileFromEdid(edid("40U990A", 0x30e4)) == Lg40U990AInputProfile &&
              MonitorInputProfileFromEdid(edid("LG ULTRAFINE", 0x1e6d, 0x9eba)) == Lg40U990AInputProfile,
          "LG EDID model descriptor did not select the Thunderbolt profile");
    check(MonitorInputProfileFromEdid(edid("LG ULTRAFINE", 0x1e6d, 0x9ebb)).isEmpty() &&
              MonitorInputProfileFromEdid(edid("LG ULTRAFINE", 0x10ac, 0x9eba)).isEmpty() &&
              KnownMonitorInputProfile("LG ULTRAFINE").isEmpty(),
          "Generic UltraFine name or another manufacturer's product selected Thunderbolt");
    check(InputsFromCapabilities(MigrateDesktopConfig(DesktopConfig{}).monitors[0],
              caps("(model(U990A)vcp(60(0F 10 11 12) F4))")).inputs.size() == 5,
          "Reported U990A capabilities alias failed to select the Thunderbolt profile");
    auto corrupt = edid("40U990A-W");
    corrupt[127] = char(corrupt[127] + 1);
    check(MonitorInputProfileFromEdid(corrupt).isEmpty() &&
              MonitorInputProfileFromEdid(edid("40U990A-W", 0x10ac)).isEmpty() &&
              MonitorInputProfileFromEdid(edid("40U990B-W")).isEmpty() &&
              MonitorInputProfileFromEdid(QByteArray()).isEmpty(),
          "Invalid EDID or a different manufacturer/model selected the Thunderbolt profile");
    const auto discovery = ParseDesktopDiscovery(
        "Display 1\n I2C bus: /dev/i2c-5\n Monitor: GSM:40U990A:synthetic-one\n"
        "Display 2\n I2C bus: /dev/i2c-6\n Model: LG 40U990A-W\n"
        "Display 3\n I2C bus: /dev/i2c-7\n Model: 40U990B-W\n");
    check(discovery.monitors.size() == 3 &&
              discovery.monitors[0].inputProfile == Lg40U990AInputProfile &&
              discovery.monitors[1].inputProfile == Lg40U990AInputProfile &&
              discovery.monitors[2].inputProfile.isEmpty(),
          "Linux discovery selected the wrong monitor input profile");
    const auto defaults = DefaultMonitorInputs("lg", Lg40U990AInputProfile);
    check(defaults.size() == 5 && defaults[1].code == "0xD1" &&
              defaults[4].label == "Thunderbolt" && defaults[4].code == "0xD2" &&
              !defaults[4].id.isEmpty() && defaults[4].shortcut.isEmpty() &&
              DefaultMonitorInputs("lg").size() == 4 &&
              DefaultMonitorInputs("standard", Lg40U990AInputProfile).size() == 4,
          "Model presets replaced USB-C or applied LG Thunderbolt to unrelated methods/models");

    auto w = MigrateDesktopConfig(DesktopConfig{});
    auto &monitor = w.monitors[0];
    const auto monitorId = monitor.id;
    // A user-editable name is deliberately insufficient for model selection.
    monitor.name = monitor.route.label = "LG 40U990A-W";
    check(!InputsFromCapabilities(monitor, {{"read", false}}).complete,
          "Saved monitor name was trusted as hardware model identification");
    monitor.route = discovery.monitors[0];
    monitor.identity = monitor.route.identity;
    monitor.inputs[1].label = "My USB-C laptop";
    const auto usbId = monitor.inputs[1].id;
    const auto actionId = w.profiles[0].actions[1].id;
    const auto shortcut = w.profiles[0].actions[1].shortcut;
    const auto fallback = InputsFromCapabilities(monitor, {{"read", false}});
    check(fallback.complete && fallback.inputs.size() == 5 &&
              ApplyMonitorInputs(w, monitorId, fallback),
          "Known model did not gain Thunderbolt when capabilities were unavailable");
    check(monitor.inputs[1].id == usbId && monitor.inputs[1].code == "0xD1" &&
              monitor.inputs[1].label == "My USB-C laptop" &&
              w.profiles[0].actions[1].id == actionId &&
              w.profiles[0].actions[1].shortcut == shortcut &&
              w.profiles[0].actions[1].inputs.value(monitorId) == usbId,
          "Adding Thunderbolt damaged an existing input, action or shortcut");
    const auto &action = w.profiles[0].actions.back();
    check(action.name == "Thunderbolt" && action.shortcut.isEmpty() && action.enabled &&
              FindMonitorInput(monitor, action.inputs.value(monitorId))->code == "0xd2",
          "Single-monitor profile did not gain a separate Thunderbolt action");
    const auto persisted = WorkspaceJson(w);
    check(!ApplyMonitorInputs(w, monitorId, InputsFromCapabilities(monitor, {{"read", false}})) &&
              WorkspaceJson(w) == persisted,
          "Repeated model detection recreated Thunderbolt input/action IDs");
    QString error;
    DesktopWorkspace restored;
    check(ValidateWorkspace(w, error) && ParseWorkspace(persisted, restored, error) &&
              WorkspaceJson(restored) == persisted && restored.monitors[0].route.inputProfile.isEmpty(),
          "Thunderbolt settings did not roundtrip or live model metadata was restored from disk");

    int sent = 0;
    const auto result = SendProfileAction(w, w.profiles[0].id, action.id, discovery, {}, {},
        [&](const DesktopConfig &config, const QString &code) {
            ++sent;
            check(config.method == "lg" && config.source == "0x50" && code == "0xd2" &&
                      config.display == 5 && config.bus,
                  "Thunderbolt action sent the wrong method, source, input or target");
            return lg::SwitchResult{lg::SwitchStatus::CommandSent, 0, "Synthetic send"};
        });
    check(result.complete() && sent == 1, "Thunderbolt action was not dispatched exactly once");

    // Manual mode and an already-working custom D2 mapping must remain intact.
    auto manual = restored;
    manual.monitors[0].autoInputs = false;
    manual.monitors[0].route = discovery.monitors[0];
    const auto manualBefore = WorkspaceJson(manual);
    check(!ApplyMonitorInputs(manual, monitorId, fallback) && WorkspaceJson(manual) == manualBefore,
          "Thunderbolt model detection overwrote manual settings");
    monitor.inputs.back().label = "Work laptop";
    check(!ApplyMonitorInputs(w, monitorId, InputsFromCapabilities(monitor, {{"read", false}})) &&
              monitor.inputs.back().label == "Work laptop",
          "An existing custom Thunderbolt label was overwritten");

    auto generic = MigrateDesktopConfig(DesktopConfig{}).monitors[0];
    const auto standardList = caps("(model(40U990A)vcp(60(0F 10 11 12) F4))");
    const auto detected = InputsFromCapabilities(generic, standardList);
    check(detected.complete && detected.inputs.size() == 5 &&
              detected.inputs[1].code == "0xd1" && detected.inputs.back().code == "0xd2",
          "Capabilities model fallback failed to add a separate Thunderbolt port");
    const auto direct = InputsFromCapabilities(generic, caps("(model(40U990A-W)vcp(F4(90 D0 D2)))"));
    check(direct.complete && direct.inputs.size() == 3 && direct.inputs.back().label == "Thunderbolt",
          "Advertised D2 was duplicated or left with a numeric label on the known model");
    const auto other = InputsFromCapabilities(generic, caps("(model(40U990B-W)vcp(F4(D2)))"));
    check(other.inputs.size() == 1 && other.inputs[0].label == "Input 0xd2",
          "Thunderbolt code/name was applied to an unknown LG model");
    generic.method = "standard";
    const auto standard = InputsFromCapabilities(generic, standardList);
    check(standard.complete && standard.inputs.size() == 4 && standard.inputs[0].code == "0x0f",
          "LG Thunderbolt override changed standard DDC/CI inputs");
}
static void nativeProfiles()
{
    auto w = MigrateDesktopConfig(DesktopConfig{});
    auto &monitor = w.monitors[0];
    monitor.method = "standard";
    monitor.identity = QString(64, 'a');
    monitor.route = {"Dock monitor", -1, 6, false, monitor.identity};
    monitor.route.transport = WindowsDdcTransport;
    monitor.route.nativeDisplay = "\\\\.\\DISPLAY6";
    monitor.inputs = DefaultMonitorInputs("standard");
    auto &profile = w.profiles[0];
    profile.actions.clear();
    for (const auto &input : monitor.inputs)
        profile.actions.push_back({NewDesktopId(), input.label, {}, true, {{monitor.id, input.id}}});
    QString error;
    check(ValidateWorkspace(w, error), qPrintable(error));
    const auto json = WorkspaceJson(w);
    DesktopWorkspace restored;
    check(json["version"] == 4 && ParseWorkspace(json, restored, error) &&
              WorkspaceJson(restored) == json && restored.monitors[0].route.transport == WindowsDdcTransport,
          "Native connection was dropped or saved in an older schema that would misroute commands");
    auto old = json; old["version"] = 3;
    check(!ParseWorkspace(old, restored, error), "Native route was accepted under the old AMD-only schema");
    Discovery live;
    auto moved = monitor.route;
    moved.display = 9;
    moved.nativeDisplay = "\\\\.\\DISPLAY9";
    live.monitors = {moved};
    int sent = 0;
    const auto result = SendProfileAction(w, profile.id, profile.actions[0].id, live, {}, {},
        [&](const DesktopConfig &config, const QString &code) {
            ++sent;
            check(config.transport == WindowsDdcTransport && config.nativeDisplay == moved.nativeDisplay &&
                      config.targetIdentity == monitor.identity && config.adapter == -1 && config.display == 9 &&
                      config.source == "0x51" && code == "0x0f",
                  "Profile lost the native target, identity or standard source after reconnect");
            return lg::SwitchResult{lg::SwitchStatus::CommandSent, 0, "Synthetic native write"};
        });
    check(result.complete() && sent == 1, "Native profile did not dispatch to its live connection");
    const auto report = ProfileCommandDiagnostics(w, result)["monitors"].toArray()[0].toObject();
    check(report["transport"] == "windows-ddc" && report["windows_display"] == "\\\\.\\DISPLAY9",
          "Command diagnostics did not identify the native Windows transport");
    live.monitors[0].transport.clear(); // Same EDID, different backend must require reconnect.
    check(!ResolveSavedMonitor(monitor, live).available,
          "Saved native connection silently changed into an AMD connection");
    auto invalid = w;
    invalid.monitors[0].route.transport = "PRIVATE unsupported";
    check(!ValidateWorkspace(invalid, error), "Unsupported transport was persisted");
}
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setOrganizationName("LGInputSwitchProfileTests");
    app.setApplicationName("Profiles");
    QTemporaryDir temp;
    check(temp.isValid(), "Temporary directory unavailable");
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temp.path());
    automaticInputs();
    temporaryInputRecovery();
    thunderboltInputs();
    nativeProfiles();
    DesktopConfig legacy;
    legacy.adapter = 4;
    legacy.display = 5;
    legacy.source = "0x51";
    legacy.appearance = "dark";
    legacy.previousShortcut = "CTRL+ALT+9";
    legacy.inputs = {{"Custom", "0x1234", "CTRL+ALT+6", true}, {"Disabled", "0xF1", "", false}};
    const auto migrated = MigrateDesktopConfig(legacy);
    check(migrated.profiles.size() == 1 && migrated.monitors.size() == 1 &&
              migrated.monitors[0].route.adapter == 4 && migrated.monitors[0].route.display == 5 &&
              migrated.monitors[0].source == "0x51" && migrated.monitors[0].inputs[0].code == "0x1234" &&
              migrated.profiles[0].actions[0].shortcut == "CTRL+ALT+6" &&
              !migrated.profiles[0].actions[1].enabled &&
              migrated.profiles[0].previousShortcut == "CTRL+ALT+9" &&
              migrated.preferences.appearance == "dark",
          "Legacy configuration was not migrated losslessly");
    check(migrated.profiles[0].id == "default" && migrated.profiles[0].actions[0].id.startsWith("input-"),
          "Legacy Plasma IDs not retained");
    QString error;
    const auto standardDefaults = DefaultMonitorInputs("standard");
    check(standardDefaults.size() == 4 && standardDefaults[0].code == "0x0f" &&
              standardDefaults[2].code == "0x11" && !standardDefaults[0].id.isEmpty(),
          "Standard input presets are not usable");
    auto winLegacy = legacy;
    winLegacy.cycleShortcut = "WIN+ALT+F8";
    check(MigrateDesktopConfig(winLegacy).profiles[0].cycleShortcut.contains("META"),
          "Legacy Windows modifier did not migrate to portable Qt keys");
    auto w = fixture();
    w.preferences.systemAccent = true;
    check(ValidateWorkspace(w, error), qPrintable(error));
    DesktopWorkspace parsed;
    check(ParseWorkspace(WorkspaceJson(w), parsed, error) && WorkspaceJson(w) == WorkspaceJson(parsed),
          "Workspace JSON roundtrip failed");
    const auto storage = temp.filePath("profiles.json");
    check(SaveDesktopWorkspace(w, error, storage), "Atomic profile save failed");
    QString warning;
    WorkspaceLoadStatus loadStatus;
    const auto loaded = LoadDesktopWorkspace(warning, storage, &loadStatus);
    check(loadStatus == WorkspaceLoadStatus::Loaded, "Successful load status missing");
    check(warning.isEmpty() && WorkspaceJson(w) == WorkspaceJson(loaded), "Saved workspace did not load");
    DesktopWorkspace oversized;
    QStringList members;
    QMap<QString, QString> inputs;
    for (int index = 0; index < 16; ++index)
    {
        SavedMonitor monitor;
        monitor.id = NewDesktopId();
        monitor.name = QString("Display %1").arg(index + 1);
        monitor.inputs = DefaultMonitorInputs("lg");
        members.append(monitor.id);
        inputs.insert(monitor.id, monitor.inputs.front().id);
        oversized.monitors.append(monitor);
    }
    for (int index = 0; index < 32; ++index)
    {
        MonitorProfile profile;
        profile.id = NewDesktopId();
        profile.name = QString("Profile %1").arg(index + 1);
        profile.monitors = members;
        for (int row = 0; row < 64; ++row)
            profile.actions.append({NewDesktopId(), QString("Action %1").arg(row + 1), {}, true, inputs});
        oversized.profiles.append(profile);
    }
    oversized.activeProfile = oversized.profiles.front().id;
    check(ValidateWorkspace(oversized, error), qPrintable(error));
    check(!SaveDesktopWorkspace(oversized, error, storage) && error.contains("2 MiB"),
          "Oversized workspace passed save validation");
    const auto preserved = LoadDesktopWorkspace(warning, storage, &loadStatus);
    check(loadStatus == WorkspaceLoadStatus::Loaded && WorkspaceJson(w) == WorkspaceJson(preserved),
          "Oversized save replaced the last readable workspace");
    QFile corrupt(storage);
    check(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate), "Corrupt fixture failed");
    corrupt.write("{broken");
    corrupt.close();
    LoadDesktopWorkspace(warning, storage, &loadStatus);
    check(loadStatus == WorkspaceLoadStatus::Blocked, "Corrupt config did not block switching");
    error.clear();
    check(!SaveDesktopWorkspace(w, error, storage), "Corrupt config was overwritten");
    check(corrupt.open(QIODevice::ReadOnly) && corrupt.readAll() == "{broken",
          "Corrupt data was not preserved");
    corrupt.close();
    auto json = WorkspaceJson(w);
    json["version"] = 999;
    check(!ParseWorkspace(json, parsed, error), "Future schema was accepted");
    check(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate), "Future fixture unavailable");
    corrupt.write(QJsonDocument(json).toJson()); corrupt.close();
    LoadDesktopWorkspace(warning, storage, &loadStatus);
    check(loadStatus == WorkspaceLoadStatus::Blocked && !SaveDesktopWorkspace(w, error, storage),
          "Future configuration was not protected");
    check(SafeDesktopShortcut("F8") && SafeDesktopShortcut("Ctrl+Home") &&
              !SafeDesktopShortcut("A") && !SafeDesktopShortcut("Shift+A"),
          "Unsafe typing shortcuts were accepted");
    auto unsafe = w;
    unsafe.profiles[0].actions[0].shortcut = "A";
    check(ParseWorkspace(WorkspaceJson(unsafe), parsed, error), "Old unsafe shortcut blocked profile recovery");
    check(!SaveDesktopWorkspace(unsafe, error, temp.filePath("unsafe.json")) && error.contains("Ctrl, Alt or Meta"),
          "Unsafe shortcut was saved or its repair message was unclear");
    auto bad = w;
    bad.profiles[1].actions[0].shortcut = bad.profiles[0].actions[0].shortcut;
    check(!ValidateWorkspace(bad, error), "Cross-profile shortcut conflict accepted");
    bad = w;
    bad.profiles[0].actions[0].inputs.remove("monitor-2");
    check(!ValidateWorkspace(bad, error), "Incomplete action mapping accepted");
    bad = w;
    bad.profiles[0].actions[0].inputs["monitor-2"] = "missing";
    check(!ValidateWorkspace(bad, error), "Dangling input ID accepted");
    bad = w;
    bad.profiles[0].monitors.push_back("monitor-1");
    check(!ValidateWorkspace(bad, error), "Duplicate group member accepted");
    bad = w;
    bad.monitors[0].inputs[0].code = "0x10000";
    check(!ValidateWorkspace(bad, error), "Invalid input code accepted");
    bad = w;
    bad.monitors[1].identity = bad.monitors[0].identity;
    check(!ValidateWorkspace(bad, error), "Duplicate physical definition accepted");

    Discovery discovery{{w.monitors[0].route, w.monitors[1].route}, {}};
    discovery.monitors[0].display = 17; // stable identity follows new bus index
    auto resolution = ResolveSavedMonitor(w.monitors[0], discovery);
    check(resolution.available && resolution.target.display == 17,
          "Stable identity did not follow reconnect");
    auto replacement = discovery;
    replacement.monitors[0].identity = QString(64, 'c');
    check(!ResolveSavedMonitor(w.monitors[0], replacement).available,
          "Replacement monitor inherited a saved route");
    auto duplicate = discovery;
    duplicate.monitors.push_back(discovery.monitors[0]);
    duplicate.monitors.back().display = 23;
    check(!ResolveSavedMonitor(w.monitors[0], duplicate).available,
          "Ambiguous identity was silently selected");
    auto uncertain = w.monitors[0];
    uncertain.identity.clear();
    check(!ResolveSavedMonitor(uncertain, discovery).available, "Unidentified monitor was silently rebound");
    QMap<QString, DesktopMonitor> confirmed{{uncertain.id, discovery.monitors[0]}};
    check(ResolveSavedMonitor(uncertain, discovery, confirmed).available, "Explicit confirmation ignored");
    check(!ResolveSavedMonitor(uncertain, replacement, confirmed).available,
          "Confirmation followed a replacement");
    const auto brief =
        ParseDesktopDiscovery("Invalid display\n I2C bus: /dev/i2c-2\n Monitor: LCD:Internal:X\n"
                              "Display 1\n I2C bus: /dev/i2c-7\n Monitor: GSM:LG 1:SERIAL1\n"
                              "Display 2\n I2C bus: /dev/i2c-8\n Monitor: GSM:LG 2:SERIAL2\n");
    check(brief.monitors.size() == 2 && brief.monitors[0].display == 7 &&
              !brief.monitors[0].identity.isEmpty() && !brief.monitors[0].label.contains("SERIAL"),
          "Identity discovery leaked serials or included invalid displays");
    QByteArray edid(128, '\0');
    edid.replace(0, 8, QByteArray::fromHex("00ffffffffffff00"));
    unsigned sum = 0;
    for (int i = 0; i < 127; ++i)
        sum += static_cast<unsigned char>(edid[i]);
    edid[127] = char(-sum);
    check(MonitorIdentity(edid).size() == 64 &&
              MonitorIdentity(edid + QByteArray(128, '\x12')) == MonitorIdentity(edid),
          "EDID base identity incorrect");
    edid[20] = 1;
    check(MonitorIdentity(edid).isEmpty(), "Broken EDID checksum accepted");

    QVector<QPair<int, QString>> sends;
    auto sender = [&](const DesktopConfig &c, const QString &code) {
        sends.push_back({c.display, code});
        check(c.source == (c.display == 9 ? "0x51" : "0x50"), "Monitor-specific source was lost");
        return lg::SwitchResult{lg::SwitchStatus::CommandSent, 0, "Sent"};
    };
    const auto profileId = w.profiles[0].id, firstAction = w.profiles[0].actions[0].id,
               secondAction = w.profiles[0].actions[1].id;
    const QString backendError = "ddcutil is unavailable. Install ddcutil and try again.";
    const auto unavailable = SendProfileAction(w, profileId, firstAction, discovery, {}, {},
        [](const DesktopConfig &, const QString &) -> lg::SwitchResult {
            check(false, "Unavailable discovery reached the sender"); return {};
        }, [&] { return Discovery{{}, backendError}; });
    check(!unavailable.monitors.isEmpty() && unavailable.monitors[0].status == backendError,
          "Discovery failure was replaced with a misleading identity error");
    auto first = SendProfileAction(w, profileId, firstAction, discovery, {}, {}, sender);
    check(first.complete() && sends.size() == 2 && sends[0] == qMakePair(17, QString("0xD0")) &&
              sends[1] == qMakePair(9, QString("0x11")),
          "Grouped action did not dispatch distinct monitor mappings");
    int enumeration = 0;
    QVector<int> liveRoutes;
    const auto changing = SendProfileAction(
        w, profileId, firstAction, {}, {}, {},
        [&](const DesktopConfig &c, const QString &) {
            liveRoutes.push_back(c.display);
            return lg::SwitchResult{lg::SwitchStatus::CommandSent, 0, "Sent"};
        },
        [&] {
            auto current = discovery;
            if (++enumeration > 1)
                current.monitors[1].display = 20;
            return current;
        });
    check(changing.complete() && liveRoutes == QVector<int>{17, 20},
          "Topology change between group commands reused a stale route");
    ProfileSession session;
    session.accept(w, first);
    check(session.previous(profileId).isEmpty() && session.cycle(w.profiles[0]) == secondAction,
          "First action history/cycle incorrect");
    auto failing = [&](const DesktopConfig &c, const QString &code) {
        if (c.display == 9)
            return lg::SwitchResult{lg::SwitchStatus::TransportFailure, 87, "Failed"};
        return sender(c, code);
    };
    auto partial = SendProfileAction(w, profileId, secondAction, discovery, {}, {}, failing);
    check(!partial.complete() && partial.failedMonitors() == QStringList{"monitor-2"},
          "Partial failure was hidden");
    session.accept(w, partial);
    check(session.state(profileId).currentAction == firstAction && session.previous(profileId) == firstAction,
          "Partial group advanced history or lost restore action");
    sends.clear();
    auto retry =
        SendProfileAction(w, profileId, secondAction, discovery, {}, partial.failedMonitors(), sender);
    session.accept(w, retry, true);
    check(sends.size() == 1 && sends[0].first == 9 && session.state(profileId).pending.monitors.isEmpty() &&
              session.previous(profileId) == firstAction &&
              session.state(profileId).currentAction == secondAction,
          "Retry resent successes or did not commit completed group history");
    // Shared monitors invalidate the other profile's old group history.
    auto side = SendProfileAction(w, "side", w.profiles[1].actions[2].id, discovery, {}, {}, sender);
    session.accept(w, side);
    check(session.previous(profileId).isEmpty() && session.state(profileId).currentAction.isEmpty(),
          "Overlapping profile retained stale history");
    // Disjoint profiles retain independent history and cycle positions.
    auto disjoint = w;
    disjoint.profiles[0].monitors = {"monitor-1"};
    for (auto &a : disjoint.profiles[0].actions)
        a.inputs.remove("monitor-2");
    ProfileSession independent;
    independent.accept(disjoint,
                       SendProfileAction(disjoint, profileId, firstAction, discovery, {}, {}, sender));
    independent.accept(disjoint,
                       SendProfileAction(disjoint, profileId, secondAction, discovery, {}, {}, sender));
    independent.accept(disjoint, SendProfileAction(disjoint, "side", firstAction, discovery, {}, {}, sender));
    check(independent.previous(profileId) == firstAction &&
              independent.state("side").currentAction == firstAction,
          "Independent profile histories interfered");
    // Disconnected monitor must not stop later members or receive a command.
    sends.clear();
    auto disconnected = discovery;
    disconnected.monitors.removeFirst();
    const auto missing = SendProfileAction(w, profileId, firstAction, disconnected, {}, {}, sender);
    check(!missing.complete() && sends.size() == 1 && sends[0].first == 9,
          "Disconnected member blocked remaining group or received a write");
    sends.clear();
    check(SendProfileAction(w, "missing", firstAction, discovery, {}, {}, sender).monitors.isEmpty() &&
              sends.isEmpty(),
          "Unknown profile dispatched hardware commands");
    auto disabled = w;
    disabled.profiles[0].actions[0].enabled = false;
    check(SendProfileAction(disabled, profileId, firstAction, discovery, {}, {}, sender).monitors.isEmpty(),
          "Disabled action was dispatched");
    session.accept(w, first);
    session.accept(w, partial);
    auto edited = w;
    edited.monitors[1].source = "0x52";
    session.configurationChanged(w, edited);
    check(session.state(profileId).pending.monitors.isEmpty(), "Config edit retained a stale retry");
    auto diagnostic = QJsonDocument(ProfileCommandDiagnostics(w, partial)).toJson();
    check(!diagnostic.contains("Main") && !diagnostic.contains(firstAction.toUtf8()) &&
              !diagnostic.contains(w.monitors[0].identity.toUtf8()) && diagnostic.contains("0x00d1"),
          "Command diagnostic leaked identities/labels or lost input values");
    std::cout
        << "Profile migration, persistence, resolution, grouped dispatch, retry and history checks passed\n";
}
