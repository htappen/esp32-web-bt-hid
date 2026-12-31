#include "ota_validate.h"

namespace hidcore {

namespace {

constexpr uint8_t kEspImageMagic = 0xE9;
constexpr uint16_t kEsp32S3ChipId = 0x0009;
constexpr uint32_t kEspAppDescMagicWord = 0xABCD5432u;
constexpr size_t kMinHeaderBytes = 36;

uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

OtaHeaderResult validateOtaHeader(const uint8_t* firstChunk,
                                  size_t chunkLen,
                                  size_t totalSize,
                                  size_t maxSlotSize) {
    if (totalSize == 0) {
        return OtaHeaderResult::TooSmall;
    }
    if (totalSize > maxSlotSize) {
        return OtaHeaderResult::TooLarge;
    }
    if (firstChunk == nullptr || chunkLen < kMinHeaderBytes || totalSize < kMinHeaderBytes) {
        return OtaHeaderResult::TooSmall;
    }
    if (firstChunk[0] != kEspImageMagic) {
        return OtaHeaderResult::BadImageMagic;
    }
    if (readLe16(firstChunk + 12) != kEsp32S3ChipId) {
        return OtaHeaderResult::BadChipId;
    }
    if (readLe32(firstChunk + 0x20) != kEspAppDescMagicWord) {
        return OtaHeaderResult::BadAppDescMagic;
    }
    return OtaHeaderResult::Ok;
}

}  // namespace hidcore
