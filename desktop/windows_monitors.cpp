#include "windows_monitors.h"
#include "monitor_identity.h"
#include "diagnostics.h"
#include "../core/input_value.h"

QString NativeWindowsAdapterKind(const QString &deviceId, const QString &description)
{
    const auto id = deviceId.toUpper();
    if (description.contains("DisplayLink", Qt::CaseInsensitive) || id.contains("VID_17E9"))
        return "displaylink";
    if (id.startsWith("PCI\\VEN_1002&"))
        return "amd";
    if (id.startsWith("PCI\\VEN_10DE&"))
        return "nvidia";
    if (id.startsWith("PCI\\VEN_8086&"))
        return "intel";
    return "other";
}

int NativeWindowsDisplayNumber(const QString &name)
{
    const QString prefix = "\\\\.\\DISPLAY";
    if (!name.startsWith(prefix))
        return -1;
    const auto suffix = name.mid(prefix.size());
    bool ok = false;
    const int number = suffix.toInt(&ok);
    return ok && number > 0 && number <= 9999 && QString::number(number) == suffix ? number : -1;
}
Discovery ParseNativeWindowsDiscovery(const QByteArray &json)
{
    Discovery result;
    if (json.size() > 262144)
        return result;
    const auto doc = QJsonDocument::fromJson(json);
    const auto monitors = doc.object()["monitors"].toArray();
    if (!doc.isObject() || monitors.size() > 32)
        return result;
    for (const auto &item : monitors)
    {
        const auto record = item.toObject();
        const auto name = record["windows_display"].toString();
        const auto identity = record["identity"].toString();
        const auto label = record["label"].toString();
        if (NativeWindowsDisplayNumber(name) < 0 || label.isEmpty() || label.size() > 256 ||
            !QRegularExpression("^[0-9a-f]{64}$").match(identity).hasMatch())
            continue;
        DesktopMonitor monitor{label, -1, NativeWindowsDisplayNumber(name), false, identity};
        monitor.transport = WindowsDdcTransport;
        monitor.nativeDisplay = name;
        monitor.hardware = record["hardware"].toObject();
        monitor.inputProfile = monitor.hardware["input_profile"].toString();
        result.monitors.push_back(monitor);
    }
    return result;
}
Discovery MergeWindowsDiscovery(Discovery amd, const Discovery &native)
{
    for (const auto &monitor : native.monitors)
    {
        int amdMatches = 0, nativeMatches = 0;
        for (const auto &candidate : amd.monitors)
            if (candidate.transport.isEmpty() && !monitor.identity.isEmpty() &&
                candidate.identity == monitor.identity)
                ++amdMatches;
        for (const auto &candidate : native.monitors)
            if (candidate.identity == monitor.identity)
                ++nativeMatches;
        // Keep AMD raw access for uniquely matched AMD monitors and retain
        // native routes for the other adapters, including NVIDIA.
        if (amdMatches == 1 && nativeMatches == 1 && monitor.hardware["adapter_kind"] == "amd")
            continue;
        amd.monitors.push_back(monitor);
    }
    if (!amd.monitors.isEmpty())
        amd.message = QString("%1 monitor connection(s) available. Dock connections use standard DDC/CI.")
                          .arg(amd.monitors.size());
    return amd;
}
lg::SwitchResult DispatchNativeWindowsInput(const DesktopConfig &config, const QString &code,
                                          const Discovery &live, const NativeMonitorWriter &write,
                                          const AlternateMonitorWriter &writeNvidia,
                                          const AlternateMonitorWriter &writeIntel, NativeSwitchScope scope)
{
    unsigned int value = 0;
    if (config.transport != WindowsDdcTransport ||
        (config.method != "standard" && config.method != "lg") ||
        NativeWindowsDisplayNumber(config.nativeDisplay) < 0 ||
        !QRegularExpression("^[0-9a-f]{64}$").match(config.targetIdentity).hasMatch() ||
        !ParseInputValue(code.toStdString(), 0xffff, value))
        return {lg::SwitchStatus::InvalidArgument, 87, "Invalid Windows monitor selection or input."};
    QVector<DesktopMonitor> matches;
    for (const auto &monitor : live.monitors)
        if (monitor.transport == WindowsDdcTransport && monitor.nativeDisplay == config.nativeDisplay &&
            monitor.identity == config.targetIdentity)
            matches.push_back(monitor);
    if (matches.size() != 1)
        return {lg::SwitchStatus::TransportFailure, 1167,
                "Windows monitor disconnected, changed or ambiguous. Refresh and reconnect it."};
    const auto &target = matches.front();
    if (scope == NativeSwitchScope::IntelAlternate &&
        (config.method != "lg" || target.hardware["adapter_kind"] != "intel"))
        return {lg::SwitchStatus::InvalidArgument, 87,
                "This command requires LG alternate switching on an Intel display."};
    if (config.method == "lg")
    {
        unsigned int address = 0;
        if (!ParseInputValue(config.source.toStdString(), 0xff, address))
            return {lg::SwitchStatus::InvalidArgument, 87, "Invalid LG source address."};
        const lg::InputCommand command{address, 0xf4u, value};
        if (target.hardware["adapter_kind"] == "intel")
        {
            if (writeIntel)
                return writeIntel(target, command);
            return {lg::SwitchStatus::TransportFailure, 50, "Intel IGCL writer unavailable."};
        }
        if (target.hardware["adapter_kind"] != "nvidia" || !writeNvidia)
            return {lg::SwitchStatus::InvalidArgument, 50,
                    "This connection cannot send LG alternate commands with a custom source address. "
                    "Use an alternate-capable display connection."};
        return writeNvidia(target, command);
    }
    if (!write)
        return {lg::SwitchStatus::InvalidArgument, 87, "Windows DDC/CI writer unavailable."};
    return write(target, value);
}

