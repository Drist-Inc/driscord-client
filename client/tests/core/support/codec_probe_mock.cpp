#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

int main(int argc, char** argv) {
    bool h264 = true;
    int64_t luid = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--no-h264")
            h264 = false;
        else if (arg == "--h264")
            h264 = true;
        else if (arg == "--adapter-luid" && i + 1 < argc)
            luid = std::atoll(argv[++i]);
    }

    if (const char* counter_path = std::getenv("DRISCORD_MOCK_PROBE_COUNTER_FILE");
        counter_path && counter_path[0] != '\0') {
        std::ofstream counter(counter_path, std::ios::app);
        counter << "1\n";
        counter.flush();
    }

    const char* mode_env = std::getenv("DRISCORD_MOCK_PROBE_MODE");
    const std::string_view mode = mode_env ? std::string_view(mode_env) : std::string_view("ok");

    if (mode == "exit1")
        return 1;
    if (mode == "segfault") {
        std::raise(SIGSEGV);
        return 139;
    }
    if (mode == "hang") {
        std::this_thread::sleep_for(std::chrono::seconds(15));
        return 0;
    }
    if (mode == "bad_json") {
        std::cout << "{corrupted json\n";
        return 0;
    }
    if (mode == "wrong_schema") {
        std::cout
            << R"({"schema_version":999,"h264_enabled":true,"adapter_luid":0,"has_encoders":true,"encoders":[{"id":"software","name":"Software","available":true,"reason":""}],"has_decode_support":true,"decode_support":{"av1":false,"h264":false}})"
            << '\n';
        return 0;
    }

    std::cout
        << R"json({"schema_version":1,"h264_enabled":)json" << (h264 ? "true" : "false")
        << R"json(,"adapter_luid":)json" << luid
        << R"json(,"has_encoders":true,"encoders":[{"id":"auto","name":"Auto","available":true,"reason":""},{"id":"software","name":"Software (CPU)","available":true,"reason":""},{"id":"vaapi:/dev/dri/renderD128","name":"VA-API Test GPU","available":true,"reason":""}],"has_decode_support":true,"decode_support":{"av1":true,"h264":true}})json"
        << '\n';
    std::cout.flush();
    return 0;
}
