#pragma once

#include "../../core/ddc_packet.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace lg::igcl
{
// Windows x64 ABI from the public IGCL 1.1 specification. Keep only fields
// this app uses. The other bytes preserve the ABI of the version 0 requests.
// https://intel.github.io/drivers.gpu.control-library/Control/api.html
struct Init
{
    std::uint32_t size = sizeof(Init);
    std::uint8_t version = 0;
    std::uint32_t appVersion = 0x00010001;
    std::uint32_t flags = 0;
    std::uint32_t supportedVersion = 0;
    std::uint8_t applicationId[16]{};
};

struct AdapterId
{
    std::uint32_t low;
    std::int32_t high;

    bool operator==(const AdapterId &other) const { return low == other.low && high == other.high; }
};

struct alignas(8) AdapterProperties
{
    std::uint32_t size = sizeof(AdapterProperties);
    std::uint8_t version = 0;
    AdapterId *deviceId = nullptr;
    std::uint32_t deviceIdSize = sizeof(AdapterId);
    std::uint8_t unused[44]{};
    std::uint32_t vendorId = 0;
    std::uint8_t remaining[252]{};
};

struct alignas(8) DisplayProperties
{
    std::uint32_t size = sizeof(DisplayProperties);
    std::uint8_t version = 0;
    alignas(8) std::uint32_t targetId = 0;
    std::uint8_t unused[12]{};
    std::uint32_t connector = 0;
    std::uint8_t unusedFeatures[20]{};
    std::uint32_t configuration = 0;
    std::uint8_t remaining[148]{};
};

struct alignas(8) I2cWrite
{
    std::uint32_t size = sizeof(I2cWrite);
    std::uint8_t version = 0;
    std::uint32_t dataSize = 0;
    std::uint32_t address = 0;
    std::uint32_t operation = 2; // Write
    std::uint32_t offset = 0;
    std::uint32_t flags = 0;
    alignas(8) std::uint64_t branchAddress = 0;
    std::uint8_t data[128]{};
};

static_assert(sizeof(Init) == 36 && offsetof(Init, applicationId) == 20);
static_assert(sizeof(AdapterId) == 8);
static_assert(sizeof(void *) != 8 || (sizeof(AdapterProperties) == 320 &&
              offsetof(AdapterProperties, deviceId) == 8 && offsetof(AdapterProperties, vendorId) == 64));
static_assert(sizeof(DisplayProperties) == 200 && offsetof(DisplayProperties, targetId) == 8 &&
              offsetof(DisplayProperties, connector) == 24 && offsetof(DisplayProperties, configuration) == 48);
static_assert(sizeof(I2cWrite) == 168 && offsetof(I2cWrite, dataSize) == 8 &&
              offsetof(I2cWrite, offset) == 20 && offsetof(I2cWrite, data) == 40);

inline std::optional<I2cWrite> EncodeAlternateWrite(const InputCommand &command)
{
    if (command.featureCode != 0xf4)
        return std::nullopt;
    const auto packet = EncodeDdcWrite(command);
    if (!packet)
        return std::nullopt;
    I2cWrite request;
    request.address = (*packet)[0];
    request.offset = (*packet)[1];
    request.dataSize = static_cast<std::uint32_t>(packet->size() - 2);
    std::copy(packet->begin() + 2, packet->end(), request.data);
    return request;
}

struct OutputId
{
    AdapterId adapter;
    std::uint32_t target;

    bool operator==(const OutputId &other) const { return adapter == other.adapter && target == other.target; }
};
} // namespace lg::igcl
