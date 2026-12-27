#pragma once
#include <QJsonObject>
#include <windows.h>
#include <lowlevelmonitorconfigurationapi.h>

// Keep the full DWORD. Some monitors return values outside the standard input table.
inline QJsonObject ReadWindowsVcp(HANDLE monitor, BYTE feature)
{
    DWORD current = 0;
    if (GetVCPFeatureAndVCPFeatureReply(monitor, feature, nullptr, &current, nullptr))
        return {{"read", true}, {"value", static_cast<qint64>(current)}};
    const DWORD error = GetLastError();
    return {{"read", false}, {"windows_error", static_cast<qint64>(error)}};
}
