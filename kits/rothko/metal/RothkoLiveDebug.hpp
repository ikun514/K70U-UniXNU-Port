// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <stdlib.h>
#include "RothkoMaliCsfABI.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

// Live config & render-pass trace helper for backboardd USB SSH debugging.
// Zero exceptions, bounded file sizes, polls stat() at most once every 500 ms.
namespace RothkoLiveDebug {

inline constexpr const char *kConfPath  = "/private/var/mobile/Library/Caches/com.apple.backboardd/nmv2.conf";
inline constexpr const char *kTracePath = "/private/var/mobile/Library/Caches/com.apple.backboardd/nmv2-trace.log";
inline constexpr const char *kErrPath   = "/private/var/mobile/Library/Caches/com.apple.backboardd/nmv2-err.log";
inline constexpr uint32_t kMaxTraceBytes = 512u * 1024u;
inline constexpr uint32_t kMaxErrBytes   = 64u * 1024u;

struct State {
    std::atomic<int> afbc_priv{-1};
    std::atomic<int> rp_tib_opt{-1};
    std::atomic<int> rp_hazard{-1};
    std::atomic<int> rp_pipeline{-1};
    std::atomic<int> comp_hazard{-1};
    std::atomic<int> scanout_split{-1};
    std::atomic<int> no_partial_bbox{0};
    std::atomic<int> force_full_scissor{0};
    std::atomic<int> trace_frames{0};
    std::atomic<int> trace_active{0};
    std::atomic<uint32_t> trace_bytes{0};
    std::atomic<uint32_t> err_bytes{0};
    std::atomic<unsigned> startup{ROTHKO_MALI_RGHA_STARTUP};
    std::atomic<unsigned> extra{ROTHKO_MALI_RGHA_EXTRA};
    std::atomic<unsigned> requested{0};
    std::atomic_flag polling = ATOMIC_FLAG_INIT;
    uint64_t last_poll_us = 0;
    struct stat previous{};
};

inline State &state() {
    static State s{};
    return s;
}

inline void writeAll(int fd, const char *buf, size_t len) {
    while (len > 0u) {
        const ssize_t n = ::write(fd, buf, len);
        if (n <= 0) break;
        buf += n;
        len -= static_cast<size_t>(n);
    }
}

inline void appendLine(const char *path, std::atomic<uint32_t> &counter, uint32_t cap, const char *msg) {
    if (!msg || !msg[0]) return;
    const uint32_t cur = counter.load(std::memory_order_relaxed);
    if (cur >= cap) return;
    const size_t len = std::strlen(msg);
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK, 0644);
    if (fd < 0) return;
    struct stat st{};
    if (::fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid() ||
        st.st_nlink != 1 || st.st_size < 0 || uint64_t(st.st_size) + len + 1 > cap) {
        ::close(fd);
        return;
    }
    writeAll(fd, msg, len);
    if (len == 0u || msg[len - 1u] != '\n') writeAll(fd, "\n", 1u);
    ::close(fd);
    counter.fetch_add(static_cast<uint32_t>(len + 1u), std::memory_order_relaxed);
}

inline void logErr(const char *tag, const char *name, const char *err) {
    char buf[384];
    std::snprintf(buf, sizeof(buf), "[ERR] %s %s: %s\n",
                  tag ? tag : "?", name ? name : "?", err ? err : "?");
    appendLine(kErrPath, state().err_bytes, kMaxErrBytes, buf);
}

inline void logTrace(const char *msg) {
    if (state().trace_active.load(std::memory_order_relaxed) <= 0) return;
    appendLine(kTracePath, state().trace_bytes, kMaxTraceBytes, msg);
}

inline bool beginFrameTrace() {
    auto &s = state();
    if (s.trace_frames.load(std::memory_order_relaxed) <= 0 ||
        s.polling.test_and_set(std::memory_order_acquire)) return false;
    const bool active = !s.trace_active.load(std::memory_order_acquire) &&
        s.trace_frames.load(std::memory_order_relaxed) > 0;
    if (active) {
        s.trace_frames.fetch_sub(1, std::memory_order_relaxed);
        s.trace_active.store(1, std::memory_order_relaxed);
    }
    s.polling.clear(std::memory_order_release);
    return active;
}

inline void endFrameTrace() {
    state().trace_active.store(0, std::memory_order_release);
}

inline int afbcOverride() {
    return state().afbc_priv.load(std::memory_order_relaxed);
}

inline int noPartialBbox() {
    return state().no_partial_bbox.load(std::memory_order_relaxed);
}

inline int forceFullScissor() {
    return state().force_full_scissor.load(std::memory_order_relaxed);
}

inline bool take(std::atomic<unsigned> &remaining) {
    auto n = remaining.load(std::memory_order_relaxed);
    while (n && !remaining.compare_exchange_weak(n, n - 1, std::memory_order_relaxed)) {}
    return n != 0;
}

// Eight automatic probes followed only by explicitly requested conversions.
// Editing the config cannot reset the process lifetime limit.
inline bool takeConversion() {
    auto &s = state();
    if (take(s.startup)) return true;
    return take(s.requested) && take(s.extra);
}

