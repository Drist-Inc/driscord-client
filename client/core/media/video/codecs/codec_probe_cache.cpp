#include "media/video/codecs/codec_probe_cache.hpp"

#include "utils/log.hpp"

#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#endif
#endif

namespace driscord::media::detail {

    namespace {

        constexpr std::string_view kCacheFileName = "video-codec-probe-v1.json";
#if defined(_WIN32)
        constexpr std::string_view kHelperExecutableName = "driscord_codec_probe.exe";
#else
        constexpr std::string_view kHelperExecutableName = "driscord_codec_probe";
#endif

        std::atomic<uint64_t> g_temp_file_counter{0};

        int64_t wall_clock_epoch_ms() {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
        }

        std::string trim_ascii(std::string value) {
            const auto is_space = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
            while (!value.empty() && is_space(static_cast<unsigned char>(value.front()))) value.erase(value.begin());
            while (!value.empty() && is_space(static_cast<unsigned char>(value.back()))) value.pop_back();
            return value;
        }

        std::string read_small_text_file(const std::filesystem::path& path, size_t max_bytes = 256) {
            std::ifstream stream(path, std::ios::binary);
            if (!stream)
                return {};
            std::string buffer(max_bytes, '\0');
            stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            buffer.resize(static_cast<size_t>(stream.gcount()));
            return trim_ascii(std::move(buffer));
        }

        std::string env_var_string(const char* name) {
            const char* value = std::getenv(name);
            return value ? std::string(value) : std::string{};
        }

        std::optional<std::filesystem::path> current_executable_dir() {
#if defined(_WIN32)
            std::wstring buffer(MAX_PATH, L'\0');
            while (true) {
                const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
                if (length == 0)
                    return std::nullopt;
                if (length < buffer.size()) {
                    buffer.resize(length);
                    return std::filesystem::path(buffer).parent_path();
                }
                if (buffer.size() >= 32768)
                    return std::nullopt;
                buffer.resize(buffer.size() * 2);
            }
#elif defined(__APPLE__)
            uint32_t size = 0;
            _NSGetExecutablePath(nullptr, &size);
            if (size == 0)
                return std::nullopt;
            std::string buffer(size, '\0');
            if (_NSGetExecutablePath(buffer.data(), &size) != 0)
                return std::nullopt;
            std::error_code ec;
            auto canonical = std::filesystem::weakly_canonical(std::filesystem::path(buffer.c_str()), ec);
            if (ec)
                return std::filesystem::path(buffer.c_str()).parent_path();
            return canonical.parent_path();
#elif defined(__linux__)
            std::error_code ec;
            auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
            if (ec || exe.empty())
                return std::nullopt;
            return exe.parent_path();
#else
            return std::nullopt;
#endif
        }

        std::vector<VideoEncoderInfo> to_encoder_list(const std::vector<CodecProbeEncoderEntry>& entries) {
            std::vector<VideoEncoderInfo> out;
            out.reserve(entries.size());
            for (const auto& entry : entries) {
                out.push_back(VideoEncoderInfo{
                    .id = entry.id,
                    .name = entry.name,
                    .available = entry.available,
                    .unavailable_reason = entry.reason,
                });
            }
            return out;
        }

        std::string file_stat_fingerprint(const std::filesystem::path& path) {
            std::error_code ec;
            if (!std::filesystem::exists(path, ec) || ec)
                return {};
            const auto mtime = std::filesystem::last_write_time(path, ec);
            if (ec)
                return {};
            uint64_t size = 0;
            if (std::filesystem::is_regular_file(path, ec) && !ec) {
                size = std::filesystem::file_size(path, ec);
                if (ec)
                    size = 0;
            }
            const auto ticks = static_cast<int64_t>(mtime.time_since_epoch().count());
            return path.filename().string() + ":" + std::to_string(size) + ":" + std::to_string(ticks);
        }

