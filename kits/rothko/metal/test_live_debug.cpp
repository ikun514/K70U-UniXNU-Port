// SPDX-License-Identifier: MIT
// Linux test. Compile with the header's cache paths redirected to a private
// temporary directory (test_live_debug.py). No access to device paths.
#include <cassert>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
#include <sys/wait.h>
static const char *process = "backboardd";
static const char *getprogname() { return process; }
#define st_mtimespec st_mtim
#include "RothkoLiveDebug.hpp"
using namespace RothkoLiveDebug;

static void config(const char *data) {
    std::ofstream out("new");
    out << data;
    out.close();
    assert(out.good() && rename("new", kConfPath) == 0);
}
static std::string readFile(const char *path) {
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
int main() {
    assert(kConfPath[0] != '/' && kTracePath[0] != '/');
    config("rp_hazard=1\ntrace_frames=3\n");
    std::ofstream(kTracePath) << "previous";
    process = "Preferences";
    assert(!poll(0) && readFile(kTracePath) == "previous" && !beginFrameTrace());
    process = "backboardd";
    assert(poll(0) && state().rp_hazard == 1 && beginFrameTrace());
    assert(!beginFrameTrace());
    logTrace("first");
    endFrameTrace();
    assert(!poll(0) && readFile(kTracePath) == "first\n");
    assert(beginFrameTrace());
    config("trace_frames=99\nrgha_frames=4\n");
    assert(!poll(0) && readFile(kTracePath) == "first\n");
    endFrameTrace();
    assert(poll(0) && readFile(kTracePath).empty());
    assert(state().rp_hazard == -1 && state().trace_frames == 32);
    for (unsigned i = 0; i < 12; ++i) assert(takeConversion());
    assert(!takeConversion());
    assert(parseInt("9999999999999999") == -1 && parseInt("1x") == -1);
    config("trace_frames=0\nrgha_frames=500\n");
    assert(poll(1000000) && !beginFrameTrace());
    std::atomic<unsigned> count{0};
    std::vector<std::thread> writers;
    for (int i = 0; i < 8; ++i)
        writers.emplace_back([&] { while (takeConversion()) ++count; });
    for (auto &thread : writers) thread.join();
    assert(count == 28);
    config("rgha_frames=32\n");
    assert(!poll(1100000) && poll(1500000) && !takeConversion());
    config("");
    assert(poll(0) && state().requested == 0);
    config("trace_frames=2\n");
    assert(!link(kTracePath, "alias") && !poll(0));
    assert(!unlink("alias") && poll(0) && beginFrameTrace());
    endFrameTrace();
    config("restart_bb=1bad\n");
    assert(poll(0));
    config("  restart_bb=1\r\nrp_pipeline=1\n");
    pid_t pid = fork();
    assert(pid != -1);
    if (!pid) { poll(0); _exit(2); }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    assert(readFile(kConfPath) == "  restart_bb=0\r\nrp_pipeline=1\n");
    assert(poll(0) && state().rp_pipeline == 1);
}
