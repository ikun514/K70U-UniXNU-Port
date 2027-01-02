// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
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
    std::atomic<uint64_t> last_poll_us{0};
    std::atomic<int64_t> last_mtime_sec{0};
    std::atomic<int64_t> last_mtime_nsec{0};
    std::atomic<int64_t> last_size{-1};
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
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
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
    int rem = s.trace_frames.load(std::memory_order_relaxed);
    if (rem <= 0) {
        s.trace_active.store(0, std::memory_order_relaxed);
        return false;
    }
    if (s.trace_frames.compare_exchange_strong(rem, rem - 1, std::memory_order_relaxed)) {
        s.trace_active.store(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}

inline void endFrameTrace() {
    state().trace_active.store(0, std::memory_order_relaxed);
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

inline int parseInt(const char *v) {
    if (!v || !*v) return 0;
    int sign = 1;
    if (*v == '-') { sign = -1; ++v; }
    int out = 0;
    while (*v >= '0' && *v <= '9') {
        out = out * 10 + (*v - '0');
        ++v;
    }
    return sign * out;
}

inline void stripRestartAndRewrite(const char *raw, size_t len) {
    char out[1024];
    size_t pos = 0u;
    size_t i = 0u;
    while (i < len && pos + 2u < sizeof(out)) {
        size_t j = i;
        while (j < len && raw[j] != '\n') ++j;
        size_t lineLen = j - i;
        if (!(lineLen >= 12u && std::memcmp(raw + i, "restart_bb=1", 12u) == 0)) {
            const size_t copy = lineLen < (sizeof(out) - pos - 2u) ? lineLen : (sizeof(out) - pos - 2u);
            std::memcpy(out + pos, raw + i, copy);
            pos += copy;
            out[pos++] = '\n';
        }
        i = (j < len) ? (j + 1u) : len;
    }
    const int fd = ::open(kConfPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (pos > 0u) writeAll(fd, out, pos);
        ::close(fd);
    }
}

inline bool poll(uint64_t now_us) {
    auto &s = state();
    if (now_us != 0u) {
        const uint64_t prev = s.last_poll_us.load(std::memory_order_relaxed);
        if (now_us >= prev && (now_us - prev) < 500000ULL) return false;
        s.last_poll_us.store(now_us, std::memory_order_relaxed);
    }
    struct stat st{};
    if (::stat(kConfPath, &st) != 0) return false;
    const int64_t msec = static_cast<int64_t>(st.st_mtimespec.tv_sec);
    const int64_t mnsec = static_cast<int64_t>(st.st_mtimespec.tv_nsec);
    const int64_t sz = static_cast<int64_t>(st.st_size);
    if (now_us != 0u &&
        msec == s.last_mtime_sec.load(std::memory_order_relaxed) &&
        mnsec == s.last_mtime_nsec.load(std::memory_order_relaxed) &&
        sz == s.last_size.load(std::memory_order_relaxed)) {
        return false;
    }
    s.last_mtime_sec.store(msec, std::memory_order_relaxed);
    s.last_mtime_nsec.store(mnsec, std::memory_order_relaxed);
    s.last_size.store(sz, std::memory_order_relaxed);

    const int fd = ::open(kConfPath, O_RDONLY);
    if (fd < 0) return false;
    char buf[1024];
    const ssize_t n = ::read(fd, buf, sizeof(buf) - 1u);
    ::close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';

    bool wantRestart = false;
    int wantTrace = 0;
    char *p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p) break;
        char *lineEnd = p;
        while (*lineEnd && *lineEnd != '\n' && *lineEnd != '\r') ++lineEnd;
        const char saved = *lineEnd;
        *lineEnd = '\0';
        if (*p != '#') {
            char *eq = std::strchr(p, '=');
            if (eq) {
                *eq = '\0';
                const char *k = p;
                const int val = parseInt(eq + 1);
                if (std::strcmp(k, "afbc_priv") == 0) s.afbc_priv.store(val, std::memory_order_relaxed);
                else if (std::strcmp(k, "rp_tib_opt") == 0) s.rp_tib_opt.store(val, std::memory_order_relaxed);
                else if (std::strcmp(k, "rp_hazard") == 0) s.rp_hazard.store(val, std::memory_order_relaxed);
                else if (std::strcmp(k, "rp_pipeline") == 0) s.rp_pipeline.store(val, std::memory_order_relaxed);
                else if (std::strcmp(k, "comp_hazard") == 0) s.comp_hazard.store(val, std::memory_order_relaxed);
                else if (std::strcmp(k, "scanout_split") == 0) s.scanout_split.store(val, std::memory_order_relaxed);
                else if (std::strcmp(k, "no_partial_bbox") == 0) s.no_partial_bbox.store(val, std::memory_order_relaxed);
                else if (std::strcmp(k, "force_full_scissor") == 0) s.force_full_scissor.store(val, std::memory_order_relaxed);
                else if (std::strcmp(k, "trace_frames") == 0) wantTrace = val;
                else if (std::strcmp(k, "restart_bb") == 0 && val == 1) wantRestart = true;
            }
        }
        if (!saved) break;
        p = lineEnd + 1;
    }

    if (wantTrace > 0) {
        if (wantTrace > 32) wantTrace = 32;
        const int tfd = ::open(kTracePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (tfd >= 0) ::close(tfd);
        s.trace_bytes.store(0u, std::memory_order_relaxed);
        s.trace_frames.store(wantTrace, std::memory_order_relaxed);
    }
    if (wantRestart) {
        // Reload raw file to remove restart_bb=1 before exiting.
        const int rfd = ::open(kConfPath, O_RDONLY);
        if (rfd >= 0) {
            char raw[1024];
            const ssize_t rn = ::read(rfd, raw, sizeof(raw));
            ::close(rfd);
            if (rn > 0) stripRestartAndRewrite(raw, static_cast<size_t>(rn));
        }
        ::_exit(0);
    }
    return true;
}

} // namespace RothkoLiveDebug