        std::expected<void, std::string> atomic_write_file(const std::filesystem::path& target,
                                                           std::string_view content) {
            std::error_code ec;
            const auto parent = target.parent_path();
            if (!parent.empty()) {
                std::filesystem::create_directories(parent, ec);
                if (ec)
                    return std::unexpected("failed to create cache directory: " + ec.message());
            }

            const auto seq = ++g_temp_file_counter;
#if defined(_WIN32)
            const auto pid = static_cast<uint64_t>(GetCurrentProcessId());
#else
            const auto pid = static_cast<uint64_t>(getpid());
#endif
            auto temp = target;
            temp += ".tmp." + std::to_string(pid) + "." + std::to_string(seq);

            {
                std::ofstream out(temp, std::ios::binary | std::ios::trunc);
                if (!out)
                    return std::unexpected("failed to open temp cache file for writing");
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
                out.flush();
                if (!out.good()) {
                    out.close();
                    std::filesystem::remove(temp, ec);
                    return std::unexpected("failed to write temp cache file");
                }
            }

#if defined(_WIN32)
            if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                const DWORD err = GetLastError();
                std::filesystem::remove(temp, ec);
                return std::unexpected("failed to replace cache file (win32 error " + std::to_string(err) + ")");
            }
#else
            std::filesystem::rename(temp, target, ec);
            if (ec) {
                std::filesystem::remove(temp, ec);
                return std::unexpected("failed to rename temp cache file: " + ec.message());
            }
#endif
            return {};
        }

        std::expected<std::string, std::string> run_probe_subprocess(const std::filesystem::path& helper_path,
                                                                     const std::vector<std::string>& args,
                                                                     std::chrono::milliseconds timeout) {
            const auto effective_timeout = timeout.count() > 0 ? timeout : kCodecProbeTimeout;
#if defined(_WIN32)
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;

            HANDLE stdout_read = nullptr;
            HANDLE stdout_write = nullptr;
            if (!CreatePipe(&stdout_read, &stdout_write, &sa, 0))
                return std::unexpected("CreatePipe failed");
            SetHandleInformation(stdout_read, HANDLE_FLAG_INHERIT, 0);

            HANDLE nul_handle = CreateFileW(L"NUL",
                                            GENERIC_READ | GENERIC_WRITE,
                                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                                            &sa,
                                            OPEN_EXISTING,
                                            FILE_ATTRIBUTE_NORMAL,
                                            nullptr);

            HANDLE job = CreateJobObjectW(nullptr, nullptr);
            if (job) {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
                info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
            }

            auto quote_arg = [](const std::wstring& arg) -> std::wstring {
                if (arg.find_first_of(L" \t\"") == std::wstring::npos && !arg.empty())
                    return arg;
                std::wstring quoted = L"\"";
                for (wchar_t ch : arg) {
                    if (ch == L'"')
                        quoted += L"\\\"";
                    else
                        quoted += ch;
                }
                quoted += L"\"";
                return quoted;
            };

            std::wstring cmdline = quote_arg(helper_path.wstring());
            for (const auto& arg : args) {
                cmdline += L" ";
                cmdline += quote_arg(std::filesystem::path(arg).wstring());
            }

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdInput = nul_handle != INVALID_HANDLE_VALUE ? nul_handle : nullptr;
            si.hStdOutput = stdout_write;
            si.hStdError = nul_handle != INVALID_HANDLE_VALUE ? nul_handle : nullptr;

            PROCESS_INFORMATION pi{};
            const BOOL created = CreateProcessW(helper_path.c_str(),
                                                cmdline.data(),
                                                nullptr,
                                                nullptr,
                                                TRUE,
                                                CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                                nullptr,
                                                nullptr,
                                                &si,
                                                &pi);

            CloseHandle(stdout_write);
            if (nul_handle != INVALID_HANDLE_VALUE)
                CloseHandle(nul_handle);

            if (!created) {
                const DWORD err = GetLastError();
                CloseHandle(stdout_read);
                if (job)
                    CloseHandle(job);
                return std::unexpected("CreateProcessW failed with error " + std::to_string(err));
            }

            if (job)
                AssignProcessToJobObject(job, pi.hProcess);
            ResumeThread(pi.hThread);
            CloseHandle(pi.hThread);

            std::string output;
            bool output_overflow = false;
            std::thread reader([stdout_read, &output, &output_overflow] {
                std::array<char, 4096> chunk{};
                DWORD read_bytes = 0;
                while (ReadFile(stdout_read, chunk.data(), static_cast<DWORD>(chunk.size()), &read_bytes, nullptr) &&
                       read_bytes > 0) {
                    if (output.size() + read_bytes > kCodecProbeMaxOutputBytes) {
                        output_overflow = true;
                        break;
                    }
                    output.append(chunk.data(), read_bytes);
                }
            });

            const DWORD wait_ms =
                static_cast<DWORD>(std::min<int64_t>(effective_timeout.count(), static_cast<int64_t>(INFINITE - 1)));
            const DWORD wait_result = WaitForSingleObject(pi.hProcess, wait_ms);
            bool timed_out = false;
            if (wait_result == WAIT_TIMEOUT) {
                timed_out = true;
                if (job)
                    TerminateJobObject(job, 1);
                TerminateProcess(pi.hProcess, 1);
                WaitForSingleObject(pi.hProcess, 2000);
            }

            DWORD exit_code = 1;
            GetExitCodeProcess(pi.hProcess, &exit_code);
            CloseHandle(pi.hProcess);
            if (job)
                CloseHandle(job);
            CloseHandle(stdout_read);
            if (reader.joinable())
                reader.join();

            if (timed_out)
                return std::unexpected("codec probe timed out");
            if (output_overflow)
                return std::unexpected("codec probe output exceeded size limit");
            if (exit_code != 0)
                return std::unexpected("codec probe exited with code " + std::to_string(exit_code));
            return output;
#else
            int pipe_fds[2] = {-1, -1};
            if (pipe(pipe_fds) != 0)
                return std::unexpected("pipe() failed: " + std::string(std::strerror(errno)));
            fcntl(pipe_fds[0], F_SETFD, FD_CLOEXEC);
            fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);