#ifdef Q_OS_WIN
#include "windows_vcp.h"
#include <physicalmonitorenumerationapi.h>
#include <setupapi.h>
#include <algorithm>
#include <iostream>
#include <memory>
#include <vector>
#include "nvapi_ddc.h"
#include "process.h"
#include "../platform/windows/intel_igcl.h"

namespace
{
QByteArray InterfaceEdid(const wchar_t *path)
{
    const auto set = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    if (set == INVALID_HANDLE_VALUE)
        return {};
    SP_DEVICE_INTERFACE_DATA interfaceData{};
    interfaceData.cbSize = sizeof(interfaceData);
    SP_DEVINFO_DATA device{};
    device.cbSize = sizeof(device);
    QByteArray edid;
    if (SetupDiOpenDeviceInterfaceW(set, path, 0, &interfaceData))
    {
        DWORD bytes = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, nullptr, 0, &bytes, nullptr);
        if (bytes >= sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) && bytes <= 65536)
        {
            std::vector<unsigned char> buffer(bytes);
            auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(buffer.data());
            detail->cbSize = sizeof(*detail);
            if (SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, detail, bytes, nullptr, &device))
            {
                const auto key = SetupDiOpenDevRegKey(set, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
                if (key != INVALID_HANDLE_VALUE)
                {
                    DWORD length = 0, type = 0;
                    if (RegQueryValueExW(key, L"EDID", nullptr, &type, nullptr, &length) == ERROR_SUCCESS &&
                        type == REG_BINARY && length >= 128 && length <= 16384)
                    {
                        edid.resize(int(length));
                        if (RegQueryValueExW(key, L"EDID", nullptr, &type,
                                            reinterpret_cast<BYTE *>(edid.data()), &length) != ERROR_SUCCESS ||
                            type != REG_BINARY)
                            edid.clear();
                        else
                            edid.resize(int(length));
                    }
                    RegCloseKey(key);
                }
            }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return edid;
}
struct NativeRecord
{
    DesktopMonitor target;
    HMONITOR handle = nullptr;
    QString monitorInterface;
};
struct Inventory
{
    QVector<NativeRecord> records;
    int visited = 0;
    bool complete = false;
};
QVector<DISPLAY_DEVICEW> ActiveDevices(const wchar_t *name)
{
    QVector<DISPLAY_DEVICEW> devices;
    for (DWORD index = 0; index < 16; ++index)
    {
        DISPLAY_DEVICEW device{};
        device.cb = sizeof(device);
        if (!EnumDisplayDevicesW(name, index, &device, EDD_GET_DEVICE_INTERFACE_NAME))
            break;
        if (device.StateFlags & DISPLAY_DEVICE_ACTIVE)
            devices.push_back(device);
    }
    return devices;
}
QString AdapterKind(const QString &display)
{
    for (DWORD index = 0; index < 32; ++index)
    {
        DISPLAY_DEVICEW adapter{};
        adapter.cb = sizeof(adapter);
        if (!EnumDisplayDevicesW(nullptr, index, &adapter, 0))
            break;
        if (QString::fromWCharArray(adapter.DeviceName) != display)
            continue;
        return NativeWindowsAdapterKind(QString::fromWCharArray(adapter.DeviceID),
                                        QString::fromWCharArray(adapter.DeviceString));
    }
    return "other";
}
BOOL CALLBACK ReadDisplay(HMONITOR handle, HDC, LPRECT, LPARAM raw)
{
    auto &inventory = *reinterpret_cast<Inventory *>(raw);
    if (++inventory.visited > 32)
        return FALSE;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(handle, reinterpret_cast<MONITORINFO *>(&info)))
        return TRUE;
    const auto devices = ActiveDevices(info.szDevice);
    if (devices.size() != 1 || devices.front().DeviceID[0] == L'\0')
        return TRUE; // No physical identity, or a clone group that cannot be targeted safely.
    const auto &device = devices.front();
    const auto edid = InterfaceEdid(device.DeviceID);
    auto identity = MonitorIdentity(edid);
    if (identity.isEmpty())
        identity = QString::fromLatin1(QCryptographicHash::hash(
            QString::fromWCharArray(device.DeviceID).toUtf8(), QCryptographicHash::Sha256).toHex());
    auto label = MonitorNameFromEdid(edid);
    if (label.isEmpty())
        label = QString::fromWCharArray(device.DeviceString).left(100);
    if (label.isEmpty())
        label = "Monitor";
    const auto name = QString::fromWCharArray(info.szDevice);
    const int number = NativeWindowsDisplayNumber(name);
    if (number < 0)
        return TRUE;
    DesktopMonitor target{label + QString(" · Display %1 · Standard DDC/CI").arg(number),
                          -1, number, false, identity};
    target.transport = WindowsDdcTransport;
    target.nativeDisplay = name;
    target.hardware = MonitorEdidHardware(edid);
    target.hardware["adapter_kind"] = AdapterKind(name);
    if (target.hardware["adapter_kind"] == "intel")
        target.label.replace(" · Standard DDC/CI", " · Intel · Standard DDC/CI");
    target.inputProfile = target.hardware["input_profile"].toString();
    inventory.records.push_back({target, handle, QString::fromWCharArray(device.DeviceID)});
    return TRUE;
}
Inventory ReadInventory()
{
    Inventory result;
    result.complete = bool(EnumDisplayMonitors(nullptr, nullptr, ReadDisplay, reinterpret_cast<LPARAM>(&result)));
    if (!result.complete)
        result.records.clear();
    return result;
}
struct PhysicalMonitor
{
    PHYSICAL_MONITOR value{};
    bool acquired = false;
    DWORD count = 0;
    DWORD error = 0;
    ~PhysicalMonitor()
    {
        if (acquired)
            DestroyPhysicalMonitors(1, &value);
    }
    bool acquire(HMONITOR handle)
    {
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(handle, &count))
        {
            error = GetLastError();
            return false;
        }
        if (count != 1)
            return false;
        acquired = bool(GetPhysicalMonitorsFromHMONITOR(handle, 1, &value));
        if (!acquired)
            error = GetLastError();
        return acquired;
    }
};
const NativeRecord *Selected(const Inventory &inventory, const QString &display, const QString &identity)
{
    const NativeRecord *selected = nullptr;
    for (const auto &record : inventory.records)
        if ((display.isEmpty() || record.target.nativeDisplay == display) && record.target.identity == identity)
        {
            if (selected)
                return nullptr;
            selected = &record;
        }
    return selected;
}
} // namespace

