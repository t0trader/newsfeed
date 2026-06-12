#include <windows.h>
#include <windowsx.h>
#include <shellscalingapi.h>
#include <commctrl.h>
#include <richedit.h>
#include <string>
#include <vector>
#include <memory>
#include <format>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <chrono>
#include <thread>
#include <mutex>

#include <shellapi.h>

#pragma comment(lib, "Shcore.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")

// 项目模块
#include "news_data.h"
#include "news_fetcher.h"
#include "webview_host.h"

// ==================== 常量 ====================
static constexpr const wchar_t* WndClassName = L"NewsFeedWnd";
static constexpr int TIMER_FLUSH_ID    = 1;
static constexpr int TIMER_FLUSH_MS    = 100;   // WebView2 消息刷新
#define IDC_TAB       ((HMENU)1001)
#define IDC_RICHEDIT  ((HMENU)1003)

// ==================== 应用状态 ====================
struct App {
    HWND hwnd = nullptr;
    HWND tabHwnd = nullptr;
    HWND richEditHwnd = nullptr;

    std::unique_ptr<WebViewHost> webview;
    NewsFetcher fetcher;

    bool useWebView = true;
    int  htmlLoadState = 0;
    bool initialDataSent = false;
    bool dataFetched = false;

    // 动态 Tab：首页 + 已打开的文章
    struct TabInfo {
        std::wstring title;
        std::string url;     // 空 = 首页
    };
    std::vector<TabInfo> tabs;
    int activeTab = 0;

    // 待打开的 URL（从 JS 回调线程传递到主线程）
    std::mutex pendingMu;
    std::string pendingUrl;
    std::wstring pendingTitle;
};

static App* g_app = nullptr;

// ==================== 辅助函数 ====================
static std::wstring ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring result(len - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, result.data(), len);
    return result;
}

static std::string ToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string result(len - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, result.data(), len, nullptr, nullptr);
    return result;
}



// ==================== 创建 Tab 控件 ====================
static HWND CreateTab(HWND parent, HINSTANCE hInst, App& app) {
    HWND tab = CreateWindowExW(0, WC_TABCONTROLW, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 0, 0, parent, IDC_TAB, hInst, nullptr);

    HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    SendMessageW(tab, WM_SETFONT, (WPARAM)hFont, TRUE);

    // 添加"首页"Tab
    app.tabs.push_back({L"首页", ""});
    TCITEMW tie{};
    tie.mask = TCIF_TEXT;
    tie.pszText = const_cast<LPWSTR>(L"首页");
    TabCtrl_InsertItem(tab, 0, &tie);

    return tab;
}