            std::vector<std::string> argv_storage;
            argv_storage.reserve(args.size() + 1);
            argv_storage.push_back(helper_path.string());
            for (const auto& arg : args) argv_storage.push_back(arg);

            std::vector<char*> argv_ptrs;
            argv_ptrs.reserve(argv_storage.size() + 1);
            for (auto& s : argv_storage) argv_ptrs.push_back(s.data());
            argv_ptrs.push_back(nullptr);

            const pid_t pid = fork();
            if (pid < 0) {
                const int err = errno;
                close(pipe_fds[0]);
                close(pipe_fds[1]);
                return std::unexpected("fork() failed: " + std::string(std::strerror(err)));
            }

            if (pid == 0) {
                close(pipe_fds[0]);
                if (dup2(pipe_fds[1], STDOUT_FILENO) < 0)
                    _exit(127);
                close(pipe_fds[1]);

                const int dev_null = open("/dev/null", O_RDWR);
                if (dev_null >= 0) {
                    (void) dup2(dev_null, STDIN_FILENO);
                    (void) dup2(dev_null, STDERR_FILENO);
                    if (dev_null > STDERR_FILENO)
                        close(dev_null);
                }

                execv(argv_storage[0].c_str(), argv_ptrs.data());
                _exit(127);
            }

            close(pipe_fds[1]);
            const int flags = fcntl(pipe_fds[0], F_GETFL, 0);
            if (flags >= 0)
                fcntl(pipe_fds[0], F_SETFL, flags | O_NONBLOCK);

            const auto deadline = std::chrono::steady_clock::now() + effective_timeout;
            std::string output;
            bool eof = false;
            bool timed_out = false;
            bool output_overflow = false;
            std::array<char, 4096> chunk{};

