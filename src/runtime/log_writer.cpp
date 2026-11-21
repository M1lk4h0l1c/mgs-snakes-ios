// The session log's writer, as the port rules ask (after msr2ds's native/runtime/log.c):
// everything the program writes to stderr - rt::logf, fatal errors, crash reports, and what SDL,
// Dawn or the C runtime print there themselves - goes through a pipe to this thread, which
//   - starts each line with the clock time, "[19:30:05.123] ", before the runtime's own "[  secs tag]",
//     so a log lines up with screen recordings and "at 3:15" in a report,
//   - writes the player's home folder as %USERPROFILE% (Windows) or ~, so the log can be attached
//     as it is,
//   - writes to the file at once (the game's threads only fill the pipe, never wait for the disk),
//   - stops at 10 MB: from there only errors, crash reports and the last line (12 MB: nothing),
//   - passes every line on unchanged to the stderr the program was given (a test's redirection,
//     a terminal, RecompLauncher's capture).
// To wait until everything is written (the last line, a crash handler), a numbered mark line goes
// down the pipe and the writer says when it has got there; the pipe is never asked whether it is
// empty (on Windows a PeekNamedPipe waits behind the writer's pending read: a hang at exit).
#include "log_writer.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "runtime.h"

namespace rt::logw {
namespace {

constexpr size_t kCap = 10u << 20, kHardCap = 12u << 20;
constexpr char kMark = '\x01';

FILE* s_file = nullptr;
int s_pass = -1;     // the stderr there was before, or -1
int s_readFd = -1;
bool s_active = false;
std::mutex s_mu;
std::condition_variable s_cv;
unsigned s_markSeen = 0;
std::atomic<unsigned> s_markNext{0};
size_t s_written = 0;
bool s_capped = false;
std::string s_home;      // the home folder as it appears in paths
std::string s_homeAlt;   // the same with the other slash (Windows)
const char* s_homeName = "~";
std::chrono::steady_clock::time_point s_t0;

int rawWrite(int fd, const char* p, size_t n) {
#ifdef _WIN32
    return _write(fd, p, unsigned(n));
#else
    return int(::write(fd, p, n));
#endif
}

bool ieqAt(const std::string& s, size_t at, const std::string& w) {
    if (at + w.size() > s.size()) return false;
    for (size_t i = 0; i < w.size(); i++) {
        char a = s[at + i], b = w[i];
#ifdef _WIN32
        a = char(tolower(static_cast<unsigned char>(a)));
        b = char(tolower(static_cast<unsigned char>(b)));
#endif
        if (a != b) return false;
    }
    return true;
}

std::string hideHome(const std::string& line) {
    if (s_home.empty()) return line;
    std::string out;
    out.reserve(line.size());
    for (size_t i = 0; i < line.size();) {
        if (ieqAt(line, i, s_home)) {
            out += s_homeName;
            i += s_home.size();
        } else if (!s_homeAlt.empty() && ieqAt(line, i, s_homeAlt)) {
            out += s_homeName;
            i += s_homeAlt.size();
        } else {
            out += line[i++];
        }
    }
    return out;
}

// errors, crash reports and the end still go in past the cap
bool important(const std::string& l) {
    for (const char* w : {"FATAL", "error", "Error", "ERROR", "crash", "exception", "[session", "session]", "guest calls",
                          "host stack", "exit "})
        if (l.find(w) != std::string::npos) return true;
    return false;
}

void writeLine(const std::string& raw) {
    if (s_pass >= 0) {
        rawWrite(s_pass, raw.data(), raw.size());
        rawWrite(s_pass, "\n", 1);
    }
    if (!s_file) return;
    if (s_written >= kHardCap) return;
    if (s_capped && !important(raw)) return;
    const std::string line = hideHome(raw);
    const auto now = std::chrono::system_clock::now();
    const time_t tt = std::chrono::system_clock::to_time_t(now);
    const int ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
    tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &tt);
#else
    localtime_r(&tt, &lt);
#endif
    char stamp[24];
    snprintf(stamp, sizeof stamp, "[%02d:%02d:%02d.%03d] ", lt.tm_hour, lt.tm_min, lt.tm_sec, ms);
    fputs(stamp, s_file);
    fputs(line.c_str(), s_file);
    fputc('\n', s_file);
    s_written += strlen(stamp) + line.size() + 1;
    if (!s_capped && s_written >= kCap) {
        s_capped = true;
        const char* note = "[log] this session's log reached 10 MB: from here only errors, crash reports and the end\n";
        fputs(note, s_file);
        s_written += strlen(note);
    }
    fflush(s_file);
}

void writer() {
    std::string pending;
    char buf[8192];
    for (;;) {
#ifdef _WIN32
        const int n = _read(s_readFd, buf, sizeof buf);
#else
        const int n = int(::read(s_readFd, buf, sizeof buf));
#endif
        if (n <= 0) {
            if (!pending.empty()) writeLine(pending);
            return;
        }
        pending.append(buf, size_t(n));
        size_t start = 0;
        for (size_t nl; (nl = pending.find('\n', start)) != std::string::npos; start = nl + 1) {
            std::string line = pending.substr(start, nl - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty() && line[0] == kMark) {  // a mark: everything before it is written
                const unsigned id = unsigned(strtoul(line.c_str() + 1, nullptr, 10));
                std::lock_guard lk(s_mu);
                if (id > s_markSeen) s_markSeen = id;
                s_cv.notify_all();
                continue;
            }
            writeLine(line);
        }
        pending.erase(0, start);
    }
}

}  // namespace

