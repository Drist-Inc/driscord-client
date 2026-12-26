#include "test_jpeg.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <vector>

namespace test_util {
    namespace {
        // Standard JPEG Annex K luminance DC Huffman table (categories 0..11).
        constexpr std::array<uint8_t, 16> kDcBits = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
        constexpr std::array<uint8_t, 12> kDcVals = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
        constexpr std::array<uint16_t, 12> kDcCode =
            {0x00, 0x02, 0x03, 0x04, 0x05, 0x06, 0x0E, 0x1E, 0x3E, 0x7E, 0xFE, 0x1FE};
        constexpr std::array<uint8_t, 12> kDcLen = {2, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9};

        // Minimal AC Huffman table containing only EOB (0x00) as a single 1-bit code 0.
        constexpr std::array<uint8_t, 16> kAcBits = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        constexpr std::array<uint8_t, 1> kAcVals = {0x00};

        class BitWriter {
        public:
            explicit BitWriter(std::string& out)
                : out_(out) {}

            void write_bits(uint32_t value, int count) {
                for (int i = count - 1; i >= 0; --i) {
                    buffer_ = (buffer_ << 1) | ((value >> i) & 1u);
                    ++bits_;
                    if (bits_ == 8) {
                        flush_byte(static_cast<uint8_t>(buffer_ & 0xFFu));
                        buffer_ = 0;
                        bits_ = 0;
                    }
                }
            }

            void align() {
                if (bits_ > 0) {
                    const int pad = 8 - bits_;
                    write_bits((1u << pad) - 1u, pad);
                }
            }

        private:
            void flush_byte(uint8_t byte) {
                out_.push_back(static_cast<char>(byte));
                if (byte == 0xFFu) {
                    out_.push_back(static_cast<char>(0x00u));
                }
            }

            std::string& out_;
            uint32_t buffer_ = 0;
            int bits_ = 0;
        };

        void write_u16(std::string& out, uint16_t v) {
            out.push_back(static_cast<char>((v >> 8) & 0xFFu));
            out.push_back(static_cast<char>(v & 0xFFu));
        }

        void write_bytes(std::string& out, std::initializer_list<uint8_t> bytes) {
            for (uint8_t b : bytes) {
                out.push_back(static_cast<char>(b));
            }
        }

        int bit_category(int value) {
            int abs_v = value < 0 ? -value : value;
            int cat = 0;
            while (abs_v > 0) {
                abs_v >>= 1;
                ++cat;
            }
            return cat;
        }
    } // namespace

    std::string encode_test_jpeg(const driscord::media::BgraVideoFrameView& frame) {
        if (!frame.data || frame.width <= 0 || frame.height <= 0 || frame.width > 0xFFFF || frame.height > 0xFFFF ||
            frame.width > std::numeric_limits<int>::max() / 4 || frame.stride < frame.width * 4) {
            return {};
        }

        std::string out;
        out.reserve(4096);

        // SOI
        write_bytes(out, {0xFF, 0xD8});

        // APP0 JFIF 1.01
        write_bytes(
            out,
            {0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00});

        // DQT (table 0, 8-bit, all quant steps = 16)
        write_bytes(out, {0xFF, 0xDB, 0x00, 0x43, 0x00});
        for (int i = 0; i < 64; ++i) {
            out.push_back(static_cast<char>(16));
        }

        // SOF0 (baseline DCT, 8-bit, height, width, 1 component Y 1x1 quant table 0)
        write_bytes(out, {0xFF, 0xC0, 0x00, 0x0B, 0x08});
        write_u16(out, static_cast<uint16_t>(frame.height));
        write_u16(out, static_cast<uint16_t>(frame.width));
        write_bytes(out, {0x01, 0x01, 0x11, 0x00});

        // DHT (DC table 0)
        write_bytes(out, {0xFF, 0xC4});
        write_u16(out, static_cast<uint16_t>(2 + 1 + kDcBits.size() + kDcVals.size()));
        out.push_back(static_cast<char>(0x00));
        for (uint8_t b : kDcBits) {
            out.push_back(static_cast<char>(b));
        }
        for (uint8_t v : kDcVals) {
            out.push_back(static_cast<char>(v));
        }

        // DHT (AC table 0)
        write_bytes(out, {0xFF, 0xC4});
        write_u16(out, static_cast<uint16_t>(2 + 1 + kAcBits.size() + kAcVals.size()));
        out.push_back(static_cast<char>(0x10));
        for (uint8_t b : kAcBits) {
            out.push_back(static_cast<char>(b));
        }
        for (uint8_t v : kAcVals) {
            out.push_back(static_cast<char>(v));
        }

        // SOS (1 component Y, DC=0, AC=0)
        write_bytes(out, {0xFF, 0xDA, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3F, 0x00});

        BitWriter bits(out);
        int prev_dc = 0;
        const int blocks_x = (frame.width + 7) / 8;
        const int blocks_y = (frame.height + 7) / 8;

        for (int by = 0; by < blocks_y; ++by) {
            for (int bx = 0; bx < blocks_x; ++bx) {
                int sum_y = 0;
                int count = 0;
                const int y_end = std::min(frame.height, (by + 1) * 8);
                const int x_end = std::min(frame.width, (bx + 1) * 8);
                for (int y = by * 8; y < y_end; ++y) {
                    const uint8_t* row = frame.data + static_cast<size_t>(y) * static_cast<size_t>(frame.stride);
                    for (int x = bx * 8; x < x_end; ++x) {
                        const uint8_t* px = row + static_cast<size_t>(x) * 4u;
                        const int b = px[0];
                        const int g = px[1];
                        const int r = px[2];
                        sum_y += (77 * r + 150 * g + 29 * b) >> 8;
                        ++count;
                    }
                }
                const int avg_y = count > 0 ? (sum_y / count) : 128;
                // 2D DCT DC coefficient of constant value (avg_y - 128) is 8 * (avg_y - 128).
                // Quantized by step 16 -> (avg_y - 128) / 2.
                const int dc = (avg_y - 128) / 2;
                const int diff = dc - prev_dc;
                prev_dc = dc;

                const int cat = bit_category(diff);
                bits.write_bits(kDcCode[static_cast<size_t>(cat)], kDcLen[static_cast<size_t>(cat)]);
                if (cat > 0) {
                    const uint32_t encoded =
                        diff > 0 ? static_cast<uint32_t>(diff) : static_cast<uint32_t>(diff + ((1 << cat) - 1));
                    bits.write_bits(encoded, cat);
                }
                // AC EOB (1-bit code 0)
                bits.write_bits(0, 1);
            }
        }
        bits.align();

        // EOI
        write_bytes(out, {0xFF, 0xD9});
        return out;
    }

} // namespace test_util