            while (!eof) {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) {
                    timed_out = true;
                    break;
                }
                const auto remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                pollfd pfd{};
                pfd.fd = pipe_fds[0];
                pfd.events = POLLIN;
                const int poll_rc = poll(&pfd, 1, static_cast<int>(std::max<int64_t>(1, remaining_ms)));
                if (poll_rc < 0) {
                    if (errno == EINTR)
                        continue;
                    break;
                }
                if (poll_rc == 0) {
                    timed_out = true;
                    break;
                }
                while (true) {
                    const ssize_t n = read(pipe_fds[0], chunk.data(), chunk.size());
                    if (n > 0) {
                        if (output.size() + static_cast<size_t>(n) > kCodecProbeMaxOutputBytes) {
                            output_overflow = true;
                            eof = true;
                            break;
                        }
                        output.append(chunk.data(), static_cast<size_t>(n));
                    } else if (n == 0) {
                        eof = true;
                        break;
                    } else {
                        if (errno == EINTR)
                            continue;
                        if (errno == EAGAIN || errno == EWOULDBLOCK)
                            break;
                        eof = true;
                        break;
                    }
                }
            }
            close(pipe_fds[0]);

            int status = 0;
            bool reaped = false;
            if (timed_out || output_overflow) {
                kill(pid, SIGKILL);
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
                }
                reaped = true;
            } else {
                while (!reaped) {
                    const pid_t w = waitpid(pid, &status, WNOHANG);
                    if (w == pid) {
                        reaped = true;
                        break;
                    }
                    if (w < 0) {
                        if (errno == EINTR)
                            continue;
                        break;
                    }
                    if (std::chrono::steady_clock::now() >= deadline) {
                        timed_out = true;
                        kill(pid, SIGKILL);
                        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
                        }
                        reaped = true;
                        break;
                    }
                    poll(nullptr, 0, 5);
                }
            }

            if (timed_out)
                return std::unexpected("codec probe timed out");
            if (output_overflow)
                return std::unexpected("codec probe output exceeded size limit");
            if (!reaped)
                return std::unexpected("failed to reap codec probe process");
            if (WIFSIGNALED(status))
                return std::unexpected("codec probe terminated by signal " + std::to_string(WTERMSIG(status)));
            if (!WIFEXITED(status))
                return std::unexpected("codec probe did not exit normally");
            if (WEXITSTATUS(status) != 0)
                return std::unexpected("codec probe exited with status " + std::to_string(WEXITSTATUS(status)));
            return output;
