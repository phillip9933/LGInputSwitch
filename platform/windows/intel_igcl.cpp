#include "intel_igcl.h"
#include "intel_igcl_abi.h"
#include <windows.h>
#include <string>
#include <vector>

namespace lg
{
namespace
{
constexpr std::uint32_t IntelVendorId = 0x8086;
constexpr std::uint32_t IgclAccessDenied = 0x40000006;
constexpr std::uint32_t DisplayActiveAndAttached = 3;
constexpr std::uint32_t IgclDisplayPort = 1, IgclHdmi = 2;

bool SameDeviceName(std::wstring_view expected, std::wstring_view actual)
{
    return !expected.empty() && !actual.empty() &&
        CompareStringOrdinal(expected.data(), static_cast<int>(expected.size()), actual.data(),
                             static_cast<int>(actual.size()), TRUE) == CSTR_EQUAL;
}

std::optional<igcl::OutputId> ActiveTarget(std::wstring_view display, std::wstring_view monitorInterface)
{
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS ||
        pathCount == 0 || pathCount > 128 || modeCount == 0 || modeCount > 256)
        return std::nullopt;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(),
                           nullptr) != ERROR_SUCCESS || pathCount > paths.size())
        return std::nullopt;
    paths.resize(pathCount);

    std::optional<igcl::OutputId> match;
    for (const auto &path : paths)
    {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source),
                         path.sourceInfo.adapterId, path.sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS)
            return std::nullopt;
        if (!SameDeviceName(display, source.viewGdiDeviceName))
            continue;
        const auto &target = path.targetInfo;
        if (match || !target.targetAvailable ||
            (target.outputTechnology != DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL &&
             target.outputTechnology != DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI))
            return std::nullopt;
        DISPLAYCONFIG_TARGET_DEVICE_NAME device{};
        device.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(device), target.adapterId, target.id};
        if (DisplayConfigGetDeviceInfo(&device.header) != ERROR_SUCCESS ||
            !SameDeviceName(monitorInterface, device.monitorDevicePath))
            return std::nullopt;
        match = igcl::OutputId{{target.adapterId.LowPart, target.adapterId.HighPart}, target.id};
    }
    return match;
}

template<typename Parent, typename Child, typename Enumerate>
std::vector<Child *> ReadHandles(Parent *parent, Enumerate enumerate)
{
    std::uint32_t count = 0;
    if (enumerate(parent, &count, nullptr) != 0 || count == 0 || count > 128)
        return {};
    std::vector<Child *> handles(count);
    if (enumerate(parent, &count, handles.data()) != 0 || count > handles.size())
        return {};
    handles.resize(count);
    return handles;
}

struct Api;
struct Adapter;
struct Output;
using Initialize = std::uint32_t(__cdecl *)(igcl::Init *, Api **);
using Close = std::uint32_t(__cdecl *)(Api *);
using EnumerateAdapters = std::uint32_t(__cdecl *)(Api *, std::uint32_t *, Adapter **);
using GetAdapter = std::uint32_t(__cdecl *)(Adapter *, igcl::AdapterProperties *);
using EnumerateDisplays = std::uint32_t(__cdecl *)(Adapter *, std::uint32_t *, Output **);
using GetDisplay = std::uint32_t(__cdecl *)(Output *, igcl::DisplayProperties *);
using Write = std::uint32_t(__cdecl *)(Output *, igcl::I2cWrite *);
} // namespace

struct IntelIgcl::Driver
{
    HMODULE library = nullptr;
    Api *api = nullptr;
    Close close = nullptr;
    EnumerateAdapters adapters = nullptr;
    GetAdapter adapterProperties = nullptr;
    EnumerateDisplays displays = nullptr;
    GetDisplay displayProperties = nullptr;
    Write write = nullptr;
    int failure = ERROR_MOD_NOT_FOUND;