bool start(const std::string& path) {
    if (s_active) return true;
    s_t0 = std::chrono::steady_clock::now();
#ifdef _WIN32
    if (const char* h = getenv("USERPROFILE"); h && *h) {
        s_home = h;
        s_homeAlt = s_home;
        for (char& c : s_homeAlt) c = c == '\\' ? '/' : c;
        s_homeName = "%USERPROFILE%";
    }
    // the stderr there was (a redirection, a console): its lines pass on there
    const HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN) {
        const int fd = _open_osfhandle(intptr_t(h), _O_BINARY | _O_WRONLY);
        if (fd >= 0) s_pass = _dup(fd);
    }
    int fds[2];
    if (_pipe(fds, 1 << 20, _O_BINARY) != 0) return false;
    // the C stream onto a valid descriptor first (a GUI program may have none), then the pipe on it
    if (!freopen("NUL", "w", stderr)) return false;
    if (_dup2(fds[1], _fileno(stderr)) != 0) return false;
    _close(fds[1]);
    SetStdHandle(STD_ERROR_HANDLE, HANDLE(_get_osfhandle(_fileno(stderr))));
    setvbuf(stderr, nullptr, _IONBF, 0);
#else
    if (const char* h = getenv("HOME"); h && *h && strcmp(h, "/") != 0) s_home = h;
    if (fcntl(2, F_GETFD) != -1) s_pass = dup(2);
    int fds[2];
    if (pipe(fds) != 0) return false;
    if (dup2(fds[1], 2) < 0) return false;
    close(fds[1]);
    setvbuf(stderr, nullptr, _IONBF, 0);
#endif
    s_readFd = fds[0];
    if (!path.empty()) s_file = fopen(path.c_str(), "wb");
    s_active = true;
    std::thread(writer).detach();
    return true;
}

bool active() { return s_active; }

void sync(int timeoutMs) {
    if (!s_active) {
        fflush(stderr);
        return;
    }
    fflush(stderr);
    const unsigned id = ++s_markNext;
    char m[24];
    const int n = snprintf(m, sizeof m, "%c%u\n", kMark, id);
    rawWrite(2, m, size_t(n));
    std::unique_lock lk(s_mu);
    s_cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return s_markSeen >= id; });
}

void finish(int code) {
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_t0).count();
    const int h = int(secs) / 3600, m = int(secs) / 60 % 60, s = int(secs) % 60;
    logf("session", "exit %d after %d:%02d:%02d", code, h, m, s);
    sync();
}

}  // namespace rt::logw
