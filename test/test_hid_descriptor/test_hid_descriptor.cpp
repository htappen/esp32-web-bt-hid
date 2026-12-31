#include <unity.h>

#include <cstdint>
#include <map>
#include <vector>

#include "hid_descriptor.h"

void setUp(void) {}
void tearDown(void) {}

namespace {

struct InputField {
    uint8_t reportId;
    uint32_t reportSize;
    uint32_t reportCount;
    int32_t logicalMin;
    int32_t logicalMax;
    uint32_t usagePage;
    uint32_t flags;
};

struct ParsedDescriptor {
    bool valid{true};
    int collectionDepth{0};
    int minDepth{0};
    struct TopCollection {
        uint32_t usagePage;
        uint32_t usage;
        uint8_t type;
    };
    std::vector<TopCollection> topCollections;
    std::map<uint8_t, uint32_t> inputBits;
    std::map<uint8_t, uint32_t> outputBits;
    std::map<uint8_t, uint32_t> featureBits;
    std::vector<InputField> inputFields;
    std::vector<InputField> outputFields;
};

uint32_t readUnsigned(const uint8_t* p, uint8_t size) {
    uint32_t val = 0;
    for (uint8_t i = 0; i < size; ++i) {
        val |= static_cast<uint32_t>(p[i]) << (8u * i);
    }
    return val;
}

int32_t readSigned(const uint8_t* p, uint8_t size) {
    if (size == 0) {
        return 0;
    }
    uint32_t u = readUnsigned(p, size);
    if (size == 1 && (u & 0x80u)) {
        return static_cast<int32_t>(u | 0xFFFFFF00u);
    }
    if (size == 2 && (u & 0x8000u)) {
        return static_cast<int32_t>(u | 0xFFFF0000u);
    }
    return static_cast<int32_t>(u);
}

ParsedDescriptor parseHidDescriptor(const uint8_t* data, size_t len) {
    ParsedDescriptor res;
    if (data == nullptr || len == 0) {
        res.valid = false;
        return res;
    }

    uint32_t usagePage = 0;
    int32_t logicalMin = 0;
    int32_t logicalMax = 0;
    uint32_t reportSize = 0;
    uint32_t reportCount = 0;
    uint8_t reportId = 0;

    uint32_t localUsage = 0;
    bool hasLocalUsage = false;

    size_t idx = 0;
    while (idx < len) {
        const uint8_t prefix = data[idx++];
        if (prefix == 0xFE) {
            // Long items are unexpected in this descriptor.
            res.valid = false;
            return res;
        }

        const uint8_t sizeCode = prefix & 0x03u;
        const uint8_t bSize = (sizeCode == 3u) ? 4u : sizeCode;
        const uint8_t bType = (prefix >> 2) & 0x03u;
        const uint8_t bTag = (prefix >> 4) & 0x0Fu;

        if (idx + bSize > len) {
            res.valid = false;
            return res;
        }

        const uint8_t* payload = &data[idx];
        idx += bSize;

        if (bType == 1) {
            // Global item
            switch (bTag) {
                case 0x0:  // Usage Page
                    usagePage = readUnsigned(payload, bSize);
                    break;
                case 0x1:  // Logical Minimum
                    logicalMin = readSigned(payload, bSize);
                    break;
                case 0x2:  // Logical Maximum
                    logicalMax = readSigned(payload, bSize);
                    break;
                case 0x7:  // Report Size
                    reportSize = readUnsigned(payload, bSize);
                    break;
                case 0x8:  // Report ID
                    reportId = static_cast<uint8_t>(readUnsigned(payload, bSize));
                    break;
                case 0x9:  // Report Count
                    reportCount = readUnsigned(payload, bSize);
                    break;
                default:
                    break;
            }
        } else if (bType == 2) {
            // Local item
            if (bTag == 0x0) {  // Usage
                if (!hasLocalUsage) {
                    localUsage = readUnsigned(payload, bSize);
                    hasLocalUsage = true;
                }
            }
        } else if (bType == 0) {
            // Main item
            const uint32_t val = readUnsigned(payload, bSize);
            switch (bTag) {
                case 0x8:  // Input
                    res.inputBits[reportId] += reportSize * reportCount;
                    res.inputFields.push_back(
                        {reportId, reportSize, reportCount, logicalMin, logicalMax, usagePage, val});
                    break;
                case 0x9:  // Output
                    res.outputBits[reportId] += reportSize * reportCount;
                    res.outputFields.push_back(
                        {reportId, reportSize, reportCount, logicalMin, logicalMax, usagePage, val});
                    break;
                case 0xB:  // Feature
                    res.featureBits[reportId] += reportSize * reportCount;
                    break;
                case 0xA:  // Collection
                    if (res.collectionDepth == 0) {
                        res.topCollections.push_back(
                            {usagePage, localUsage, static_cast<uint8_t>(val)});
                    }
                    ++res.collectionDepth;
                    break;
                case 0xC:  // End Collection
                    --res.collectionDepth;
                    if (res.collectionDepth < res.minDepth) {
                        res.minDepth = res.collectionDepth;
                    }
                    break;
                default:
                    break;
            }
            // Local items are cleared after every Main item.
            localUsage = 0;
            hasLocalUsage = false;
        }
    }

    return res;
}

}  // namespace

