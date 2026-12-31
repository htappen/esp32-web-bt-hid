#pragma once

#include <cstddef>
#include <cstdint>

namespace hidcore {

enum class OtaHeaderResult : uint8_t {
    Ok = 0,
    TooSmall,
    TooLarge,
    BadImageMagic,
    BadChipId,
    BadAppDescMagic
};

/// Validates the first chunk of an ESP32-S3 OTA application image.
/// Callers must buffer at least 36 bytes from chunk 0 before calling this
/// function (e.g., if the HTTP body handler delivers smaller initial fragments).
OtaHeaderResult validateOtaHeader(const uint8_t* firstChunk,
                                  size_t chunkLen,
                                  size_t totalSize,
                                  size_t maxSlotSize = 0x1F0000);

}  // namespace hidcore
