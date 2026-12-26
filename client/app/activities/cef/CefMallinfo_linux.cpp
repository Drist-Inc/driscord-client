#include <algorithm>
#include <climits>
#include <dlfcn.h>
#include <malloc.h>

namespace {
    constexpr int saturatedSize(int legacySize) { return legacySize < 0 ? INT_MAX : legacySize; }

    constexpr struct mallinfo safeMallinfo(struct mallinfo info) {
        // shortcut: cap the counters at INT_MAX until CEF replaces legacy mallinfo (Chromium 401168177).
        info.hblkhd = saturatedSize(info.hblkhd);
        info.arena = std::min(saturatedSize(info.arena), INT_MAX - info.hblkhd);
        info.uordblks = saturatedSize(info.uordblks);
        return info;
    }

    constexpr struct mallinfo sampleHeap(int arena, int hblkhd, int allocated) {
        struct mallinfo info{};
        info.arena = arena;
        info.hblkhd = hblkhd;
        info.uordblks = allocated;
        return safeMallinfo(info);
    }

    constexpr auto smallHeap = sampleHeap(32, 64, 16);
    static_assert(smallHeap.arena == 32 && smallHeap.hblkhd == 64 && smallHeap.uordblks == 16);

    constexpr auto wrappedHeap = sampleHeap(32, INT_MIN, -1);
    static_assert(wrappedHeap.arena + wrappedHeap.hblkhd == INT_MAX && wrappedHeap.uordblks == INT_MAX);

    constexpr auto largeHeap = sampleHeap(INT_MAX - 32, 64, 16);
    static_assert(largeHeap.arena + largeHeap.hblkhd == INT_MAX);
} // namespace

extern "C" __attribute__((visibility("default"))) struct mallinfo mallinfo() noexcept {
    using Mallinfo = struct mallinfo;
    using ReadMallinfo = Mallinfo (*)() noexcept;
    static const auto readMallinfo = reinterpret_cast<ReadMallinfo>(dlsym(RTLD_NEXT, "mallinfo"));
    return readMallinfo ? safeMallinfo(readMallinfo()) : Mallinfo{};
}
