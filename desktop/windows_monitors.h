#pragma once
#include "platform.h"
#include <functional>
#include <optional>

inline constexpr auto WindowsDdcTransport = "windows-ddc";
inline bool UsesIntelIgcl(const QJsonObject &hardware)
{
    return hardware["adapter_kind"] == "intel" && hardware["intel_igcl"].toBool();
}
inline bool SupportsLgAlternate(const QString &transport, const QJsonObject &hardware)
{
    return transport.isEmpty() || (transport == WindowsDdcTransport &&
        ((hardware["adapter_kind"] == "nvidia" && hardware["nvidia_ddc"].toBool()) || UsesIntelIgcl(hardware)));
}
inline bool SupportsLgAlternate(const DesktopMonitor &target)
{
    return SupportsLgAlternate(target.transport, target.hardware);
}
QString NativeWindowsAdapterKind(const QString &deviceId, const QString &description);
int NativeWindowsDisplayNumber(const QString &name);
Discovery ParseNativeWindowsDiscovery(const QByteArray &json);
Discovery MergeWindowsDiscovery(Discovery amd, const Discovery &native);
enum class NativeSwitchScope { Any, IntelAlternate };
using NativeMonitorWriter = std::function<lg::SwitchResult(const DesktopMonitor &, unsigned int)>;
using AlternateMonitorWriter = std::function<lg::SwitchResult(const DesktopMonitor &, const lg::InputCommand &)>;
lg::SwitchResult DispatchNativeWindowsInput(const DesktopConfig &config, const QString &code,
                                          const Discovery &live, const NativeMonitorWriter &write,
                                          const AlternateMonitorWriter &writeNvidia = {},
                                          const AlternateMonitorWriter &writeIntel = {},
                                          NativeSwitchScope scope = NativeSwitchScope::Any);
#ifdef Q_OS_WIN
Discovery DiscoverAmdMonitors();
QJsonObject ProbeAmdInputSample(const QString &identity, bool brightness);
QJsonObject ProbeAmdStandardSwitch(const QString &identity, unsigned int value);
// Internal child-process operations: no AMD initialization or fallback writes.
QJsonObject ProbeNativeWindowsDiscovery();
QJsonObject ProbeNativeWindowsCapabilities(const QString &display, const QString &identity);
QJsonObject ProbeNativeWindowsSwitch(const QString &display, const QString &identity, const QString &code,
                                     const QString &source = {},
                                     NativeSwitchScope scope = NativeSwitchScope::Any);
int RunIntelLgSwitch(int argc, char **argv);
QJsonObject ProbeNativeWindowsBrightness(const QString &display, const QString &identity, int percent);
QJsonObject NativeWindowsHardware(const QString &display);
#endif