static NvidiaDdc::Target ResolveNvidiaOutput(const NvidiaDdc &driver, const Inventory &inventory,
                                             const NativeRecord &record)
{
    if (record.target.hardware["adapter_kind"] != "nvidia" ||
        !record.target.hardware["edid_valid"].toBool())
        return {};
    const auto target = driver.resolve(record.target.nativeDisplay.toLatin1().constData());
    if (!target)
        return {};
    for (const auto &other : inventory.records)
        if (&other != &record && driver.resolve(other.target.nativeDisplay.toLatin1().constData()) == target)
            return {};
    return target;
}

QJsonObject ProbeNativeWindowsDiscovery()
{
    const auto inventory = ReadInventory();
    const bool hasNvidia = std::any_of(inventory.records.cbegin(), inventory.records.cend(),
        [](const auto &record) { return record.target.hardware["adapter_kind"] == "nvidia"; });
    const auto nvidia = hasNvidia ? std::make_unique<NvidiaDdc>() : nullptr;
    const bool hasIntel = std::any_of(inventory.records.cbegin(), inventory.records.cend(),
        [](const auto &record) { return record.target.hardware["adapter_kind"] == "intel"; });
    const auto intel = hasIntel ? std::make_unique<lg::IntelIgcl>() : nullptr;
    QJsonArray monitors;
    for (const auto &record : inventory.records)
    {
        auto target = record.target;
        if (nvidia && ResolveNvidiaOutput(*nvidia, inventory, record))
        {
            target.hardware["nvidia_ddc"] = true;
            target.label.replace(" · Standard DDC/CI", " · NVIDIA");
        }
        if (intel && target.hardware["adapter_kind"] == "intel" && target.hardware["edid_valid"].toBool() &&
            intel->hasOutput(target.nativeDisplay.toStdWString(), record.monitorInterface.toStdWString()))
        {
            target.hardware["intel_igcl"] = true;
            target.label.replace(" · Intel · Standard DDC/CI", " · Intel IGCL");
        }
        monitors.append(QJsonObject{{"label", target.label}, {"identity", target.identity},
                                    {"windows_display", target.nativeDisplay}, {"hardware", target.hardware}});
    }
    return {{"monitors", monitors}};
}
QJsonObject NativeWindowsHardware(const QString &display)
{
    const auto devices = ActiveDevices(reinterpret_cast<const wchar_t *>(display.utf16()));
    auto hardware = devices.size() == 1 ? MonitorEdidHardware(InterfaceEdid(devices[0].DeviceID))
                                        : QJsonObject{{"edid_valid", false}};
    hardware["adapter_kind"] = AdapterKind(display);
    return SafeMonitorHardware(hardware);
}
QJsonObject ProbeNativeWindowsCapabilities(const QString &display, const QString &identity)
{
    const auto inventory = ReadInventory();
    const auto *record = Selected(inventory, display, identity);
    if (!record)
        return {{"read", false}, {"status", "ambiguous or unavailable native mapping"}};
    const auto hardware = record->target.hardware;
    QJsonObject result{{"read", false}, {"hardware", hardware}};
    PhysicalMonitor physical;
    if (physical.acquire(record->handle))
    {
        DWORD length = 0;
        if (GetCapabilitiesStringLength(physical.value.hPhysicalMonitor, &length) && length > 0 && length <= 65536)
        {
            QByteArray text(int(length), '\0');
            if (CapabilitiesRequestAndCapabilitiesReply(physical.value.hPhysicalMonitor, text.data(), length))
            {
                const int end = text.indexOf('\0');
                if (end >= 0)
                {
                    result = ParseDiagnosticCapabilities(text.left(end));
                    result["read"] = true;
                    result["hardware"] = hardware;
                }
            }
        }
    }
    result["manufacturer"] = hardware["manufacturer"];
    if (!hardware["input_profile"].toString().isEmpty())
        result["input_profile"] = hardware["input_profile"];
    return result;
}
// Re-enumerate on each sample and write: the Windows display number can change during a switch.
static QJsonObject AcquireAmdTestMonitor(const QString &identity, PhysicalMonitor &physical)
{
    if (!QRegularExpression("\\A[0-9a-f]{64}\\z").match(identity).hasMatch())
        return {{"status", "invalid_target"}};
    const auto inventory = ReadInventory();
    if (!inventory.complete)
        return {{"status", "physical_unavailable"}};
    const auto *record = Selected(inventory, {}, identity);
    if (!record)
    {
        for (const auto &candidate : inventory.records)
            if (candidate.target.identity == identity)
                return {{"status", "ambiguous"}};
        return {{"status", "not_found"}};
    }
    const auto &hardware = record->target.hardware;
    const auto manufacturer = hardware["manufacturer"].toString();
    const int product = hardware["product_code"].toInt(-1);
    if (hardware["adapter_kind"] != "amd" || !hardware["edid_valid"].toBool() ||
        (manufacturer != "GSM" && manufacturer != "LGD") || product < 0 || product > 65535)
        return {{"status", "invalid_target"}};
    QJsonObject result{{"windows_display_number", record->target.display}, {"manufacturer", manufacturer},
                       {"product_code", product}};
    if (physical.acquire(record->handle))
        result["status"] = "ok";
    else
    {
        result["status"] = physical.count > 1 ? "ambiguous" : "physical_unavailable";
        if (physical.error)
            result["windows_error"] = static_cast<qint64>(physical.error);
    }
    return result;
}