inline int parseInt(const char *v) {
    if (!v || !*v) return -1;
    int out = 0;
    while (*v >= '0' && *v <= '9') {
        out = out * 10 + (*v++ - '0');
        if (out > 1024) return -1;
    }
    while (*v == ' ' || *v == '\t') ++v;
    return *v ? -1 : out;
}

inline bool regular(const struct stat &st) {
    return S_ISREG(st.st_mode) && st.st_uid == ::geteuid() && st.st_nlink == 1;
}

inline bool displayServer() {
    const char *prog = ::getprogname();
    return prog && std::strcmp(prog, "backboardd") == 0;
}

inline bool poll(uint64_t now_us) {
    // Any process can load the plugin, including one that never renders.
    // Only the display server may consume requests or truncate its trace.
    if (!displayServer()) return false;
    auto &s = state();
    if (s.polling.test_and_set(std::memory_order_acquire)) return false;
    struct Done {
        State &s;
        ~Done() { s.polling.clear(std::memory_order_release); }
    } done{s};
    if (now_us) {
        const uint64_t prev = s.last_poll_us;
        if (now_us >= prev && now_us - prev < 500000ULL) return false;
        s.last_poll_us = now_us;
    }
    struct stat st{};
    if (::stat(kConfPath, &st) || !regular(st) || st.st_size < 0 || st.st_size >= 1024) return false;
    const auto sec = st.st_mtimespec.tv_sec;
    const auto ns = st.st_mtimespec.tv_nsec;
    auto same = [&](const struct stat &v) {
        return regular(v) && v.st_dev == st.st_dev && v.st_ino == st.st_ino &&
            v.st_size == st.st_size && v.st_mtimespec.tv_sec == sec && v.st_mtimespec.tv_nsec == ns;
    };
    if (same(s.previous)) return false;
    const int fd = ::open(kConfPath, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    char buf[1024];
    const ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    struct stat after{};
    const bool ok = n == st.st_size && !::fstat(fd, &after) && same(after);
    ::close(fd);
    if (!ok || std::memchr(buf, 0, size_t(n))) return false;
    buf[n] = '\0';

    int wantTrace = 0, wantExtra = 0;
    // Configuration is a snapshot. Empty config cancels unspent requests.
    int afbc = -1, tib = -1, hazard = -1, pipe = -1, comp = -1, split = -1;
    int bbox = 0, scissor = 0;
    off_t restart = -1;
    for (char *p = buf; *p;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p) break;
        char *k = p;
        while (*p && *p != '\n' && *p != '\r') ++p;
        if (*p) *p++ = '\0';
        if (*k == '#') continue;
        if (!std::strcmp(k, "restart_bb=1")) {
            if (restart >= 0) return false;
            restart = k - buf + 11;
            continue;
        }
        char *eq = std::strchr(k, '=');
        if (!eq) continue;
        *eq++ = '\0';
        const int val = parseInt(eq);
        if (val < 0) continue;
        if (!std::strcmp(k, "trace_frames")) wantTrace = val;
        else if (!std::strcmp(k, "rgha_frames")) wantExtra = val;
        else if (val > 1) continue;
        else if (!std::strcmp(k, "afbc_priv")) afbc = val;
        else if (!std::strcmp(k, "rp_tib_opt")) tib = val;
        else if (!std::strcmp(k, "rp_hazard")) hazard = val;
        else if (!std::strcmp(k, "rp_pipeline")) pipe = val;
        else if (!std::strcmp(k, "comp_hazard")) comp = val;
        else if (!std::strcmp(k, "scanout_split")) split = val;
        else if (!std::strcmp(k, "no_partial_bbox")) bbox = val;
        else if (!std::strcmp(k, "force_full_scissor")) scissor = val;
    }
    if (restart >= 0) {
        // Consume only the digit on the same file. Never exit on failure.
        const int w = ::open(kConfPath, O_WRONLY | O_NOFOLLOW | O_NONBLOCK);
        if (w < 0) return false;
        const bool consumed = !::fstat(w, &after) && same(after) && ::pwrite(w, "0", 1, restart) == 1;
        if (::close(w) == 0 && consumed) ::_exit(0);
        return false;
    }
    if (wantTrace > 0) {
        if (s.trace_active.load(std::memory_order_acquire)) return false;
        const int tfd = ::open(kTracePath, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0644);
        if (tfd < 0) return false;
        const bool reset = !::fstat(tfd, &after) && regular(after) && ::ftruncate(tfd, 0) == 0;
        ::close(tfd);
        if (!reset) return false;
        s.trace_bytes.store(0u, std::memory_order_relaxed);
    }
    s.afbc_priv = afbc;
    s.rp_tib_opt = tib;
    s.rp_hazard = hazard;
    s.rp_pipeline = pipe;
    s.comp_hazard = comp;
    s.scanout_split = split;
    s.no_partial_bbox = bbox;
    s.force_full_scissor = scissor;
    s.requested = unsigned(wantExtra) > ROTHKO_MALI_RGHA_EXTRA ? ROTHKO_MALI_RGHA_EXTRA : unsigned(wantExtra);
    s.trace_frames = wantTrace > 32 ? 32 : wantTrace;
    s.previous = st;
    return true;
}

} // namespace RothkoLiveDebug
