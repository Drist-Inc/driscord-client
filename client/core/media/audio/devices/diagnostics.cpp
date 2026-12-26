#include "media/audio/devices/diagnostics.hpp"

#include "utils/log.hpp"

#include <algorithm>
#include <iomanip>
#include <mutex>
#include <sstream>

#if defined(_WIN32)
// clang-format off
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <wrl/client.h>
// clang-format on
#endif

namespace driscord::media::detail {
    namespace {
        std::uint16_t word(std::span<const std::byte> bytes, std::size_t at) {
            return std::to_integer<std::uint16_t>(bytes[at]) | (std::to_integer<std::uint16_t>(bytes[at + 1]) << 8);
        }

        std::uint32_t dword(std::span<const std::byte> bytes, std::size_t at) {
            return std::uint32_t(word(bytes, at)) | (std::uint32_t(word(bytes, at + 2)) << 16);
        }

        std::string hexadecimal(std::uint32_t value) {
            std::ostringstream out;
            out << "0x" << std::hex << value;
            return out.str();
        }

#if defined(_WIN32)
        using Microsoft::WRL::ComPtr;

        std::string utf8(const wchar_t* value) {
            if (!value)
                return {};
            int size = 0;
            while (size < 512 && value[size] != L'\0') ++size;
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, value, size, nullptr, 0, nullptr, nullptr);
            if (bytes <= 0)
                return {};
            std::string result(static_cast<std::size_t>(bytes), '\0');
            WideCharToMultiByte(CP_UTF8, 0, value, size, result.data(), bytes, nullptr, nullptr);
            return result;
        }

        void property(std::ostringstream& out,
                      IPropertyStore* store,
                      const PROPERTYKEY& key,
                      std::string_view label,
                      bool format = false) {
            PROPVARIANT value;
            PropVariantInit(&value);
            const HRESULT result = store->GetValue(key, &value);
            out << ' ' << label << '=';
            if (FAILED(result)) {
                out << "unavailable(" << hexadecimal(static_cast<std::uint32_t>(result)) << ')';
            } else if (format && value.vt == VT_BLOB && value.blob.pBlobData && value.blob.cbSize <= 4096) {
                const auto bytes =
                    std::span(reinterpret_cast<const std::byte*>(value.blob.pBlobData), value.blob.cbSize);
                if (const auto parsed = parse_audio_endpoint_format(bytes))
                    out << '{' << describe_audio_endpoint_format(*parsed) << '}';
                else
                    out << "malformed(bytes=" << value.blob.cbSize << ')';
            } else if (!format && value.vt == VT_LPWSTR) {
                out << '"' << utf8(value.pwszVal) << '"';
            } else if (!format && value.vt == VT_UI4) {
                out << value.ulVal;
            } else {
                out << "unavailable(type=" << value.vt << ')';
            }
            PropVariantClear(&value);
        }

        std::string endpoint(IMMDevice* device) {
            std::ostringstream out;
            LPWSTR id = nullptr;
            const HRESULT named = device->GetId(&id);
            if (SUCCEEDED(named))
                out << "id=\"" << utf8(id) << '"';
            else
                out << "id_error=" << hexadecimal(static_cast<std::uint32_t>(named));
            CoTaskMemFree(id);
            DWORD state = 0;
            const HRESULT stated = device->GetState(&state);
            out << " state=" << hexadecimal(SUCCEEDED(stated) ? state : static_cast<std::uint32_t>(stated));
            ComPtr<IPropertyStore> store;
            const HRESULT opened = device->OpenPropertyStore(STGM_READ, &store);
            if (SUCCEEDED(opened)) {
                property(out, store.Get(), PKEY_Device_FriendlyName, "name");
                property(out, store.Get(), PKEY_AudioEndpoint_FormFactor, "form_factor");
                property(out, store.Get(), PKEY_AudioEngine_DeviceFormat, "engine_format", true);
            } else {
                out << " properties_error=" << hexadecimal(static_cast<std::uint32_t>(opened));
            }
            return out.str();
        }

        std::string default_endpoint(IMMDeviceEnumerator* enumerator, EDataFlow flow, ERole role) {
            ComPtr<IMMDevice> device;
            const HRESULT result = enumerator->GetDefaultAudioEndpoint(flow, role, &device);
            return SUCCEEDED(result) ? endpoint(device.Get())
                                     : "unavailable(" + hexadecimal(static_cast<std::uint32_t>(result)) + ')';
        }