QJsonObject ProbeAmdInputSample(const QString &identity, bool brightness)
{
    PhysicalMonitor physical;
    auto result = AcquireAmdTestMonitor(identity, physical);
    if (!physical.acquired)
        return result;
    result["control"] = ReadWindowsVcp(physical.value.hPhysicalMonitor, brightness ? 0x10 : 0x60);
    return result;
}

QJsonObject ProbeAmdStandardSwitch(const QString &identity, unsigned int value)
{
    if (value != 0x0f && value != 0x11 && value != 0x12)
        return {};
    PhysicalMonitor physical;
    const auto target = AcquireAmdTestMonitor(identity, physical);
    if (!physical.acquired)
        return {{"status", "target_unavailable"}, {"stage", "windows_selection"}, {"target", target}};
    const bool sent = SetVCPFeature(physical.value.hPhysicalMonitor, 0x60, value);
    const int error = sent ? 0 : int(GetLastError());
    return {{"status", sent ? "accepted" : "failed"}, {"native_code", sent || error ? error : -1},
            {"target", target}};
}

QJsonObject ProbeNativeWindowsSwitch(const QString &display, const QString &identity, const QString &code,
                                     const QString &source, NativeSwitchScope scope)
{
    DesktopConfig config;
    config.transport = WindowsDdcTransport;
    config.method = source.isEmpty() ? "standard" : "lg";
    config.source = source;
    config.nativeDisplay = display;
    config.targetIdentity = identity;
    const auto inventory = ReadInventory();
    Discovery live;
    for (const auto &record : inventory.records)
        live.monitors.push_back(record.target);
    const auto result = DispatchNativeWindowsInput(config, code, live,
        [&](const DesktopMonitor &target, unsigned int value) -> lg::SwitchResult {
            const auto *record = Selected(inventory, target.nativeDisplay, target.identity);
            PhysicalMonitor physical;
            if (!record || !physical.acquire(record->handle))
                return {lg::SwitchStatus::TransportFailure, 50, "Windows physical monitor is unavailable or ambiguous."};
            if (!SetVCPFeature(physical.value.hPhysicalMonitor, 0x60, value))
                return {lg::SwitchStatus::TransportFailure, int(GetLastError()), "Windows DDC/CI input command failed."};
            return {lg::SwitchStatus::CommandSent, 0, "Windows DDC/CI command sent; physical switch unverified."};
        },
        [&](const DesktopMonitor &target, const lg::InputCommand &command) -> lg::SwitchResult {
            const auto *record = Selected(inventory, target.nativeDisplay, target.identity);
            const NvidiaDdc nvidia;
            const auto output = record ? ResolveNvidiaOutput(nvidia, inventory, *record) : NvidiaDdc::Target{};
            if (!output)
                return {lg::SwitchStatus::TransportFailure, 50, "NVIDIA display output is unavailable or ambiguous."};
            return nvidia.send(output, command);
        },
        [&](const DesktopMonitor &target, const lg::InputCommand &command) -> lg::SwitchResult {
            const auto *record = Selected(inventory, target.nativeDisplay, target.identity);
            if (!record || !record->target.hardware["edid_valid"].toBool())
                return {lg::SwitchStatus::TransportFailure, ERROR_DEVICE_NOT_CONNECTED,
                        "Intel IGCL requires a uniquely identified active monitor."};
            const lg::IntelIgcl intel;
            return intel.send(target.nativeDisplay.toStdWString(), record->monitorInterface.toStdWString(), command);
        }, scope);
    return {{"sent", result.sent()}, {"native_code", result.nativeCode}, {"detail", QString::fromStdString(result.detail)}};
}