void test_descriptor_constants_and_collections(void) {
    TEST_ASSERT_EQUAL_UINT8(1, hidcore::kReportIdKeyboard);
    TEST_ASSERT_EQUAL_UINT8(2, hidcore::kReportIdMouse);
    TEST_ASSERT_NOT_NULL(hidcore::kCompositeHidReportMap);
    TEST_ASSERT_GREATER_THAN_UINT32(0, static_cast<uint32_t>(hidcore::kCompositeHidReportMapLen));

    const ParsedDescriptor parsed =
        parseHidDescriptor(hidcore::kCompositeHidReportMap, hidcore::kCompositeHidReportMapLen);
    TEST_ASSERT_TRUE(parsed.valid);
    TEST_ASSERT_EQUAL_INT(0, parsed.minDepth);
    TEST_ASSERT_EQUAL_INT(0, parsed.collectionDepth);

    // Exactly two top-level Application (0x01) collections: Keyboard (0x06) and Mouse (0x02)
    TEST_ASSERT_EQUAL_UINT32(2, static_cast<uint32_t>(parsed.topCollections.size()));

    TEST_ASSERT_EQUAL_UINT8(0x01, parsed.topCollections[0].type);
    TEST_ASSERT_EQUAL_UINT32(0x01, parsed.topCollections[0].usagePage);
    TEST_ASSERT_EQUAL_UINT32(0x06, parsed.topCollections[0].usage);

    TEST_ASSERT_EQUAL_UINT8(0x01, parsed.topCollections[1].type);
    TEST_ASSERT_EQUAL_UINT32(0x01, parsed.topCollections[1].usagePage);
    TEST_ASSERT_EQUAL_UINT32(0x02, parsed.topCollections[1].usage);
}

