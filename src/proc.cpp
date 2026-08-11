#include "proc.hpp"

#include <thread>
#include <utility>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace app {

namespace {

auto widen(::std::string const& s) -> ::std::wstring {
	if (s.empty()) return {};
	auto const n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
	                                   nullptr, 0);
	::std::wstring w(static_cast<::std::size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
	return w;
}

void drain(HANDLE const h, ::std::string& dst) {
	char buf[4096];
	DWORD n = 0;
	while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n) dst.append(buf, n);
}

// 合法 UTF-8？（用来判断要不要按 ANSI 代码页翻译）
auto is_utf8(::std::string_view const s) -> bool {
	for (::std::size_t i = 0; i < s.size();) {
		auto const c = static_cast<unsigned char>(s[i]);
		int len = 0;
		if (c < 0x80) len = 1;
		else if ((c & 0xE0) == 0xC0) len = 2;
		else if ((c & 0xF0) == 0xE0) len = 3;
		else if ((c & 0xF8) == 0xF0) len = 4;
		else return false;
		if (i + static_cast<::std::size_t>(len) > s.size()) return false;
		for (int k = 1; k < len; k++)
			if ((static_cast<unsigned char>(s[i + static_cast<::std::size_t>(k)]) & 0xC0) != 0x80)
				return false;
		i += static_cast<::std::size_t>(len);
	}
	return true;
}

}  // namespace

// cmd.exe 自己的报错（「'x' 不是内部或外部命令」之类）走的是**本机 ANSI 代码页**
// ——这台机器上是 936/GBK。原样塞进 JSON 再送到界面上就是一坨方块，用户完全
// 看不出发生了什么（v2.11 排「飞书拉不到」时就被这个坑住了两次）。
// 已经是合法 UTF-8 的（lark-cli 自己的输出）原样返回，不合法的才按 ANSI 翻一遍。
auto to_utf8(::std::string const& s) -> ::std::string {
	if (s.empty() || is_utf8(s)) return s;
	auto const n = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()),
	                                   nullptr, 0);
	if (n <= 0) return s;
	::std::wstring w(static_cast<::std::size_t>(n), L'\0');
	MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
	auto const m = WideCharToMultiByte(CP_UTF8, 0, w.data(), n, nullptr, 0, nullptr, nullptr);
	if (m <= 0) return s;
	::std::string out(static_cast<::std::size_t>(m), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), n, out.data(), m, nullptr, nullptr);
	return out;
}

auto run_capture(::std::string const& cmdline, int const timeout_ms) -> proc_result {
	proc_result res;

	SECURITY_ATTRIBUTES sa{};
	sa.nLength = sizeof sa;
	sa.bInheritHandle = TRUE;

	HANDLE out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr;
	if (!CreatePipe(&out_r, &out_w, &sa, 0) || !CreatePipe(&err_r, &err_w, &sa, 0)) {
		res.spawn_failed = true;
		res.err = "CreatePipe 失败";
		return res;
	}
	SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

	// the job guarantees the whole child tree dies with us / on timeout
	auto const job = CreateJobObjectW(nullptr, nullptr);
	if (job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
		lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
	}

	STARTUPINFOW si{};
	si.cb = sizeof si;
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdOutput = out_w;
	si.hStdError = err_w;
	si.hStdInput = nullptr;

	PROCESS_INFORMATION pi{};
	auto wcmd = widen("cmd /c " + cmdline);  // CreateProcessW needs a mutable buffer
	auto const ok =
	    CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE,
	                   CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
	CloseHandle(out_w);  // parent must drop its write ends or readers never see EOF
	CloseHandle(err_w);
	if (!ok) {
		res.spawn_failed = true;
		res.err = "CreateProcess 失败: " + ::std::to_string(GetLastError());
		CloseHandle(out_r);
		CloseHandle(err_r);
		if (job) CloseHandle(job);
		return res;
	}
	if (job) AssignProcessToJobObject(job, pi.hProcess);
	ResumeThread(pi.hThread);

	::std::thread t_out(drain, out_r, ::std::ref(res.out));
	::std::thread t_err(drain, err_r, ::std::ref(res.err));

	auto const wait = WaitForSingleObject(pi.hProcess, static_cast<DWORD>(timeout_ms));
	if (wait == WAIT_TIMEOUT) {
		res.timed_out = true;
		if (job) TerminateJobObject(job, 124);
		else TerminateProcess(pi.hProcess, 124);
		WaitForSingleObject(pi.hProcess, 5000);
	}
	t_out.join();
	t_err.join();
	// cmd/系统的报错是 ANSI 代码页的，翻成 UTF-8 才不会在界面上变成方块
	res.out = to_utf8(res.out);
	res.err = to_utf8(res.err);

	DWORD code = 0;
	GetExitCodeProcess(pi.hProcess, &code);
	res.exit_code = static_cast<int>(code);

	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	CloseHandle(out_r);
	CloseHandle(err_r);
	if (job) CloseHandle(job);
	return res;
}

}  // namespace app