    Driver()
    {
        if (sizeof(void *) != 8)
        {
            failure = ERROR_NOT_SUPPORTED;
            return;
        }
        wchar_t directory[MAX_PATH]{};
        const auto length = GetSystemDirectoryW(directory, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return;
        const auto path = std::wstring(directory, length) + L"\\ControlLib.dll";
        library = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library)
        {
            failure = static_cast<int>(GetLastError());
            return;
        }
        const auto init = reinterpret_cast<Initialize>(GetProcAddress(library, "ctlInit"));
        close = reinterpret_cast<Close>(GetProcAddress(library, "ctlClose"));
        adapters = reinterpret_cast<EnumerateAdapters>(GetProcAddress(library, "ctlEnumerateDevices"));
        adapterProperties = reinterpret_cast<GetAdapter>(GetProcAddress(library, "ctlGetDeviceProperties"));
        displays = reinterpret_cast<EnumerateDisplays>(GetProcAddress(library, "ctlEnumerateDisplayOutputs"));
        displayProperties = reinterpret_cast<GetDisplay>(GetProcAddress(library, "ctlGetDisplayProperties"));
        write = reinterpret_cast<Write>(GetProcAddress(library, "ctlI2CAccess"));
        if (!init || !close || !adapters || !adapterProperties || !displays || !displayProperties || !write)
        {
            failure = ERROR_PROC_NOT_FOUND;
            return;
        }
        igcl::Init args;
        Api *initialized = nullptr;
        failure = static_cast<int>(init(&args, &initialized));
        if (failure == 0 && initialized)
            api = initialized;
        else if (failure == 0)
            failure = ERROR_INVALID_HANDLE;
    }

    ~Driver()
    {
        if (api)
            close(api);
        if (library)
            FreeLibrary(library);
    }

    Output *resolve(const igcl::OutputId &expected) const
    {
        Adapter *matched = nullptr;
        for (auto *adapter : ReadHandles<Api, Adapter>(api, adapters))
        {
            if (!adapter)
                continue;
            igcl::AdapterId id{};
            igcl::AdapterProperties props;
            props.deviceId = &id;
            if (adapterProperties(adapter, &props) != 0 || props.deviceId != &id ||
                props.deviceIdSize != sizeof(id) || props.vendorId != IntelVendorId || !(id == expected.adapter))
                continue;
            if (matched)
                return nullptr;
            matched = adapter;
        }
        if (!matched)
            return nullptr;
        Output *result = nullptr;
        for (auto *output : ReadHandles<Adapter, Output>(matched, displays))
        {
            if (!output)
                continue;
            igcl::DisplayProperties props;
            // An unreadable output on the selected adapter prevents a unique match.
            if (displayProperties(output, &props) != 0)
                return nullptr;
            if (props.targetId != expected.target ||
                (props.configuration & DisplayActiveAndAttached) != DisplayActiveAndAttached ||
                (props.connector != IgclDisplayPort && props.connector != IgclHdmi))
                continue;
            if (result)
                return nullptr;
            result = output;
        }
        return result;
    }
};

IntelIgcl::IntelIgcl() : driver_(std::make_unique<Driver>()) {}
IntelIgcl::~IntelIgcl() = default;

bool IntelIgcl::hasOutput(std::wstring_view display, std::wstring_view monitorInterface) const
{
    if (!driver_->api)
        return false;
    const auto target = ActiveTarget(display, monitorInterface);
    return target && driver_->resolve(*target);
}

SwitchResult IntelIgcl::send(std::wstring_view display, std::wstring_view monitorInterface,
                             const InputCommand &command) const
{
    auto request = igcl::EncodeAlternateWrite(command);
    if (!request)
        return {SwitchStatus::InvalidArgument, ERROR_INVALID_PARAMETER, "Invalid Intel LG alternate command."};
    if (!driver_->api)
    {
        if (static_cast<std::uint32_t>(driver_->failure) == IgclAccessDenied)
            return {SwitchStatus::TransportFailure, driver_->failure, "Intel IGCL denied access to its driver."};
        return {SwitchStatus::TransportFailure, driver_->failure,
                "Intel IGCL is unavailable. Check the installed Intel graphics driver."};
    }
    const auto target = ActiveTarget(display, monitorInterface);
    const auto output = target ? driver_->resolve(*target) : nullptr;
    // Reject a display that changed between enumeration and the write.
    const auto current = ActiveTarget(display, monitorInterface);
    if (!output || !current || !(*current == *target))
        return {SwitchStatus::TransportFailure, ERROR_DEVICE_NOT_CONNECTED,
                "Intel IGCL could not uniquely match the active monitor. Refresh the monitor connection."};
    const auto status = driver_->write(output, &*request);
    if (status == IgclAccessDenied)
        return {SwitchStatus::TransportFailure, static_cast<int>(status),
                "Intel IGCL requires administrator rights for LG alternate writes. "
                "Use the one-shot Intel validation command from an administrator PowerShell."};
    if (status != 0)
        return {SwitchStatus::TransportFailure, static_cast<int>(status),
                "Intel IGCL rejected the LG alternate command."};
    return {SwitchStatus::CommandSent, 0, "Intel IGCL command sent; physical switch unverified."};
}
} // namespace lg
