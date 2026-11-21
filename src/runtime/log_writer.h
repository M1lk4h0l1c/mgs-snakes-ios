#pragma once
// The session log's writer (log_writer.cpp): everything written to stderr goes through a pipe to a
// thread that stamps each line with the clock time, hides the home folder, caps the file at 10 MB
// and passes the plain lines on to the stderr the program was given.
#include <string>

namespace rt::logw {

// Starts it: stderr (fd 2, the C stream and the Win32 handle) becomes the pipe's write end; the
// lines go to `path` (none when empty) and, unchanged, to the stderr there was before (if any).
bool start(const std::string& path);
bool active();
// Waits (at most timeoutMs) until everything written to stderr so far is in the file: a numbered
// mark line goes down the pipe and the writer says when it got there. Safe in a crash handler.
void sync(int timeoutMs = 2000);
// The last line (code, the session's length), then sync: a log without it ended in a crash or a
// killed process.
void finish(int code);

}  // namespace rt::logw