// ==================== 用系统浏览器打开链接 ====================
static void OpenInBrowser(const std::string& url) {
    if (url.empty()) return;
    // 确保 URL 有协议前缀
    std::string fullUrl = url;
    if (fullUrl.find("http") != 0) fullUrl = "https://" + fullUrl;
    ShellExecuteW(nullptr, L"open", ToWide(fullUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ==================== 关闭文章 Tab ====================
static void CloseTab(App& app, int idx) {
    if (idx <= 0 || idx >= (int)app.tabs.size()) return;
    app.tabs.erase(app.tabs.begin() + idx);
    TabCtrl_DeleteItem(app.tabHwnd, idx);
    // 切换到首页或前一个 Tab
    int newSel = (idx < (int)app.tabs.size()) ? idx : (int)app.tabs.size() - 1;
    if (newSel < 0) newSel = 0;
    TabCtrl_SetCurSel(app.tabHwnd, newSel);
    app.activeTab = newSel;
    if (newSel == 0) {
        app.dataFetched = false;
        app.htmlLoadState = 0;
        app.initialDataSent = false;
    }
}

// ==================== 创建 RichEdit 后备 ====================
static HWND CreateRichEdit(HWND parent, HINSTANCE hInst) {
    LoadLibraryW(L"Msftedit.dll");

    HWND re = CreateWindowExW(0, MSFTEDIT_CLASS,
        L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        0, 0, 0, 0, parent, IDC_RICHEDIT, hInst, nullptr);

    if (re) {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei");
        SendMessageW(re, WM_SETFONT, (WPARAM)hFont, TRUE);
        SendMessageW(re, EM_SETBKGNDCOLOR, 0, RGB(13, 17, 23));

        CHARFORMAT2W cf{};
        cf.cbSize = sizeof(cf);
        cf.dwMask = CFM_COLOR;
        cf.crTextColor = RGB(230, 237, 243);
        SendMessageW(re, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
    }
    return re;
}

// ==================== 布局 ====================
static void LayoutWindows(App& app) {
    RECT rc;
    GetClientRect(app.hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    int tabH = 32;
    int contentTop = tabH;
    int contentH = h - tabH;

    if (app.tabHwnd)
        MoveWindow(app.tabHwnd, 0, 0, w, tabH, TRUE);

    if (app.useWebView && app.webview) {
        app.webview->Resize(contentTop, contentTop + contentH);
    }
    if (app.richEditHwnd) {
        MoveWindow(app.richEditHwnd, 0, contentTop, w, contentH, TRUE);
    }
}

// ==================== JS 字符串转义 ====================
static std::string escJS(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 16);
    for (char c : in) {
        if (c == '\\') out += "\\\\";
        else if (c == '\'') out += "\\'";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}

// ==================== 抓取并渲染 ====================
static void FetchAndRender(App& app) {
    auto result = app.fetcher.Fetch();
    if (!result.html.empty())
        app.webview->ExecuteScript("document.getElementById('list').innerHTML='" + escJS(result.html) + "'");
    app.webview->ExecuteScript(
        "document.getElementById('statusText').innerHTML='<span style=\\'color:#3fb950\\'>●</span> 共 "
        + std::to_string(result.count) + "/" + std::to_string(result.totalFetched)
        + " 条 · ' + new Date().toLocaleTimeString('zh-CN')");
}

// ==================== JS 消息处理 ====================
static std::string HandleJsMessage(const std::string& msg) {
    // 简单字符串解析（simdjson On-Demand 对小 JSON 可能有开销）
    auto extractStr = [&msg](const char* key) -> std::string {
        auto pos = msg.find(std::string("\"") + key + "\"");
        if (pos == std::string::npos) return {};
        pos = msg.find(':', pos);
        if (pos == std::string::npos) return {};
        pos++;
        while (pos < msg.size() && msg[pos] == ' ') pos++;
        if (pos >= msg.size() || msg[pos] != '"') return {};
        pos++;
        size_t end = pos;
        while (end < msg.size() && msg[end] != '"') {
            if (msg[end] == '\\' && end + 1 < msg.size()) end++;
            end++;
        }
        return msg.substr(pos, end - pos);
    };

    std::string cmd = extractStr("cmd");
    if (cmd == "refresh" && g_app) {
        g_app->dataFetched = false;
    }
    if (cmd == "openUrl") {
        std::string url = extractStr("url");
        if (!url.empty()) OpenInBrowser(url);
    }
    return "";
}

// ==================== 窗口过程 ====================
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCT*>(lp);
        auto* a = reinterpret_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(a));

        // 创建子控件
        a->tabHwnd = CreateTab(hwnd, cs->hInstance, *a);

        // 创建 WebView2
        a->webview = std::make_unique<WebViewHost>();
        a->webview->SetMessageHandler([](const std::string& msg) -> std::string {
            return HandleJsMessage(msg);
        });

        // 在 Create 之前设置虚拟主机映射（Create 时会调用 ApplyVirtualHostMapping）
        {
            wchar_t exePath[MAX_PATH]{};
            GetModuleFileNameW(nullptr, exePath, MAX_PATH);
            std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
            auto webFolder = exeDir / L"web";
            if (std::filesystem::exists(webFolder)) {
                a->webview->SetVirtualHostMapping(L"appassets.local", L"web");
            }
        }

        // 不用 SetOnReady，HTML 加载在定时器中主线程执行

        if (!a->webview->Create(hwnd)) {
            a->useWebView = false;
            a->webview.reset();
            a->richEditHwnd = CreateRichEdit(hwnd, cs->hInstance);
        } else {
            // WebView2 OK
        }

        // 设置定时器
        SetTimer(hwnd, TIMER_FLUSH_ID, TIMER_FLUSH_MS, nullptr);

        return 0;
    }

    case WM_SETTEXT:
        return TRUE; // 阻止 WebView2 覆盖标题

    case WM_SIZE:
        if (app) LayoutWindows(*app);
        return 0;

    case WM_NOTIFY: {
        auto* nmhdr = reinterpret_cast<NMHDR*>(lp);
        if (nmhdr->idFrom == (UINT_PTR)IDC_TAB && app) {
            if (nmhdr->code == TCN_SELCHANGE) {
                int sel = TabCtrl_GetCurSel(app->tabHwnd);
                if (sel == 0) {
                    app->dataFetched = false;
                    app->htmlLoadState = 0;
                    app->initialDataSent = false;
                }
            }
        }
        return 0;
    }

    case WM_MBUTTONDOWN: {
        // 中键点击 Tab 关闭标签页
        if (app && app->tabHwnd) {
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            TCHITTESTINFO hti{};
            hti.pt = pt;
            ScreenToClient(app->tabHwnd, &hti.pt);
            int idx = TabCtrl_HitTest(app->tabHwnd, &hti);
            CloseTab(*app, idx);
        }
        return 0;
    }

    case WM_TIMER:
        if (wp == TIMER_FLUSH_ID && app) {
            // 1. WebView2 就绪 → 加载极简内联 HTML
            if (app->useWebView && app->webview && app->webview->IsReady()
                && app->htmlLoadState == 0) {
                app->htmlLoadState = 1;
                app->webview->NavigateToString(
                    LR"html(<!DOCTYPE html><html><head><meta charset="UTF-8"><style>
body{margin:0;background:#0d1117;color:#e6edf3;font-family:"Microsoft YaHei",sans-serif}
#list{padding:12px;overflow-y:auto;height:calc(100vh - 40px)}
.card{padding:12px 16px;margin-bottom:8px;background:#161b22;border:1px solid #30363d;border-radius:8px;cursor:pointer}
.card:hover{background:#1c2333;border-color:#388bfd44}
.title{font-size:15px;font-weight:600;margin-bottom:4px}
.meta{font-size:12px;color:#8b949e}
.summary{font-size:13px;color:#8b949e;margin-top:4px;display:-webkit-box;-webkit-line-clamp:2;-webkit-box-orient:vertical;overflow:hidden}
.tag{display:inline-block;padding:2px 8px;border-radius:4px;font-size:11px;background:#388bfd33;color:#388bfd;margin-right:6px}
#status{height:32px;display:flex;align-items:center;padding:0 16px;font-size:12px;color:#8b949e;background:#161b22;border-top:1px solid #30363d;position:fixed;bottom:0;left:0;right:0}
#refresh{margin-left:auto;cursor:pointer;padding:4px 12px;border-radius:4px;border:1px solid #30363d;background:#21262d;color:#8b949e;font-size:13px}
#refresh:hover{background:#30363d;color:#e6edf3}
#overlay{display:none;position:fixed;inset:0;background:rgba(0,0,0,0.6);z-index:100}
#popup{position:fixed;top:50%;left:50%;transform:translate(-50%,-50%);width:70vw;max-width:700px;max-height:75vh;background:#161b22;border:1px solid #30363d;border-radius:12px;z-index:101;display:flex;flex-direction:column;overflow:hidden}
#popup .ph{display:flex;align-items:center;padding:16px 20px;border-bottom:1px solid #30363d;flex-shrink:0}
#popup .ph .pt{flex:1;font-size:18px;font-weight:700;line-height:1.4}
#popup .ph .pc{cursor:pointer;font-size:22px;color:#8b949e;padding:0 8px}
#popup .ph .pc:hover{color:#e6edf3}
#popup .pm{padding:6px 20px;font-size:12px;color:#8b949e;flex-shrink:0}
#popup .pb{padding:16px 20px;font-size:14px;line-height:1.8;color:#c9d1d9;overflow-y:auto;flex:1}
#popup .pl{display:block;padding:10px 20px;font-size:12px;color:#58a6ff;border-top:1px solid #30363d;flex-shrink:0;text-decoration:none}
#popup .pl:hover{background:#1c2333}
</style></head><body>
<div id="list"></div>
<div id="status"><span id="statusText">等待数据...</span><div id="refresh" onclick="doRefresh()">⟳ 刷新</div></div>
<div id="overlay" onclick="closePopup()" style="display:none"></div>
<div id="popup" style="display:none">
  <div class="ph"><div class="pt" id="pTitle"></div><div class="pc" onclick="closePopup()">✕</div></div>
  <div class="pm" id="pMeta"></div>
  <div class="pb" id="pBody"></div>
  <div class="pl" id="pLink" onclick="openInTab()">用系统浏览器打开 ↗</div>
</div>
<script>
var _pt='',_pu='';
function doRefresh(){
  window.chrome.webview.postMessage(JSON.stringify({cmd:'refresh'}));
}
function showPopup(t,m,s,u){
  _pt=t;_pu=u;
  document.getElementById('pTitle').textContent=t;
  document.getElementById('pMeta').textContent=m;
  document.getElementById('pBody').textContent=s||'暂无摘要';
  document.getElementById('overlay').style.display='block';
  document.getElementById('popup').style.display='flex';
}
function openInTab(){
  closePopup();
  window.chrome.webview.postMessage(JSON.stringify({cmd:'openUrl',url:_pu,title:_pt}));
}
function closePopup(){
  document.getElementById('overlay').style.display='none';
  document.getElementById('popup').style.display='none';
}
document.addEventListener('keydown',function(e){if(e.key==='Escape')closePopup()});
</script>
</body></html>)html");
                app->htmlLoadState = 2; // 极简 HTML，下一 tick 就能用
            }

            // 2. 刷新 WebView2 消息队列
            if (app->webview) app->webview->FlushMessages();

            // 3. 抓取数据（首次 + 每 60 秒刷新）
            if (app->useWebView && app->webview && app->webview->IsReady()
                && app->htmlLoadState >= 2) {
                static int fetchCounter = 0;
                fetchCounter++;
                if (!app->dataFetched || fetchCounter >= 600) {
                    fetchCounter = 0;
                    app->dataFetched = true;
                    FetchAndRender(*app);
                }
            }

        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_FLUSH_ID);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProc(hwnd, msg, wp, lp);
}

// ==================== 入口点 ====================
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nShow) {
    SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);

    // 初始化通用控件
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_TAB_CLASSES | ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    // 初始化 COM（WebView2 需要）
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    App app;
    g_app = &app;

    // 初始化新闻抓取器
    app.fetcher.Initialize();

    // 注册窗口类
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = WndClassName;
    RegisterClassExW(&wc);

    // 创建窗口
    app.hwnd = CreateWindowExW(
        0, WndClassName, L"NewsFeed - 金融新闻聚合",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1200, 800,
        nullptr, nullptr, hInst, &app);

    if (!app.hwnd) return 1;

    ShowWindow(app.hwnd, nShow);
    UpdateWindow(app.hwnd);

    // 数据抓取在定时器中执行

    // 消息循环
    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    // 清理
    app.webview.reset();

    CoUninitialize();
    return 0;
}