#endif
        }

    } // namespace

    CodecProbeCache::CodecProbeCache(CodecProbeConfig config)
        : config_(std::move(config)) {}

    std::filesystem::path CodecProbeCache::default_cache_file() {
#if defined(_WIN32)
        if (const auto local = env_var_string("LOCALAPPDATA"); !local.empty())
            return std::filesystem::path(local) / "driscord" / "cache" / kCacheFileName;
        if (const auto temp = env_var_string("TEMP"); !temp.empty())
            return std::filesystem::path(temp) / "driscord" / kCacheFileName;
        return std::filesystem::temp_directory_path() / "driscord" / kCacheFileName;
#elif defined(__APPLE__)
        if (const auto home = env_var_string("HOME"); !home.empty())
            return std::filesystem::path(home) / "Library" / "Caches" / "driscord" / kCacheFileName;
        return std::filesystem::temp_directory_path() / "driscord" / kCacheFileName;
#else
        if (const auto xdg = env_var_string("XDG_CACHE_HOME"); !xdg.empty())
            return std::filesystem::path(xdg) / "driscord" / kCacheFileName;
        if (const auto home = env_var_string("HOME"); !home.empty())
            return std::filesystem::path(home) / ".cache" / "driscord" / kCacheFileName;
        return std::filesystem::temp_directory_path() / "driscord" / kCacheFileName;
#endif
    }

    std::optional<std::filesystem::path> CodecProbeCache::locate_helper_binary() {
        std::error_code ec;
        if (const auto override_path = env_var_string("DRISCORD_CODEC_PROBE_BIN"); !override_path.empty()) {
            std::filesystem::path candidate(override_path);
            if (std::filesystem::is_regular_file(candidate, ec) && !ec)
                return candidate;
        }
        if (const auto exe_dir = current_executable_dir()) {
            auto candidate = *exe_dir / kHelperExecutableName;
            if (std::filesystem::is_regular_file(candidate, ec) && !ec)
                return candidate;
        }
        return std::nullopt;
    }

    std::string CodecProbeCache::compute_binary_fingerprint(const std::filesystem::path& binary_path) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(binary_path, ec);
        if (ec)
            return binary_path.filename().string() + ":missing";
        const auto mtime = std::filesystem::last_write_time(binary_path, ec);
        const auto ticks = ec ? int64_t{0} : static_cast<int64_t>(mtime.time_since_epoch().count());
        return binary_path.filename().string() + ":" + std::to_string(size) + ":" + std::to_string(ticks);
    }

    std::string CodecProbeCache::compute_environment_fingerprint() {
        std::ostringstream out;
#if defined(__linux__)
        out << "linux";
        utsname uts{};
        if (uname(&uts) == 0)
            out << "|k=" << uts.release;

        std::vector<std::string> render_nodes;
        std::error_code ec;
        if (std::filesystem::is_directory("/sys/class/drm", ec) && !ec) {
            for (const auto& entry : std::filesystem::directory_iterator("/sys/class/drm", ec)) {
                if (ec)
                    break;
                const auto name = entry.path().filename().string();
                if (!name.starts_with("renderD"))
                    continue;
                const auto dev = entry.path() / "device";
                const auto vendor = read_small_text_file(dev / "vendor");
                const auto device = read_small_text_file(dev / "device");
                const auto revision = read_small_text_file(dev / "revision");
                std::string driver;
                std::error_code link_ec;
                if (const auto driver_target = std::filesystem::read_symlink(dev / "driver", link_ec); !link_ec)
                    driver = driver_target.filename().string();
                render_nodes.push_back(name + "=" + vendor + ":" + device + ":" + revision + ":" + driver);
            }
        }
        std::sort(render_nodes.begin(), render_nodes.end());
        for (const auto& node : render_nodes) out << "|drm=" << node;

        if (const auto nv_ver = read_small_text_file("/sys/module/nvidia/version"); !nv_ver.empty())
            out << "|nv=" << nv_ver;

        for (const char* env_name :
             {"LIBVA_DRIVER_NAME", "LIBVA_DRIVERS_PATH", "VDPAU_DRIVER", "DRI_PRIME", "DRISCORD_VAAPI_DEVICE"}) {
            if (const auto val = env_var_string(env_name); !val.empty())
                out << "|" << env_name << "=" << val;
        }

        for (const char* probe_path : {"/usr/lib/x86_64-linux-gnu/libva.so.2",
                                       "/usr/lib/libva.so.2",
                                       "/usr/lib64/libva.so.2",
                                       "/usr/lib/x86_64-linux-gnu/dri",
                                       "/usr/lib/dri",
                                       "/run/opengl-driver/lib/dri",
                                       "/usr/lib/x86_64-linux-gnu/libnvidia-encode.so.1",
                                       "/usr/lib/libnvidia-encode.so.1"}) {
            if (const auto fp = file_stat_fingerprint(probe_path); !fp.empty())
                out << "|fs=" << fp;
        }
#elif defined(_WIN32)
        out << "windows";
        std::array<wchar_t, MAX_PATH> sys_dir{};
        if (const UINT len = GetSystemDirectoryW(sys_dir.data(), static_cast<UINT>(sys_dir.size()));
            len > 0 && len < sys_dir.size()) {
            const auto kernel32 = std::filesystem::path(std::wstring(sys_dir.data(), len)) / L"kernel32.dll";
            if (const auto fp = file_stat_fingerprint(kernel32); !fp.empty())
                out << "|os=" << fp;
        }

        constexpr const wchar_t* kDisplayClassRoot =
            L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}";
        for (int index = 0; index < 8; ++index) {
            wchar_t subkey[160]{};
            swprintf(subkey, 160, L"%s\\%04d", kDisplayClassRoot, index);
            HKEY key = nullptr;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS)
                continue;
            auto read_reg_str = [key](const wchar_t* name) -> std::string {
                std::array<wchar_t, 256> buf{};
                DWORD size = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
                DWORD type = 0;
                if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &size) !=
                        ERROR_SUCCESS ||
                    type != REG_SZ)
                    return {};
                const size_t chars = size / sizeof(wchar_t);
                std::wstring ws(buf.data(), chars);
                while (!ws.empty() && ws.back() == L'\0') ws.pop_back();
                return std::filesystem::path(ws).string();
            };
            const auto ver = read_reg_str(L"DriverVersion");
            const auto dev = read_reg_str(L"MatchingDeviceId");
            RegCloseKey(key);
            if (!ver.empty() || !dev.empty())
                out << "|gpu" << index << "=" << dev << ":" << ver;
        }
