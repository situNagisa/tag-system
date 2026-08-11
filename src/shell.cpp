// taglens_shell —— 方案 A：WebView2 双视图原生壳。
//
// 一个 win32 窗口装两个 CoreWebView2Controller：
//   主视图 = taglens 的 web UI（http://127.0.0.1:<port>），铺满整个客户区；
//   预览视图 = 顶层浏览上下文（X-Frame-Options / SameSite / frame-buster 三层墙
//     全不适用），**盖在主视图的内容区矩形上**——矩形由 web UI 量好实时发来，
//     所以选中链接条目就是"直接在中间打开"，不存在第二个栏、也没有卡片仪式。
//
// WebMessage 协议（web -> host，postMessage 一个对象；rect 单位=物理像素，
// 相对窗口客户区，web 侧已乘 devicePixelRatio）：
//   { op:"preview",      url, rect:{x,y,w,h} }   显示并导航（仅 http/https）
//   { op:"preview.rect", rect:{x,y,w,h} }        只更新矩形（选中项没变、布局变了）
//   { op:"preview.reload" }                       重载预览当前页
//   { op:"preview.close" }                        收起并回 about:blank
//   { op:"caption", h, holes:[{x,y,w,h}] }      自绘标题栏：顶部 h 像素当标题栏
//                                               （可拖动/双击最大化），holes 里
//                                               是有控件的地方，那几块照常点
//   { op:"win.min" | "win.max" | "win.close" }  窗口按钮
// host -> web（main 视图 PostWebMessageAsJson）：
//   { ev:"pvnav", ok:bool, err:int }              预览导航结果（失败时 web 弹 toast）
//   { ev:"extlink", scheme, kind }                预览里的非 http 导航被转给系统了
//                                                 （kind="bind_device" = 飞书设备可信授权）
//
// 登录态注记：WebView2 有自己的用户数据目录（.webview2/），和日常 Edge 的
// profile 天然隔离 —— 首次预览需要在预览里登录一次，之后持久。
//
// MinGW 注记：官方 WebView2.h 直接可编（g++16 实测）；__uuidof 不可用，
// 用到的 IID 从头文件抄成常量；WebView2Loader.dll 运行时 LoadLibrary，
// 不需要 MSVC 的 .lib。
//
// 白屏防御（实测教训）：预览控制器创建时就给**真实 bounds**（隐藏但别零尺寸，
// 零尺寸会让渲染器休眠，之后再显示可能一直白）；两个视图都把默认背景色设成
// 主题深色（Controller2，QI 失败就算了）；预览挂 NavigationCompleted 日志 +
// 回报 web，加载失败不再是干瞪眼。
//
// 构建：build_shell.cmd（flags 同 build.cmd，另加 -mwindows -municode）。

#include <winsock2.h>   // 必须在 windows.h 前
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>   // GET_X_LPARAM（NCHITTEST 用）

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "../third_party/webview2/WebView2.h"
#include "json.hpp"

// ---------------------------------------------------------------- 小工具

static FILE* g_log = nullptr;

static void logf(char const* fmt, ...) {
	if (!g_log) return;
	va_list ap;
	va_start(ap, fmt);
	std::vfprintf(g_log, fmt, ap);
	va_end(ap);
	std::fputc('\n', g_log);
	std::fflush(g_log);
}

static auto widen(std::string_view const s) -> std::wstring {
	if (s.empty()) return {};
	int const n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	std::wstring w(n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
	return w;
}

static auto narrow(std::wstring_view const w) -> std::string {
	if (w.empty()) return {};
	int const n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s(n, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
	return s;
}

// 用到的 IID（照抄 third_party/webview2/WebView2.h 的 MIDL_INTERFACE）
static IID const IID_EnvCompleted =
    {0x4e8a3389, 0xc9d8, 0x4bd2, {0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d}};
static IID const IID_CtlCompleted =
    {0x6c4819f3, 0xc9b7, 0x4260, {0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c}};
static IID const IID_MsgReceived =
    {0x57213f19, 0x00e6, 0x49fa, {0x8e, 0x07, 0x89, 0x8e, 0xa0, 0x1e, 0xcb, 0xd2}};
static IID const IID_NavCompleted =
    {0xd33a35bf, 0x1c49, 0x4f98, {0x93, 0xab, 0x00, 0x6e, 0x05, 0x33, 0xfe, 0x1c}};
static IID const IID_NavStarting =
    {0x9adbe429, 0xf36d, 0x432b, {0x9d, 0xdc, 0xf8, 0x88, 0x1f, 0xbd, 0x76, 0xe3}};
static IID const IID_NewWindow =
    {0xd4c185fe, 0xc81c, 0x4989, {0x97, 0xaf, 0x2d, 0x3f, 0xa7, 0xab, 0x56, 0x51}};
static IID const IID_PermReq =
    {0x15e1c6a3, 0xc72a, 0x4df3, {0x91, 0xd7, 0xd0, 0x97, 0xfb, 0xec, 0x6b, 0xfd}};
static IID const IID_Controller2 =
    {0xc979903e, 0xd4ca, 0x4228, {0x92, 0xeb, 0x47, 0xee, 0x3f, 0xa9, 0x6e, 0xab}};

// COM 回调模板：引用计数 + QI(IUnknown|自身) + Invoke 转发到 std::function。
// 生命周期由 WebView2 持有的引用管理（new 出来，Release 到 0 自灭）。
template <class Iface, IID const& TheIID, class... Args>
struct Cb final : Iface {
	std::function<void(Args...)> fn;
	LONG rc = 1;
	explicit Cb(decltype(fn) f) : fn(std::move(f)) {}
	ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&rc); }
	ULONG STDMETHODCALLTYPE Release() override {
		LONG const n = InterlockedDecrement(&rc);
		if (!n) delete this;
		return n;
	}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
		if (!out) return E_POINTER;
		if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, TheIID)) {
			*out = this;
			AddRef();
			return S_OK;
		}
		*out = nullptr;
		return E_NOINTERFACE;
	}
	HRESULT STDMETHODCALLTYPE Invoke(Args... a) override {
		fn(a...);
		return S_OK;
	}
};

