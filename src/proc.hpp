#pragma once
// Subprocess capture for connector commands (lark-cli / curl).
//
// Runs `cmd /c <cmdline>` (PATH + npm-shim resolution), captures stdout and
// stderr separately, and enforces a hard timeout. The child runs inside a Job
// object with KILL_ON_JOB_CLOSE, so a timeout kills the WHOLE process tree —
// terminating bare cmd.exe would orphan curl/node children that keep the pipe
// write ends open and deadlock the readers.
#include <string>

namespace app {

struct proc_result {
	int exit_code = -1;
	::std::string out;   // child stdout (the payload, e.g. JSON)
	::std::string err;   // child stderr (diagnostics for error reporting)
	bool timed_out = false;
	bool spawn_failed = false;
};

auto run_capture(::std::string const& cmdline, int timeout_ms = 30000) -> proc_result;

}  // namespace app