int RunIntelLgSwitch(int argc, char **argv)
{
    if (argc != 5 && argc != 6)
        return 2;
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    const auto probe = RunDesktopProcess(QCoreApplication::applicationFilePath(),
        {"--windows-switch", arguments[2], arguments[3], arguments[4],
         arguments.value(5, QStringLiteral("0x50")), "--intel-only"}, 10000);
    if (probe.status != "finished" || probe.exitCode != 0)
    {
        std::cerr << "Intel switch " << probe.status.toStdString() << "; physical switch unverified.\n";
        return 1;
    }
    std::cout << probe.output.constData() << '\n';
    return QJsonDocument::fromJson(probe.output).object()["sent"].toBool() ? 0 : 1;
}

QJsonObject ProbeNativeWindowsBrightness(const QString &display, const QString &identity, int percent)
{
    const auto unavailable = [](const QString &text) {
        return QJsonObject{{"percent", -1}, {"status", text}};
    };
    if (percent < -1 || percent > 100 || identity.isEmpty())
        return unavailable("Invalid brightness target.");
    const auto inventory = ReadInventory();
    const auto *record = Selected(inventory, display, identity);
    PhysicalMonitor physical;
    if (!record || !physical.acquire(record->handle))
        return unavailable("Windows monitor is unavailable or ambiguous.");
    DWORD current = 0, maximum = 0;
    const auto read = [&] {
        return GetVCPFeatureAndVCPFeatureReply(physical.value.hPhysicalMonitor, 0x10, nullptr,
                                              &current, &maximum) &&
               maximum > 0 && maximum <= 65535 && current <= maximum;
    };
    if (!read())
        return unavailable("This monitor did not report brightness.");
    QString status;
    if (percent >= 0)
    {
        const DWORD requested = (maximum * percent + 50) / 100;
        if (requested != current)
        {
            const bool sent = SetVCPFeature(physical.value.hPhysicalMonitor, 0x10, requested);
            if (!read())
                return unavailable("Could not confirm brightness after the request.");
            if (!sent || current != requested)
                status = "The monitor did not confirm the requested brightness.";
        }
    }
    return {{"percent", int((current * 100 + maximum / 2) / maximum)}, {"status", status}};
}
#endif