#elif defined(__APPLE__)
        out << "macos";
        for (const char* key : {"kern.osversion", "hw.model", "machdep.cpu.brand_string"}) {
            size_t len = 0;
            if (sysctlbyname(key, nullptr, &len, nullptr, 0) == 0 && len > 0 && len < 256) {
                std::string value(len, '\0');
                if (sysctlbyname(key, value.data(), &len, nullptr, 0) == 0) {
                    while (!value.empty() && value.back() == '\0') value.pop_back();
                    out << "|" << key << "=" << value;
                }
            }
        }
#else
        out << "unknown";
#endif
        return out.str();
    }

    std::expected<CodecProbeReport, std::string> CodecProbeCache::parse_report_json(std::string_view json) {
        const auto parsed = rfl::json::read<CodecProbeReport>(std::string(json));
        if (!parsed)
            return std::unexpected("invalid codec probe JSON: " + parsed.error().what());
        const auto& report = parsed.value();
        if (report.schema_version != kCodecProbeSchemaVersion) {
            return std::unexpected("unexpected codec probe schema_version: " + std::to_string(report.schema_version));
        }
        if (report.has_encoders && report.encoders.empty())
            return std::unexpected("codec probe returned empty encoder list");
        return report;
    }

    std::optional<std::filesystem::path> CodecProbeCache::effective_helper_path() const {
        if (!config_.helper_path.empty()) {
            std::error_code ec;
            if (std::filesystem::is_regular_file(config_.helper_path, ec) && !ec)
                return config_.helper_path;
            return std::nullopt;
        }
        return locate_helper_binary();
    }

    std::filesystem::path CodecProbeCache::effective_cache_file() const {
        return config_.cache_file.empty() ? default_cache_file() : config_.cache_file;
    }

    int64_t CodecProbeCache::current_epoch_ms() const {
        return config_.now_epoch_ms ? config_.now_epoch_ms() : wall_clock_epoch_ms();
    }

    std::string CodecProbeCache::build_cache_key(const std::filesystem::path& helper,
                                                 bool software_h264,
                                                 int64_t adapter_luid) const {
        const auto bin_fp = compute_binary_fingerprint(helper);
        const auto env_fp =
            config_.environment_fingerprint ? config_.environment_fingerprint() : compute_environment_fingerprint();
        return "v" + std::to_string(kCodecProbeSchemaVersion) + "|h264=" + (software_h264 ? "1" : "0") +
               "|luid=" + std::to_string(adapter_luid) + "|bin=" + bin_fp + "|env=" + env_fp;
    }

    void CodecProbeCache::ensure_loaded_locked(const std::filesystem::path& cache_path) {
        if (loaded_)
            return;
        loaded_ = true;

        std::error_code ec;
        if (!std::filesystem::is_regular_file(cache_path, ec) || ec)
            return;

        std::ifstream stream(cache_path, std::ios::binary);
        if (!stream)
            return;
        std::ostringstream buffer;
        buffer << stream.rdbuf();
        const auto raw = buffer.str();
        if (raw.empty())
            return;

        const auto parsed = rfl::json::read<CacheDocument>(raw);
        if (!parsed) {
            LOG_WARNING() << "Video codec probe cache corrupted (" << cache_path.string()
                          << "): " << parsed.error().what() << "; ignoring cached entries";
            return;
        }
        if (parsed.value().schema_version != kCodecProbeSchemaVersion) {
            LOG_INFO() << "Video codec probe cache schema changed; invalidating cached entries";
            return;
        }
        entries_ = parsed.value().entries;
    }

    void CodecProbeCache::save_entry_atomic(const std::filesystem::path& cache_path, CacheEntry entry) {
        CacheDocument doc;
        {
            std::scoped_lock lock(state_mutex_);
            ensure_loaded_locked(cache_path);
            std::erase_if(entries_,
                          [&entry](const CacheEntry& existing) { return existing.cache_key == entry.cache_key; });
            entries_.push_back(std::move(entry));
            if (entries_.size() > kCodecProbeMaxCacheEntries) {
                std::sort(entries_.begin(), entries_.end(), [](const CacheEntry& a, const CacheEntry& b) {
                    return a.updated_at_epoch_ms > b.updated_at_epoch_ms;
                });
                entries_.resize(kCodecProbeMaxCacheEntries);
            }
            doc.schema_version = kCodecProbeSchemaVersion;
            doc.entries = entries_;
        }

        const auto serialized = rfl::json::write(doc);
        if (const auto written = atomic_write_file(cache_path, serialized); !written) {
            LOG_WARNING() << "Video codec probe cache write failed: " << written.error();
        }
    }

    CodecProbeCache::ResolvedProbe CodecProbeCache::resolve(bool software_h264, int64_t adapter_luid) {
        const auto helper = effective_helper_path();
        if (!helper) {
            return ResolvedProbe{
                .status = CodecProbeStatus::HelperMissing,
                .report = {},
                .from_cache = false,
                .error = "driscord_codec_probe helper binary not found",
            };
        }

        const auto cache_path = effective_cache_file();
        const auto cache_key = build_cache_key(*helper, software_h264, adapter_luid);
        const auto now_ms = current_epoch_ms();

        {
            std::scoped_lock lock(state_mutex_);
            ensure_loaded_locked(cache_path);
            for (const auto& entry : entries_) {
                if (entry.cache_key != cache_key)
                    continue;
                if (entry.failed) {
                    if (now_ms < entry.expires_at_epoch_ms) {
                        return ResolvedProbe{
                            .status = CodecProbeStatus::IsolatedFailure,
                            .report = {},
                            .from_cache = true,
                            .error = entry.failure_reason,
                        };
                    }
                    break;
                }
                if (entry.report.schema_version == kCodecProbeSchemaVersion && entry.report.has_encoders &&
                    entry.report.has_decode_support && !entry.report.encoders.empty()) {
                    return ResolvedProbe{
                        .status = CodecProbeStatus::Ok,
                        .report = entry.report,
                        .from_cache = true,
                        .error = {},
                    };
                }
            }
        }

        std::scoped_lock probe_lock(probe_mutex_);
        const auto recheck_now_ms = current_epoch_ms();
        {
            std::scoped_lock lock(state_mutex_);
            for (const auto& entry : entries_) {
                if (entry.cache_key != cache_key)
                    continue;
                if (entry.failed && recheck_now_ms < entry.expires_at_epoch_ms) {
                    return ResolvedProbe{
                        .status = CodecProbeStatus::IsolatedFailure,
                        .report = {},
                        .from_cache = true,
                        .error = entry.failure_reason,
                    };
                }
                if (!entry.failed && entry.report.schema_version == kCodecProbeSchemaVersion &&
                    entry.report.has_encoders && entry.report.has_decode_support && !entry.report.encoders.empty()) {
                    return ResolvedProbe{
                        .status = CodecProbeStatus::Ok,
                        .report = entry.report,
                        .from_cache = true,
                        .error = {},
                    };
                }
            }
        }

        const std::vector<std::string> args = {
            software_h264 ? "--h264" : "--no-h264",
            "--adapter-luid",
            std::to_string(adapter_luid),
            "--probe-encoders",
            "--probe-decode",
        };
        const auto output = run_probe_subprocess(*helper, args, config_.timeout);
        const auto finish_ms = current_epoch_ms();
        if (!output) {
            LOG_WARNING() << "Isolated video codec probe failed: " << output.error()
                          << "; falling back to software codecs";
            save_entry_atomic(cache_path,
                              CacheEntry{
                                  .cache_key = cache_key,
                                  .failed = true,
                                  .failure_reason = output.error(),
                                  .updated_at_epoch_ms = finish_ms,
                                  .expires_at_epoch_ms = finish_ms + config_.negative_ttl.count(),
                                  .report = {},
                              });
            return ResolvedProbe{
                .status = CodecProbeStatus::IsolatedFailure,
                .report = {},
                .from_cache = false,
                .error = output.error(),
            };
        }

        auto parsed = parse_report_json(*output);
        if (!parsed || !parsed->has_encoders || !parsed->has_decode_support) {
            const std::string err = parsed ? std::string("incomplete codec probe report") : parsed.error();
            LOG_WARNING() << "Isolated video codec probe returned invalid report: " << err
                          << "; falling back to software codecs";
            save_entry_atomic(cache_path,
                              CacheEntry{
                                  .cache_key = cache_key,
                                  .failed = true,
                                  .failure_reason = err,
                                  .updated_at_epoch_ms = finish_ms,
                                  .expires_at_epoch_ms = finish_ms + config_.negative_ttl.count(),
                                  .report = {},
                              });
            return ResolvedProbe{
                .status = CodecProbeStatus::IsolatedFailure,
                .report = {},
                .from_cache = false,
                .error = err,
            };
        }

        save_entry_atomic(cache_path,
                          CacheEntry{
                              .cache_key = cache_key,
                              .failed = false,
                              .failure_reason = {},
                              .updated_at_epoch_ms = finish_ms,
                              .expires_at_epoch_ms = 0,
                              .report = *parsed,
                          });
        return ResolvedProbe{
            .status = CodecProbeStatus::Ok,
            .report = std::move(*parsed),
            .from_cache = false,
            .error = {},
        };
    }

    CodecProbeEncodersResult CodecProbeCache::probe_encoders(bool software_h264, int64_t adapter_luid) {
        auto resolved = resolve(software_h264, adapter_luid);
        return CodecProbeEncodersResult{
            .status = resolved.status,
            .encoders = resolved.status == CodecProbeStatus::Ok ? to_encoder_list(resolved.report.encoders)
                                                                : std::vector<VideoEncoderInfo>{},
            .from_cache = resolved.from_cache,
            .error = std::move(resolved.error),
        };
    }

    CodecProbeDecodeResult CodecProbeCache::probe_decode_support(int64_t adapter_luid, bool software_h264) {
        auto resolved = resolve(software_h264, adapter_luid);
        DecodeSupport support;
        if (resolved.status == CodecProbeStatus::Ok) {
            support.av1 = resolved.report.decode_support.av1;
            support.h264 = resolved.report.decode_support.h264;
        }
        return CodecProbeDecodeResult{
            .status = resolved.status,
            .support = support,
            .from_cache = resolved.from_cache,
            .error = std::move(resolved.error),
        };
    }

} // namespace driscord::media::detail
