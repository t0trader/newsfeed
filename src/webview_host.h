#pragma once
#include <windows.h>
#include <wrl.h>        // Microsoft::WRL::ComPtr, Callback
#include <wil/com.h>    // wil::com_ptr（系统路径，VS2026 自带）
#include <WebView2.h>
#include <string>
#include <algorithm>
#include <functional>
#include <mutex>
#include <queue>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace Microsoft::WRL;

class WebViewHost {
public:
    using MessageHandler = std::function<std::string(const std::string&)>;

    WebViewHost() = default;
    ~WebViewHost() { Close(); }

    void SetMessageHandler(MessageHandler handler) { msgHandler_ = std::move(handler); }

    bool Create(HWND hwnd) {
        hwnd_ = hwnd;
        m_envCb = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
                if (FAILED(result) || !env) return result;
                m_ctrlCb = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [this](HRESULT result, ICoreWebView2Controller* ctrl) -> HRESULT {
                        if (FAILED(result) || !ctrl) return result;
                        controller_ = ctrl;
                        controller_->put_IsVisible(TRUE);
                        controller_->get_CoreWebView2(&webview_);
                        ApplyVirtualHostMapping();
                        SetupWebMessageHandler();
                        Resize();
                        if (onReady_) onReady_();
                        return S_OK;
                    });
                env->CreateCoreWebView2Controller(hwnd_, m_ctrlCb.Get());
                return S_OK;
            });
        HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
            nullptr, nullptr, nullptr, m_envCb.Get());
        return SUCCEEDED(hr);
    }

    void SetOnReady(std::function<void()> cb) { onReady_ = std::move(cb); }

    void SetVirtualHostMapping(const std::wstring& hostName, const std::wstring& folderPath) {
        m_vhHost = hostName;
        m_vhFolder = folderPath;
    }
    bool HasVirtualHostMapping() const { return m_vhMapped; }

    void NavigateToLocalHost(const std::wstring& relativePath) {
        if (!webview_) return;
        webview_->Navigate((L"https://" + m_vhHost + L"/" + relativePath).c_str());
    }

    void NavigateToLocalFile(const std::wstring& path) {
        if (!webview_) return;
        auto uri = L"file:///" + path;
        std::replace(uri.begin(), uri.end(), L'\\', L'/');
        webview_->Navigate(uri.c_str());
    }

    void NavigateToUrl(const std::wstring& url) {
        if (!webview_) return;
        webview_->Navigate(url.c_str());
    }

    void NavigateToString(const std::wstring& html) {
        if (!webview_) return;
        webview_->NavigateToString(html.c_str());
    }

    void PostMessage(const std::string& json) {
        if (!webview_) return;
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPostTime_).count();
        if (elapsed < throttleMs_) {
            std::lock_guard lk(queueMu_);
            pendingMsgs_.push(json);
            return;
        }
        lastPostTime_ = now;
        auto wjson = ToWide(json);
        webview_->PostWebMessageAsJson(wjson.c_str());
    }

    void FlushMessages() {
        if (!webview_) return;
        std::string batch;
        {
            std::lock_guard lk(queueMu_);
            if (pendingMsgs_.empty()) return;
            batch = "[";
            while (!pendingMsgs_.empty()) {
                if (batch.size() > 1) batch += ",";
                batch += pendingMsgs_.front();
                pendingMsgs_.pop();
            }
            batch += "]";
        }
        auto wbatch = ToWide(batch);
        webview_->PostWebMessageAsJson(wbatch.c_str());
        lastPostTime_ = std::chrono::steady_clock::now();
    }

    void ExecuteScript(const std::string& js) {
        if (!webview_) return;
        auto wjs = ToWide(js);
        webview_->ExecuteScript(wjs.c_str(), nullptr);
    }

    void Resize(int top = 0, int bottom = -1) {
        if (!controller_) return;
        RECT rc;
        GetClientRect(hwnd_, &rc);
        if (top > 0) rc.top = top;
        if (bottom >= 0) rc.bottom = bottom;
        controller_->put_Bounds(rc);
    }

    void Close() {
        if (controller_) {
            controller_->Close();
            controller_ = nullptr;
        }
        webview_ = nullptr;
    }

    void SetThrottleMs(int ms) { throttleMs_ = ms; }
    bool IsReady() const { return webview_ != nullptr; }

private:
    void ApplyVirtualHostMapping() {
        if (!webview_ || m_vhHost.empty() || m_vhFolder.empty()) return;
        ICoreWebView2_3* wv3 = nullptr;
        if (FAILED(webview_->QueryInterface(IID_ICoreWebView2_3, (void**)&wv3))) return;
        m_vhMapped = SUCCEEDED(wv3->SetVirtualHostNameToFolderMapping(
            m_vhHost.c_str(), m_vhFolder.c_str(),
            COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW));
        wv3->Release();
    }

    void SetupWebMessageHandler() {
        if (!webview_) return;
        m_msgCb = Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                wchar_t* msgRaw = nullptr;
                args->TryGetWebMessageAsString(&msgRaw);
                if (msgRaw) {
                    std::string msg = ToUtf8(msgRaw);
                    CoTaskMemFree(msgRaw);
                    if (msgHandler_) {
                        auto response = msgHandler_(msg);
                        if (!response.empty()) PostMessage(response);
                    }
                }
                return S_OK;
            });
        webview_->add_WebMessageReceived(m_msgCb.Get(), nullptr);

        m_newWndCb = Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                args->put_Handled(TRUE);
                return S_OK;
            });
        webview_->add_NewWindowRequested(m_newWndCb.Get(), nullptr);

        // 拦截页面刷新/重载，改为触发内部数据刷新
        m_navStartCb = Callback<ICoreWebView2NavigationStartingEventHandler>(
            [this](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                // 允许首次加载（NavigateToString）
                if (!initialNavDone_) {
                    initialNavDone_ = true;
                    return S_OK;
                }
                // 后续导航（右键刷新等）→ 取消并触发内部刷新
                args->put_Cancel(TRUE);
                if (msgHandler_) msgHandler_(R"({"cmd":"refresh"})");
                return S_OK;
            });
        webview_->add_NavigationStarting(m_navStartCb.Get(), nullptr);
    }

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

    HWND hwnd_ = nullptr;
    wil::com_ptr<ICoreWebView2Controller> controller_;
    wil::com_ptr<ICoreWebView2> webview_;
    MessageHandler msgHandler_;
    std::function<void()> onReady_;
    int throttleMs_ = 100;

    ComPtr<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> m_envCb;
    ComPtr<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> m_ctrlCb;
    std::wstring m_vhHost;
    std::wstring m_vhFolder;
    bool m_vhMapped = false;

    ComPtr<ICoreWebView2WebMessageReceivedEventHandler> m_msgCb;
    ComPtr<ICoreWebView2NewWindowRequestedEventHandler> m_newWndCb;
    ComPtr<ICoreWebView2NavigationStartingEventHandler> m_navStartCb;
    bool initialNavDone_ = false;

    std::chrono::steady_clock::time_point lastPostTime_{};
    std::mutex queueMu_;
    std::queue<std::string> pendingMsgs_;
};