using EnvHandler = Cb<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
                      IID_EnvCompleted, HRESULT, ICoreWebView2Environment*>;
using CtlHandler = Cb<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                      IID_CtlCompleted, HRESULT, ICoreWebView2Controller*>;
using MsgHandler = Cb<ICoreWebView2WebMessageReceivedEventHandler,
                      IID_MsgReceived, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>;
using NavHandler = Cb<ICoreWebView2NavigationCompletedEventHandler,
                      IID_NavCompleted, ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*>;
using NavStartHandler = Cb<ICoreWebView2NavigationStartingEventHandler,
                           IID_NavStarting, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*>;
using NewWinHandler = Cb<ICoreWebView2NewWindowRequestedEventHandler,
                         IID_NewWindow, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>;
using PermHandler = Cb<ICoreWebView2PermissionRequestedEventHandler,
                       IID_PermReq, ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs*>;

// ---------------------------------------------------------------- 应用状态

struct App {
	HWND hwnd = nullptr;
	ICoreWebView2Environment* env = nullptr;
	ICoreWebView2Controller* mainCtl = nullptr;
	ICoreWebView2Controller* pvCtl = nullptr;
	ICoreWebView2* mainWv = nullptr;
	ICoreWebView2* pvWv = nullptr;
	HWND mainChild = nullptr;  // 诊断：main 控制器在 hwnd 下的直接子窗
	HWND pvChild = nullptr;    // 诊断：preview 控制器在 hwnd 下的直接子窗
	bool pvVisible = false;
	RECT pvRect{0, 0, 0, 0};   // web 发来的内容区矩形（物理 px，客户区坐标）
	int port = 8787;
	std::wstring root;
	std::wstring cfgPath;
	std::wstring pvtestUrl;    // --pvtest <url>：起来后自动盖一次预览（诊断用）
	int capH = 0;              // 自绘标题栏高度（物理 px）；0 = 还没上报
	std::vector<RECT> capHoles;  // 标题栏里"有控件"的矩形，这些地方不当标题栏
};

static App g;

// 确定性找出某控制器在 hwnd 下的直接子窗：临时把 bounds 设成独特尺寸，
// 按 GetWindowRect 匹配（put_Bounds 同步落到 SetWindowPos），找到后由调用方恢复布局。
static auto findCtlChild(ICoreWebView2Controller* ctl) -> HWND {
	if (!ctl) return nullptr;
	RECT probe{0, 0, 123, 97};   // 不会与正常布局撞车的怪尺寸
	ctl->put_Bounds(probe);
	HWND found = nullptr;
	for (HWND c = GetWindow(g.hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
		RECT r{};
		GetWindowRect(c, &r);
		if (r.right - r.left == 123 && r.bottom - r.top == 97) {
			found = c;
			break;
		}
	}
	return found;
}

static void dumpZ(char const* tag) {
	int i = 0;
	for (HWND c = GetWindow(g.hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT), i++) {
		wchar_t cls[64] = L"";
		GetClassNameW(c, cls, 64);
		RECT r{};
		GetWindowRect(c, &r);
		char const* who = c == g.mainChild ? "MAIN" : c == g.pvChild ? "PREVIEW" : "?";
		logf("z[%s] top+%d %s hwnd=%p cls=%s rect=%ld,%ld %ldx%ld vis=%d", tag, i, who, (void*)c,
		     narrow(cls).c_str(), r.left, r.top, r.right - r.left, r.bottom - r.top,
		     (int)IsWindowVisible(c));
	}
}

static void setDarkBg(ICoreWebView2Controller* ctl) {
	// 默认背景 = 主题深色（--bg #1f1e1b），加载中不再白闪；老 runtime 没有就算了
	ICoreWebView2Controller2* c2 = nullptr;
	if (ctl && SUCCEEDED(ctl->QueryInterface(IID_Controller2, (void**)&c2)) && c2) {
		c2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{0xFF, 0x1F, 0x1E, 0x1B});
		c2->Release();
	}
}