        std::string windows_snapshot(bool recording, std::string_view selected) {
            const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE)
                return "com_error=" + hexadecimal(static_cast<std::uint32_t>(initialized));
            std::ostringstream out;
            {
                ComPtr<IMMDeviceEnumerator> enumerator;
                const HRESULT created =
                    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
                if (FAILED(created)) {
                    out << "enumerator_error=" << hexadecimal(static_cast<std::uint32_t>(created));
                } else {
                    const auto flow = recording ? eCapture : eRender;
                    out << "console={" << default_endpoint(enumerator.Get(), flow, eConsole) << '}';
                    out << " communications={" << default_endpoint(enumerator.Get(), flow, eCommunications) << '}';
                    if (selected.starts_with("guid:")) {
                        const auto text = selected.substr(5);
                        const int size = text.size() > 2048 ? 0
                                                            : MultiByteToWideChar(CP_UTF8,
                                                                                  MB_ERR_INVALID_CHARS,
                                                                                  text.data(),
                                                                                  static_cast<int>(text.size()),
                                                                                  nullptr,
                                                                                  0);
                        std::wstring id(size > 0 ? static_cast<std::size_t>(size) : 0, L'\0');
                        if (size > 0)
                            MultiByteToWideChar(CP_UTF8,
                                                MB_ERR_INVALID_CHARS,
                                                text.data(),
                                                static_cast<int>(text.size()),
                                                id.data(),
                                                size);
                        ComPtr<IMMDevice> device;
                        const HRESULT found = id.empty() ? E_INVALIDARG : enumerator->GetDevice(id.c_str(), &device);
                        out << " selected={"
                            << (SUCCEEDED(found)
                                    ? endpoint(device.Get())
                                    : "unavailable(" + hexadecimal(static_cast<std::uint32_t>(found)) + ')')
                            << '}';
                    } else {
                        out << " selected_resolution="
                            << (selected == "default" ? "WindowsDeviceType::kDefaultDevice" : "non-guid-id");
                    }
                }
            }
            if (SUCCEEDED(initialized))
                CoUninitialize();
            return out.str();
        }
#endif
    } // namespace

    std::optional<AudioEndpointFormat> parse_audio_endpoint_format(std::span<const std::byte> bytes) {
        if (bytes.size() < 16 || bytes.size() == 17)
            return std::nullopt;
        if (bytes.size() >= 18 && word(bytes, 16) > bytes.size() - 18)
            return std::nullopt;
        AudioEndpointFormat format{
            .tag = word(bytes, 0),
            .channels = word(bytes, 2),
            .sample_rate = dword(bytes, 4),
            .bytes_per_second = dword(bytes, 8),
            .block_align = word(bytes, 12),
            .bits_per_sample = word(bytes, 14),
            .valid_bits = {},
            .channel_mask = {},
            .subtype = {},
        };
        if (format.tag == 0xfffe) {
            if (bytes.size() < 40 || word(bytes, 16) < 22)
                return std::nullopt;
            format.valid_bits = word(bytes, 18);
            format.channel_mask = dword(bytes, 20);
            std::array<std::byte, 16> subtype;
            std::copy_n(bytes.begin() + 24, subtype.size(), subtype.begin());
            format.subtype = subtype;
        }
        return format;
    }

    std::string describe_audio_endpoint_format(const AudioEndpointFormat& format) {
        std::ostringstream out;
        out << "tag=" << hexadecimal(format.tag) << " rate=" << format.sample_rate << " channels=" << format.channels
            << " bits=" << format.bits_per_sample << " block_align=" << format.block_align
            << " bytes_per_second=" << format.bytes_per_second;
        if (format.valid_bits)
            out << " valid_bits=" << *format.valid_bits;
        if (format.channel_mask)
            out << " channel_mask=" << hexadecimal(*format.channel_mask);
        if (format.subtype) {
            out << " subtype_bytes=" << std::hex << std::setfill('0');
            for (const auto byte : *format.subtype) out << std::setw(2) << std::to_integer<unsigned>(byte);
        }
        return out.str();
    }

    void log_audio_endpoints(bool recording, std::string_view selected, std::string_view context) {
#if defined(_WIN32)
        const auto snapshot = windows_snapshot(recording, selected);
        static std::mutex mutex;
        static std::array<std::string, 2> previous;
        const auto text = std::string(selected) + ' ' + snapshot;
        {
            std::scoped_lock lock(mutex);
            auto& held = previous[recording ? 0 : 1];
            if (held == text)
                return;
            held = text;
        }
        LOG_INFO() << "[audio-endpoint] context=" << context << " direction=" << (recording ? "input" : "output")
                   << " selected=\"" << selected << "\" " << snapshot
                   << " metadata_only=1 engine_format_is_not_stream_format=1";
#else
        (void) recording;
        (void) selected;
        (void) context;
#endif
    }
} // namespace driscord::media::detail