void test_keyboard_report_bit_counts_and_layout(void) {
    const ParsedDescriptor parsed =
        parseHidDescriptor(hidcore::kCompositeHidReportMap, hidcore::kCompositeHidReportMapLen);
    TEST_ASSERT_TRUE(parsed.valid);

    // No un-ID'd reports in composite map
    TEST_ASSERT_TRUE(parsed.inputBits.find(0) == parsed.inputBits.end());
    TEST_ASSERT_TRUE(parsed.outputBits.find(0) == parsed.outputBits.end());

    // Report ID 0x01: 64 input bits (8 bytes), 8 output bits (1 byte), 0 feature bits
    TEST_ASSERT_EQUAL_UINT32(64, parsed.inputBits.at(hidcore::kReportIdKeyboard));
    TEST_ASSERT_EQUAL_UINT32(8, parsed.outputBits.at(hidcore::kReportIdKeyboard));
    TEST_ASSERT_TRUE(parsed.featureBits.find(hidcore::kReportIdKeyboard) ==
                     parsed.featureBits.end());

    // Verify 8-bit modifier + 8-bit reserved + 6x8-bit keycodes
    std::vector<InputField> kbdIn;
    for (const auto& f : parsed.inputFields) {
        if (f.reportId == hidcore::kReportIdKeyboard) {
            kbdIn.push_back(f);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(3, static_cast<uint32_t>(kbdIn.size()));
    TEST_ASSERT_EQUAL_UINT32(1, kbdIn[0].reportSize);
    TEST_ASSERT_EQUAL_UINT32(8, kbdIn[0].reportCount);
    TEST_ASSERT_EQUAL_UINT32(8, kbdIn[1].reportSize);
    TEST_ASSERT_EQUAL_UINT32(1, kbdIn[1].reportCount);
    TEST_ASSERT_EQUAL_UINT32(8, kbdIn[2].reportSize);
    TEST_ASSERT_EQUAL_UINT32(6, kbdIn[2].reportCount);

    // Verify 5 LED bits + 3 pad bits
    std::vector<InputField> kbdOut;
    for (const auto& f : parsed.outputFields) {
        if (f.reportId == hidcore::kReportIdKeyboard) {
            kbdOut.push_back(f);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(2, static_cast<uint32_t>(kbdOut.size()));
    TEST_ASSERT_EQUAL_UINT32(1, kbdOut[0].reportSize);
    TEST_ASSERT_EQUAL_UINT32(5, kbdOut[0].reportCount);
    TEST_ASSERT_EQUAL_UINT32(1, kbdOut[1].reportSize);
    TEST_ASSERT_EQUAL_UINT32(3, kbdOut[1].reportCount);
}

void test_mouse_report_bit_counts_and_layout(void) {
    const ParsedDescriptor parsed =
        parseHidDescriptor(hidcore::kCompositeHidReportMap, hidcore::kCompositeHidReportMapLen);
    TEST_ASSERT_TRUE(parsed.valid);

    // Report ID 0x02: 32 input bits (4 bytes), 0 output bits, 0 feature bits
    TEST_ASSERT_EQUAL_UINT32(32, parsed.inputBits.at(hidcore::kReportIdMouse));
    TEST_ASSERT_TRUE(parsed.outputBits.find(hidcore::kReportIdMouse) ==
                     parsed.outputBits.end());
    TEST_ASSERT_TRUE(parsed.featureBits.find(hidcore::kReportIdMouse) ==
                     parsed.featureBits.end());

    // Verify 3 button bits + 5 pad bits + 3x8-bit relative X/Y/Wheel signed -127..127
    std::vector<InputField> mouseIn;
    for (const auto& f : parsed.inputFields) {
        if (f.reportId == hidcore::kReportIdMouse) {
            mouseIn.push_back(f);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(3, static_cast<uint32_t>(mouseIn.size()));
    TEST_ASSERT_EQUAL_UINT32(1, mouseIn[0].reportSize);
    TEST_ASSERT_EQUAL_UINT32(3, mouseIn[0].reportCount);
    TEST_ASSERT_EQUAL_UINT32(0x00, mouseIn[0].flags & 0x04u);  // Absolute

    TEST_ASSERT_EQUAL_UINT32(1, mouseIn[1].reportSize);
    TEST_ASSERT_EQUAL_UINT32(5, mouseIn[1].reportCount);
    TEST_ASSERT_EQUAL_UINT32(0x01, mouseIn[1].flags & 0x01u);  // Constant padding

    TEST_ASSERT_EQUAL_UINT32(8, mouseIn[2].reportSize);
    TEST_ASSERT_EQUAL_UINT32(3, mouseIn[2].reportCount);
    TEST_ASSERT_EQUAL_INT32(-127, mouseIn[2].logicalMin);
    TEST_ASSERT_EQUAL_INT32(127, mouseIn[2].logicalMax);
    TEST_ASSERT_EQUAL_UINT32(0x04, mouseIn[2].flags & 0x04u);  // Relative
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_descriptor_constants_and_collections);
    RUN_TEST(test_keyboard_report_bit_counts_and_layout);
    RUN_TEST(test_mouse_report_bit_counts_and_layout);
    return UNITY_END();
}
