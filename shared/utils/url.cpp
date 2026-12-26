#include "utils/url.hpp"

namespace utils {

    std::string percent_decoded(std::string_view text) {
        const auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F') {
                return c - 'A' + 10;
            }
            return -1;
        };
        std::string decoded;
        for (size_t i = 0; i < text.size(); ++i) {
            const char c = text[i];
            if (c == '+') {
                decoded += ' ';
            } else if (c == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
                decoded += static_cast<char>((hex(text[i + 1]) << 4) | hex(text[i + 2]));
                i += 2;
            } else {
                decoded += c;
            }
        }
        return decoded;
    }

    std::string percent_encoded(std::string_view text) {
        constexpr std::string_view kHex = "0123456789ABCDEF";
        std::string encoded;
        encoded.reserve(text.size());
        for (const char c : text) {
            const auto byte = static_cast<unsigned char>(c);
            const bool unreserved = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
                                    (byte >= '0' && byte <= '9') || byte == '-' || byte == '.' || byte == '_' ||
                                    byte == '~';
            if (unreserved) {
                encoded.push_back(c);
                continue;
            }
            encoded.push_back('%');
            encoded.push_back(kHex[byte >> 4]);
            encoded.push_back(kHex[byte & 0x0F]);
        }
        return encoded;
    }

} // namespace utils
