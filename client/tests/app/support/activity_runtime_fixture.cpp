#include <cstdlib>
#include <iostream>
#include <string>

namespace {
    std::string stringField(const std::string& line, const std::string& key) {
        const auto marker = '"' + key + "\":\"";
        const auto begin = line.find(marker);
        if (begin == std::string::npos)
            return {};
        const auto value = begin + marker.size();
        const auto end = line.find('"', value);
        return end == std::string::npos ? std::string{} : line.substr(value, end - value);
    }

    std::string objectField(const std::string& line, const std::string& key) {
        const auto begin = line.find('"' + key + "\":{");
        if (begin == std::string::npos)
            return "{}";
        const auto start = begin + key.size() + 3;
        int depth = 0;
        bool quoted = false;
        bool escaped = false;
        for (auto at = start; at < line.size(); ++at) {
            const auto character = line[at];
            if (quoted) {
                if (escaped)
                    escaped = false;
                else if (character == '\\')
                    escaped = true;
                else if (character == '"')
                    quoted = false;
            } else if (character == '"') {
                quoted = true;
            } else if (character == '{') {
                ++depth;
            } else if (character == '}' && --depth == 0) {
                return line.substr(start, at - start + 1);
            }
        }
        return "{}";
    }
} // namespace

int main(int argc, char* argv[]) {
    if (argc != 2 || std::string(argv[1]) != "--stdio")
        return 2;
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto id = stringField(line, "id");
        const auto method = stringField(line, "method");
        if (method == "test.environment") {
            const bool directories =
                std::getenv("APPDATA") && std::getenv("LOCALAPPDATA") && std::getenv("USERPROFILE");
            const bool secret = std::getenv("DRISCORD_RUNTIME_TEST_SECRET") != nullptr;
            std::cout << "{\"id\":\"" << id
                      << "\",\"result\":{\"standardDirectories\":" << (directories ? "true" : "false")
                      << ",\"privateVariable\":" << (secret ? "true" : "false") << "}}\n"
                      << std::flush;
            continue;
        }
        if (method == "test.wait")
            continue;
        if (method == "test.invalid") {
            std::cout << "not json\n" << std::flush;
            continue;
        }
        if (method == "test.large") {
            std::cout << "{\"id\":\"" << id << "\",\"result\":{\"text\":\"" << std::string(1024 * 1024, 'x') << "\"}}\n"
                      << std::flush;
            continue;
        }
        if (method == "test.emit")
            std::cout << "{\"event\":\"fixture.changed\",\"params\":{\"ready\":true}}\n";
        if (method == "private.complete") {
            const bool captured = line.find("\"callbackUrl\":\"https://app.example.test/callback") != std::string::npos;
            std::cout << "{\"id\":\"" << id
                      << "\",\"result\":{\"status\":\"connected\",\"captured\":" << (captured ? "true" : "false")
                      << "}}\n"
                      << std::flush;
            continue;
        }
        std::cout << "{\"id\":\"" << id << "\",\"result\":{\"received\":" << objectField(line, "params") << "}}\n"
                  << std::flush;
    }
}