static void layout() {
	if (!g.hwnd) return;
	RECT rc;
	GetClientRect(g.hwnd, &rc);
	int const W = rc.right, H = rc.bottom;
	if (W <= 0 || H <= 0) return;
	if (g.mainCtl) g.mainCtl->put_Bounds({0, 0, W, H});
	if (!g.pvCtl) return;
	if (g.pvVisible) {
		// 用 web 发来的矩形，clamp 进客户区（窗口刚缩放、web 还没来得及重发时兜底）
		RECT r = g.pvRect;
		if (r.left < 0) r.left = 0;
		if (r.top < 0) r.top = 0;
		if (r.right > W) r.right = W;
		if (r.bottom > H) r.bottom = H;
		if (r.right > r.left && r.bottom > r.top) g.pvCtl->put_Bounds(r);
		// 关键：两个 controller 是同级子窗，预览必须显式压到 Z 序顶端——
		// 后创建 ≠ 在上层（实测 preview 的子窗排在 main 下面，盖不出来）
		if (g.pvChild)
			SetWindowPos(g.pvChild, HWND_TOP, 0, 0, 0, 0,
			             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	} else {
		// 隐藏时也保持真实尺寸——零尺寸会让渲染器休眠，再显示就白屏（坑 O）
		g.pvCtl->put_Bounds({0, 0, W, H});
	}
}

// ---------------------------------------------------------------- 配置

static void loadCfg(int* x, int* y, int* w, int* h, bool* maximized) {
	FILE* f = _wfopen(g.cfgPath.c_str(), L"rb");
	if (!f) return;
	std::string text;
	char buf[512];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
	fclose(f);
	try {
		auto const v = tj::value::parse(text);
		if (v.num("w", 0) >= 640 && v.num("h", 0) >= 480) {
			*x = (int)v.num("x", *x);
			*y = (int)v.num("y", *y);
			*w = (int)v.num("w", *w);
			*h = (int)v.num("h", *h);
		}
		*maximized = v.boolean("max", false);
	} catch (...) { /* 配置坏了就用默认 */ }
}

static void saveCfg() {
	WINDOWPLACEMENT wp{sizeof wp};
	if (!GetWindowPlacement(g.hwnd, &wp)) return;
	RECT const& r = wp.rcNormalPosition;
	tj::value v = tj::value::obj();
	v.set("x", (int)r.left).set("y", (int)r.top);
	v.set("w", (int)(r.right - r.left)).set("h", (int)(r.bottom - r.top));
	v.set("max", wp.showCmd == SW_SHOWMAXIMIZED);
	FILE* f = _wfopen(g.cfgPath.c_str(), L"wb");
	if (!f) return;
	auto const s = v.dump();
	fwrite(s.data(), 1, s.size(), f);
	fclose(f);
}

// ---------------------------------------------------------------- server 拉起

static auto portOpen(int const port) -> bool {
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET) return false;
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons((u_short)port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bool const ok = connect(s, (sockaddr*)&a, sizeof a) == 0;
	closesocket(s);
	return ok;
}

static void ensureServer() {
	if (portOpen(g.port)) {
		logf("server: already listening on %d", g.port);
		return;
	}
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	std::wstring dir(exe);
	dir.resize(dir.find_last_of(L'\\'));
	std::wstring server = dir + L"\\taglens_server.exe";
	if (GetFileAttributesW(server.c_str()) == INVALID_FILE_ATTRIBUTES)
		server = g.root + L"\\build\\taglens_server.exe";
	std::wstring cmd = L"\"" + server + L"\" --port " + std::to_wstring(g.port) +
	                   L" --db taglens_data.json --web web";
	STARTUPINFOW si{sizeof si};
	PROCESS_INFORMATION pi{};
	// server 独立存活（不进 Job）：关壳不关服
	if (CreateProcessW(server.c_str(), cmd.data(), nullptr, nullptr, FALSE,
	                   CREATE_NO_WINDOW, nullptr, g.root.c_str(), &si, &pi)) {
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		logf("server: spawned %s", narrow(server).c_str());
	} else {
		logf("server: spawn FAILED (%lu) %s", GetLastError(), narrow(server).c_str());
	}
	for (int i = 0; i < 50 && !portOpen(g.port); i++) Sleep(200);
	logf("server: port %d %s", g.port, portOpen(g.port) ? "up" : "STILL DOWN");
}

// ---------------------------------------------------------------- WebMessage

static auto rectFrom(tj::value const& v) -> RECT {
	auto const r = v.get("rect");
	int const x = (int)r.num("x", 0), y = (int)r.num("y", 0);
	int const w = (int)r.num("w", 0), h = (int)r.num("h", 0);
	return {x, y, x + w, y + h};
}

static void onWebMessage(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) {
	LPWSTR wjson = nullptr;
	if (FAILED(a->get_WebMessageAsJson(&wjson)) || !wjson) return;
	std::string const text = narrow(wjson);
	CoTaskMemFree(wjson);
	try {
		auto const v = tj::value::parse(text);
		auto const op = v.str("op");
		if (op == "preview") {
			auto const url = v.str("url");
			bool const http = url.starts_with("https://") || url.starts_with("http://");
			if (!http || !g.pvCtl || !g.pvWv) {
				logf("msg: preview rejected (%s)", url.c_str());
				return;
			}
			g.pvRect = rectFrom(v);
			logf("msg: preview %s rect=%ld,%ld %ldx%ld", url.c_str(), g.pvRect.left, g.pvRect.top,
			     g.pvRect.right - g.pvRect.left, g.pvRect.bottom - g.pvRect.top);
			g.pvVisible = true;
			// 保险：创建时没抓到子窗 HWND 就再试一次（拿不到就提不了 Z 序）
			if (!g.pvChild) g.pvChild = findCtlChild(g.pvCtl);
			layout();
			g.pvCtl->put_IsVisible(TRUE);
			g.pvCtl->NotifyParentWindowPositionChanged();  // 顺手踢一脚重绘
			g.pvWv->Navigate(widen(url).c_str());
			dumpZ("preview");
		} else if (op == "preview.rect") {
			g.pvRect = rectFrom(v);
			if (g.pvVisible) layout();
		} else if (op == "preview.reload") {
			logf("msg: preview.reload");
			if (g.pvWv && g.pvVisible) g.pvWv->Reload();
		} else if (op == "preview.veil") {
			// 菜单/对话框要弹在预览上面：预览临时隐身（不导航、页面状态还在）
			if (g.pvCtl && g.pvVisible) g.pvCtl->put_IsVisible(FALSE);
		} else if (op == "preview.unveil") {
			if (g.pvCtl && g.pvVisible) {
				g.pvCtl->put_IsVisible(TRUE);
				if (g.pvChild)
					SetWindowPos(g.pvChild, HWND_TOP, 0, 0, 0, 0,
					             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			}
		} else if (op == "preview.close") {
			logf("msg: preview.close");
			if (g.pvVisible) {
				g.pvVisible = false;
				g.pvCtl->put_IsVisible(FALSE);
				layout();
			}
			if (g.pvWv) g.pvWv->Navigate(L"about:blank");  // 停掉声音/播放
		} else if (op == "caption") {
			// web 每次布局后上报：顶栏多高、哪几块上面有控件（那几块不算标题栏）
			g.capH = static_cast<int>(v.num("h", 0));
			g.capHoles.clear();
			for (auto&& r : v.get("holes").items()) {
				auto const x = static_cast<LONG>(r.num("x", 0));
				auto const y = static_cast<LONG>(r.num("y", 0));
				g.capHoles.push_back({x, y, x + static_cast<LONG>(r.num("w", 0)),
				                      y + static_cast<LONG>(r.num("h", 0))});
			}
		} else if (op == "win.min") {
			ShowWindow(g.hwnd, SW_MINIMIZE);
		} else if (op == "win.max") {
			ShowWindow(g.hwnd, IsZoomed(g.hwnd) ? SW_RESTORE : SW_MAXIMIZE);
		} else if (op == "win.close") {
			PostMessageW(g.hwnd, WM_CLOSE, 0, 0);
		} else {
			logf("msg: unknown op %s", op.c_str());
		}
	} catch (...) {
		logf("msg: bad json: %s", text.c_str());
	}
}

// 协议处理进程（如 Feishu.exe）从注册表 HKCR\<scheme>\shell\open\command 解析
static auto schemeHandlerExe(::std::wstring const& scheme) -> ::std::wstring {
	HKEY k = nullptr;
	auto const path = scheme + L"\\shell\\open\\command";
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS)
		return L"";
	wchar_t buf[1024] = L"";
	DWORD n = sizeof buf;
	DWORD type = 0;
	auto const ok = RegQueryValueExW(k, nullptr, nullptr, &type,
	                                 reinterpret_cast<LPBYTE>(buf), &n) == ERROR_SUCCESS;
	RegCloseKey(k);
	if (!ok) return L"";
	// 命令形如 "C:\...\Feishu.exe" -- --open-url="%1" —— 取引号里的 exe
	::std::wstring cmd = buf;
	if (cmd.size() > 1 && cmd[0] == L'"') {
		auto const end = cmd.find(L'"', 1);
		if (end != cmd.npos) return cmd.substr(1, end - 1);
	}
	auto const sp = cmd.find(L' ');
	return sp == cmd.npos ? cmd : cmd.substr(0, sp);
}

// 深链转发后把处理进程的窗口带到前台：客户端的确认/授权弹窗常因为没有前台
// 权限而藏在后面（服务进程拉起时用户完全看不到=「点了没反应」）。壳是用户
// 正在点击的前台应用，有资格转移前台。
// 标题栏跟界面一个色（照 CC desktop）：那条系统白条在深色 UI 上面特别扎眼。
// 走 DWM 的属性而不是自绘无边框窗口——自绘要自己接管拖动/双击最大化/贴边分屏/
// 高对比度，代价远大于收益；DWM 这条 Win11 22000+ 原生支持，一次设置永久生效。
// （拿不到就静默降级成系统默认，老系统上不会崩。）
static void darkFrame(HWND h) {
	auto* const dwm = LoadLibraryW(L"dwmapi.dll");
	if (!dwm) return;
	using SetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
	auto const setAttr = (SetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
	if (!setAttr) return;
	BOOL const dark = TRUE;
	setAttr(h, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof dark);
	// COLORREF 是 0x00BBGGRR：--bg-side #191815 / --line #3a382f / --mut #a5a091
	COLORREF const caption = 0x00151819, border = 0x002f383a, text = 0x0091a0a5;
	setAttr(h, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof caption);
	setAttr(h, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof border);
	setAttr(h, 36 /*DWMWA_TEXT_COLOR*/, &text, sizeof text);
	logf("shell: dark caption applied");
}

static void revealHandlerWindow(::std::wstring exe) {
	if (exe.empty()) return;
	::std::thread([exe = ::std::move(exe)] {
		Sleep(900);   // 给客户端一点消化时间
		struct Ctx {
			wchar_t const* exeName;
			HWND best;
		} ctx{wcsrchr(exe.c_str(), L'\\') ? wcsrchr(exe.c_str(), L'\\') + 1 : exe.c_str(),
		      nullptr};
		EnumWindows(
		    [](HWND h, LPARAM lp) -> BOOL {
			    auto& c = *reinterpret_cast<Ctx*>(lp);
			    if (!IsWindowVisible(h) && !IsIconic(h)) return TRUE;
			    wchar_t title[8];
			    if (!GetWindowTextW(h, title, 8)) return TRUE;   // 无标题的跳过
			    DWORD pid = 0;
			    GetWindowThreadProcessId(h, &pid);
			    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
			    if (!p) return TRUE;
			    wchar_t img[MAX_PATH] = L"";
			    DWORD n = MAX_PATH;
			    QueryFullProcessImageNameW(p, 0, img, &n);
			    CloseHandle(p);
			    auto const base = wcsrchr(img, L'\\') ? wcsrchr(img, L'\\') + 1 : img;
			    if (_wcsicmp(base, c.exeName) != 0) return TRUE;
			    c.best = h;
			    return FALSE;   // 找到一个就够
		    },
		    reinterpret_cast<LPARAM>(&ctx));
		if (!ctx.best) {
			logf("pv: reveal %s -> no window", narrow(exe).c_str());
			return;
		}
		if (IsIconic(ctx.best)) ShowWindow(ctx.best, SW_RESTORE);
		SetWindowPos(ctx.best, HWND_TOP, 0, 0, 0, 0,
		             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		SetForegroundWindow(ctx.best);
		logf("pv: reveal %s -> hwnd=%p", narrow(exe).c_str(), (void*)ctx.best);
	}).detach();
}

// 预览里的外部协议导航（feishu:// vscode:// mailto: …）：WebView2 默认不弹
// 系统级协议对话框，页面上「打开客户端」一类按钮点了就石沉大海（用户实测
// 飞书设备验证页如此）。拦下非 http(s) 导航，取消掉并交给 ShellExecuteW
// ——让预览和普通浏览器一个行为；随后把处理进程的窗口带到前台。
static void onPvNavStart(ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) {
	LPWSTR wuri = nullptr;
	if (FAILED(a->get_Uri(&wuri)) || !wuri) return;
	::std::wstring const uri = wuri;
	CoTaskMemFree(wuri);
	bool const web = uri.starts_with(L"http://") || uri.starts_with(L"https://") ||
	                 uri.starts_with(L"about:");
	if (web) return;
	a->put_Cancel(TRUE);
	auto const r = ShellExecuteW(nullptr, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	logf("pvnav: external scheme -> os (%s) hr=%lld", narrow(uri).c_str(),
	     (long long)reinterpret_cast<::std::intptr_t>(r));
	auto const colon = uri.find(L':');
	if (reinterpret_cast<::std::intptr_t>(r) > 32 && colon != uri.npos)
		revealHandlerWindow(schemeHandlerExe(uri.substr(0, colon)));
	// 告诉界面「刚把一条深链交给了客户端」。飞书的**设备可信授权**走的就是
	// 这条路，而且客户端处理成功时是**静默**的（needCertVerify=false，不弹窗）
	// ——界面据此提示「刷新试试 / 客户端没反应就重启它」，见坑 AF。
	if (g.mainWv) {
		auto const scheme = colon == uri.npos ? ::std::string() : narrow(uri.substr(0, colon));
		char const* kind = uri.find(L"/security/bind_device") != uri.npos ? "bind_device" : "other";
		char buf[160];
		std::snprintf(buf, sizeof buf,
		              R"({"ev":"extlink","scheme":"%.16s","kind":"%s","ok":%s})",
		              scheme.c_str(), kind,
		              reinterpret_cast<::std::intptr_t>(r) > 32 ? "true" : "false");
		g.mainWv->PostWebMessageAsJson(widen(buf).c_str());
	}
}

// 预览里的新窗请求（target=_blank / window.open）：不开新窗，原地导航
static void onPvNewWindow(ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) {
	LPWSTR wuri = nullptr;
	a->get_Uri(&wuri);
	a->put_Handled(TRUE);
	if (wuri) {
		logf("pv: new-window -> same view (%s)", narrow(wuri).c_str());
		if (g.pvWv) g.pvWv->Navigate(wuri);
		CoTaskMemFree(wuri);
	}
}

// 预览导航结果：写日志 + 回报 web（失败弹 toast，别再白屏干瞪眼）
static void onPvNavDone(ICoreWebView2* wv, ICoreWebView2NavigationCompletedEventArgs* a) {
	BOOL ok = FALSE;
	COREWEBVIEW2_WEB_ERROR_STATUS err = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
	a->get_IsSuccess(&ok);
	a->get_WebErrorStatus(&err);
	LPWSTR src = nullptr;
	if (wv) wv->get_Source(&src);   // 实际落点（SSO 重定向后不等于请求的 url）
	logf("pvnav: %s (err=%d) at %s", ok ? "ok" : "FAILED", (int)err,
	     src ? narrow(src).c_str() : "?");
	if (src) CoTaskMemFree(src);
	// 被我们自己取消掉的导航（外部协议交给系统那一下）会以 OPERATION_CANCELED
	// 回来——那不是失败，别弹「预览加载失败」吓人。
	if (err == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) return;
	if (g.mainWv) {
		char buf[96];
		std::snprintf(buf, sizeof buf, "{\"ev\":\"pvnav\",\"ok\":%s,\"err\":%d}",
		              ok ? "true" : "false", (int)err);
		g.mainWv->PostWebMessageAsJson(widen(buf).c_str());
	}
}

// ---------------------------------------------------------------- WebView2 初始化

using CreateEnvFn = HRESULT(STDMETHODCALLTYPE*)(
    PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);

static void initWebView() {
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	std::wstring dir(exe);
	dir.resize(dir.find_last_of(L'\\'));
	HMODULE loader = LoadLibraryW((dir + L"\\WebView2Loader.dll").c_str());
	if (!loader) loader = LoadLibraryW(L"WebView2Loader.dll");
	if (!loader) {
		logf("wv2: WebView2Loader.dll not found");
		MessageBoxW(g.hwnd, L"找不到 WebView2Loader.dll（应和 taglens_shell.exe 放在一起）。",
		            L"taglens", MB_ICONERROR);
		return;
	}
	auto createEnv = (CreateEnvFn)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions");
	if (!createEnv) {
		logf("wv2: CreateCoreWebView2EnvironmentWithOptions missing");
		return;
	}
	std::wstring const udf = g.root + L"\\.webview2";
	HRESULT const hr = createEnv(nullptr, udf.c_str(), nullptr, new EnvHandler(
	    [](HRESULT hr, ICoreWebView2Environment* env) {
		    if (FAILED(hr) || !env) {
			    logf("wv2: env FAILED 0x%08lx", (unsigned long)hr);
			    MessageBoxW(g.hwnd,
			                L"WebView2 运行时初始化失败。\n"
			                L"多半是 .webview2 目录被另一个 taglens_shell 占用，或系统缺 WebView2 Runtime。",
			                L"taglens", MB_ICONERROR);
			    return;
		    }
		    g.env = env;
		    g.env->AddRef();
		    logf("wv2: env ok");
		    // 主视图（铺满客户区）
		    g.env->CreateCoreWebView2Controller(g.hwnd, new CtlHandler(
		        [](HRESULT hr, ICoreWebView2Controller* ctl) {
			        if (FAILED(hr) || !ctl) {
				        logf("wv2: main controller FAILED 0x%08lx", (unsigned long)hr);
				        return;
			        }
			        g.mainCtl = ctl;
			        g.mainCtl->AddRef();
			        g.mainChild = findCtlChild(g.mainCtl);
			        setDarkBg(g.mainCtl);
			        g.mainCtl->get_CoreWebView2(&g.mainWv);
			        EventRegistrationToken tok;
			        g.mainWv->add_WebMessageReceived(new MsgHandler(onWebMessage), &tok);
			        // 本机 UI（只装 127.0.0.1）：放行剪贴板读取，输入框的
			        // 自定义「粘贴」菜单不用弹权限框
			        g.mainWv->add_PermissionRequested(new PermHandler(
			            [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* a) {
				            COREWEBVIEW2_PERMISSION_KIND kind{};
				            a->get_PermissionKind(&kind);
				            if (kind == COREWEBVIEW2_PERMISSION_KIND_CLIPBOARD_READ)
					            a->put_State(COREWEBVIEW2_PERMISSION_STATE_ALLOW);
			            }), &tok);
			        auto const url = L"http://127.0.0.1:" + std::to_wstring(g.port) + L"/";
			        g.mainWv->Navigate(url.c_str());
			        layout();
			        logf("wv2: main controller ok -> %s", narrow(url).c_str());
			        dumpZ("main-ok");
		        }));
		    // 预览视图：先隐藏，但给真实 bounds（零尺寸会白屏，坑 O）
		    g.env->CreateCoreWebView2Controller(g.hwnd, new CtlHandler(
		        [](HRESULT hr, ICoreWebView2Controller* ctl) {
			        if (FAILED(hr) || !ctl) {
				        logf("wv2: preview controller FAILED 0x%08lx", (unsigned long)hr);
				        return;
			        }
			        g.pvCtl = ctl;
			        g.pvCtl->AddRef();
			        g.pvChild = findCtlChild(g.pvCtl);
			        setDarkBg(g.pvCtl);
			        g.pvCtl->get_CoreWebView2(&g.pvWv);
			        EventRegistrationToken tok;
			        g.pvWv->add_NavigationCompleted(new NavHandler(onPvNavDone), &tok);
			        g.pvWv->add_NavigationStarting(new NavStartHandler(onPvNavStart), &tok);
			        // 授权页常用 iframe.src=feishu://… 拉客户端——子框架导航也要拦
			        g.pvWv->add_FrameNavigationStarting(new NavStartHandler(onPvNavStart), &tok);
			        g.pvWv->add_NewWindowRequested(new NewWinHandler(onPvNewWindow), &tok);
			        g.pvCtl->put_IsVisible(FALSE);
			        g.pvWv->Navigate(L"about:blank");
			        // 基线就把预览子窗提到顶（隐藏时无感）；layout() 在可见时会再断言一次
			        if (g.pvChild)
				        SetWindowPos(g.pvChild, HWND_TOP, 0, 0, 0, 0,
				                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			        layout();
			        logf("wv2: preview controller ok");
			        dumpZ("pv-ok");
			        if (!g.pvtestUrl.empty()) SetTimer(g.hwnd, 1, 2500, nullptr);
		        }));
	    }));
	if (FAILED(hr)) logf("wv2: createEnv call FAILED 0x%08lx", (unsigned long)hr);
}

// ---------------------------------------------------------------- 窗口过程

// 边框命中的宽度（DPI 感知）。窗口没有可见边框了，但**手感要留着**。
static auto frameThickness(HWND h) -> int {
	auto const dpi = GetDpiForWindow(h);
	return GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
	       GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// 最大化状态变了就告诉界面（□ / ❐ 两个图标要换）
static void reportMax(HWND h) {
	if (!g.mainWv) return;
	char buf[64];
	std::snprintf(buf, sizeof buf, R"({"ev":"winstate","max":%s})",
	              IsZoomed(h) ? "true" : "false");
	g.mainWv->PostWebMessageAsJson(widen(buf).c_str());
}

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
	switch (m) {
	// 自绘标题栏第一步：把非客户区整个吃掉（返回 0 = 客户区 == 窗口矩形）。
	// **最大化时要例外**：不往里缩一个边框厚度的话，内容会被挤到屏幕外面去。
	case WM_NCCALCSIZE:
		if (wp) {
			auto* const p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
			if (IsZoomed(h)) {
				auto const t = frameThickness(h);
				p->rgrc[0].left += t;
				p->rgrc[0].right -= t;
				p->rgrc[0].bottom -= t;
				p->rgrc[0].top += t;
			}
			return 0;
		}
		break;
	// 第二步：命中测试自己来。外圈 = 改大小，顶栏 = 拖窗口（web 上报的控件
	// 区域除外，不然那几个按钮永远点不到）。
	case WM_NCHITTEST: {
		POINT const pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
		RECT wr;
		GetWindowRect(h, &wr);
		auto const t = frameThickness(h);
		if (!IsZoomed(h)) {
			bool const left = pt.x < wr.left + t, right = pt.x >= wr.right - t;
			bool const top = pt.y < wr.top + t, bot = pt.y >= wr.bottom - t;
			if (top && left) return HTTOPLEFT;
			if (top && right) return HTTOPRIGHT;
			if (bot && left) return HTBOTTOMLEFT;
			if (bot && right) return HTBOTTOMRIGHT;
			if (left) return HTLEFT;
			if (right) return HTRIGHT;
			if (top) return HTTOP;
			if (bot) return HTBOTTOM;
		}
		POINT cp = pt;
		ScreenToClient(h, &cp);
		if (g.capH > 0 && cp.y >= 0 && cp.y < g.capH) {
			for (auto&& r : g.capHoles)
				if (cp.x >= r.left && cp.x < r.right && cp.y >= r.top && cp.y < r.bottom)
					return HTCLIENT;   // 这块有按钮
			return HTCAPTION;          // 空白处 = 拖窗口 / 双击最大化
		}
		return HTCLIENT;
	}
	case WM_SIZE:
		layout();
		reportMax(h);
		return 0;
	case WM_TIMER:
		// --pvtest：模拟一条 preview 消息，走与真实路径完全相同的代码（诊断用）
		if (wp == 1) {
			KillTimer(h, 1);
			if (!g.pvtestUrl.empty() && g.pvCtl && g.pvWv) {
				RECT rc;
				GetClientRect(h, &rc);
				g.pvRect = {rc.right / 3, rc.bottom / 4, rc.right - 40, rc.bottom - 40};
				g.pvVisible = true;
				layout();
				g.pvCtl->put_IsVisible(TRUE);
				g.pvCtl->NotifyParentWindowPositionChanged();
				g.pvWv->Navigate(g.pvtestUrl.c_str());
				logf("pvtest: overlay %s rect=%ld,%ld %ldx%ld", narrow(g.pvtestUrl).c_str(),
				     g.pvRect.left, g.pvRect.top, g.pvRect.right - g.pvRect.left,
				     g.pvRect.bottom - g.pvRect.top);
				dumpZ("pvtest");
			}
		}
		return 0;
	case WM_MOVE:
		if (g.mainCtl) g.mainCtl->NotifyParentWindowPositionChanged();
		if (g.pvCtl) g.pvCtl->NotifyParentWindowPositionChanged();
		return 0;
	case WM_SETFOCUS:
		if (g.mainCtl) g.mainCtl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
		return 0;
	case WM_GETMINMAXINFO: {
		auto* mmi = (MINMAXINFO*)lp;
		mmi->ptMinTrackSize = {640, 480};
		return 0;
	}
	case WM_DPICHANGED: {
		auto const* r = (RECT*)lp;
		SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
		             SWP_NOZORDER | SWP_NOACTIVATE);
		layout();
		return 0;
	}
	case WM_CLOSE:
		saveCfg();
		DestroyWindow(h);
		return 0;
	case WM_DESTROY:
		if (g.mainCtl) g.mainCtl->Close();
		if (g.pvCtl) g.pvCtl->Close();
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(h, m, wp, lp);
}

// ---------------------------------------------------------------- 入口

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int) {
	// PMv2 DPI（Win10 1703+；动态取，取不到就算了）
	if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
		using Fn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
		if (auto f = (Fn)GetProcAddress(u32, "SetProcessDpiAwarenessContext"))
			f(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	}

	// 路径：exe 在 <root>\build\ 下时根取上一级，否则就是 exe 目录
	wchar_t exe[MAX_PATH];
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	std::wstring dir(exe);
	dir.resize(dir.find_last_of(L'\\'));
	std::wstring base = dir.substr(dir.find_last_of(L'\\') + 1);
	g.root = (base == L"build") ? dir.substr(0, dir.find_last_of(L'\\')) : dir;
	SetCurrentDirectoryW(g.root.c_str());
	g.cfgPath = g.root + L"\\taglens_shell.json";
	g_log = _wfopen((g.root + L"\\taglens_shell.log").c_str(), L"wb");
	logf("shell: start, root=%s", narrow(g.root).c_str());

	// 参数：--port N
	int argc = 0;
	if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
		for (int i = 1; i + 1 < argc; i++) {
			if (std::wcscmp(argv[i], L"--port") == 0) g.port = _wtoi(argv[i + 1]);
			if (std::wcscmp(argv[i], L"--pvtest") == 0) g.pvtestUrl = argv[i + 1];
		}
		LocalFree(argv);
	}
	if (g.port <= 0 || g.port > 65535) g.port = 8787;

	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
	ensureServer();

	// WebView2 宿主端（edge_embedded_browser，msedge.dll 硬编码）会往每个渲染
	// 进程的 js-flags 追加 --expose-gc，把全局名 gc 占成不可配置属性；压缩
	// bundle 的顶层 const gc（如 PolyGerrit 的 gr-app.js）一解析就
	// 「Identifier 'gc' has already been declared」，页面空白（=「选中链接
	// 一片黑」的第二个根因）。--no-expose-gc 压不住：注入方把它的标志并进
	// 我们的值**后面**，V8 后者生效。改用 --expose-gc-as=<别名>：开关归它，
	// 名字归我们（V8 语义：expose_gc_as 决定扩展挂的全局名），gc 这个名字
	// 就让出来了。宿主进程环境变量会被 WebView2 loader 并进浏览器参数。
	{
		wchar_t old[1024] = L"";
		GetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", old, 1024);
		std::wstring args = old;
		if (!args.empty()) args += L' ';
		args += L"--js-flags=--expose-gc-as=__wv2GcShim";
		SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", args.c_str());
		logf("wv2: browser args += --js-flags=--expose-gc-as=__wv2GcShim");
	}

	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

	WNDCLASSW wc{};
	wc.lpfnWndProc = wndProc;
	wc.hInstance = hi;
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.hbrBackground = CreateSolidBrush(RGB(31, 30, 27));  // --bg，防白闪
	wc.lpszClassName = L"taglensShell";
	RegisterClassW(&wc);

	int x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = 1280, hgt = 820;
	bool maximized = false;
	loadCfg(&x, &y, &w, &hgt, &maximized);

	g.hwnd = CreateWindowW(L"taglensShell", L"taglens", WS_OVERLAPPEDWINDOW,
	                       x, y, w, hgt, nullptr, nullptr, hi, nullptr);
	darkFrame(g.hwnd);
	// 换了 NCCALCSIZE 的行为，得让系统重算一次边框，否则第一帧还留着旧的非客户区
	SetWindowPos(g.hwnd, nullptr, 0, 0, 0, 0,
	             SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
	ShowWindow(g.hwnd, maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
	logf("shell: window up");

	initWebView();

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	logf("shell: exit");
	if (g_log) fclose(g_log);
	return 0;
}
