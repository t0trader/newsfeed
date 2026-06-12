#pragma once
#include <windows.h>
#include <winhttp.h>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <mutex>
#include <format>

#pragma comment(lib, "winhttp.lib")

// WinHTTP 封装 —— 零外部依赖的 HTTPS 客户端
class HttpClient {
public:
    HttpClient() = default;
    ~HttpClient() {
        if (session_) WinHttpCloseHandle(session_);
    }

    // 初始化（创建 session，设置 User-Agent）
    bool Initialize(std::wstring_view userAgent = L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36") {
        std::lock_guard lk(mu_);
        session_ = WinHttpOpen(
            userAgent.data(),
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        return session_ != nullptr;
    }

    // HTTP GET 请求，返回响应 body（UTF-8）
    // url: 完整 URL（https://...）
    // referer: 可选 Referer 头
    struct Response {
        int statusCode = 0;
        std::string body;
        bool ok = false;
        std::string error;
    };

    Response Get(std::wstring_view url, std::wstring_view referer = L"",
                 std::vector<std::pair<std::wstring, std::wstring>> extraHeaders = {}) {
        Response resp;
        std::lock_guard lk(mu_);
        if (!session_) { resp.error = "Session not initialized"; return resp; }

        // 解析 URL
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.dwSchemeLength = 1;
        parts.dwHostNameLength = 1;
        parts.dwUrlPathLength = 1;
        parts.dwExtraInfoLength = 1;

        if (!WinHttpCrackUrl(url.data(), (DWORD)url.size(), 0, &parts)) {
            resp.error = std::format("URL parse failed: {}", GetLastError());
            return resp;
        }

        std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        if (parts.lpszExtraInfo && parts.dwExtraInfoLength > 0)
            path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

        // 连接
        HINTERNET connect = WinHttpConnect(session_, host.c_str(), parts.nPort, 0);
        if (!connect) { resp.error = std::format("Connect failed: {}", GetLastError()); return resp; }

        DWORD flags = (parts.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET request = WinHttpOpenRequest(
            connect, L"GET", path.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!request) {
            WinHttpCloseHandle(connect);
            resp.error = std::format("OpenRequest failed: {}", GetLastError());
            return resp;
        }

        // 设置超时（10秒）
        int timeout = 10000;
        WinHttpSetOption(request, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
        WinHttpSetOption(request, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));

        // 启用自动解压（gzip/deflate/brotli）
        DWORD decompress = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION, &decompress, sizeof(decompress));

        // 添加 Headers
        std::wstring headers;
        if (!referer.empty()) {
            headers += L"Referer: ";
            headers += referer;
            headers += L"\r\n";
        }
        headers += L"Accept: application/json, text/plain, */*\r\n";
        headers += L"Accept-Encoding: gzip, deflate, br\r\n";
        headers += L"Accept-Language: zh-CN,zh;q=0.9,en;q=0.8\r\n";
        for (auto& [k, v] : extraHeaders) {
            headers += k;
            headers += L": ";
            headers += v;
            headers += L"\r\n";
        }

        BOOL sent = WinHttpSendRequest(
            request,
            headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
            headers.empty() ? 0 : (DWORD)headers.size(),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0);

        if (!sent) {
            WinHttpCloseHandle(request);
            WinHttpCloseHandle(connect);
            resp.error = std::format("SendRequest failed: {}", GetLastError());
            return resp;
        }

        // 接收响应
        if (!WinHttpReceiveResponse(request, nullptr)) {
            WinHttpCloseHandle(request);
            WinHttpCloseHandle(connect);
            resp.error = std::format("ReceiveResponse failed: {}", GetLastError());
            return resp;
        }

        // 获取状态码
        DWORD statusCode = 0;
        DWORD scSize = sizeof(statusCode);
        WinHttpQueryHeaders(request,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &statusCode, &scSize, WINHTTP_NO_HEADER_INDEX);
        resp.statusCode = (int)statusCode;

        // 检测响应 Content-Type 中的 charset
        bool isUtf8 = true;
        {
            wchar_t contentTypeBuf[512]{};
            DWORD ctSize = sizeof(contentTypeBuf);
            if (WinHttpQueryHeaders(request,
                WINHTTP_QUERY_CONTENT_TYPE,
                WINHTTP_HEADER_NAME_BY_INDEX,
                contentTypeBuf, &ctSize, WINHTTP_NO_HEADER_INDEX)) {
                std::wstring ct(contentTypeBuf);
                for (auto& ch : ct) ch = (wchar_t)tolower(ch);
                if (ct.find(L"gbk") != std::wstring::npos ||
                    ct.find(L"gb2312") != std::wstring::npos ||
                    ct.find(L"gb18030") != std::wstring::npos) {
                    isUtf8 = false;
                }
            }
        }

        // 读取 body
        std::string body;
        DWORD bytesAvailable = 0;
        while (WinHttpQueryDataAvailable(request, &bytesAvailable) && bytesAvailable > 0) {
            std::vector<char> buf(bytesAvailable);
            DWORD bytesRead = 0;
            WinHttpReadData(request, buf.data(), bytesAvailable, &bytesRead);
            body.append(buf.data(), bytesRead);
        }

        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);

        // 如果是 GBK 编码，先转为 UTF-8
        if (!isUtf8 && !body.empty()) {
            body = GbkToUtf8(body);
        }

        resp.body = std::move(body);
        resp.ok = (resp.statusCode >= 200 && resp.statusCode < 300);
        return resp;
    }

    // ANSI 版本的 Get（接受 UTF-8 URL）
    Response GetUtf8(const std::string& url, const std::string& referer = "") {
        // 将 UTF-8 URL 转换为 wide string
        auto toWide = [](const std::string& s) -> std::wstring {
            if (s.empty()) return {};
            int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
            std::wstring result(len - 1, 0);
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, result.data(), len);
            return result;
        };
        return Get(toWide(url), toWide(referer));
    }

private:
    // GBK → UTF-8 转码（先 GBK→WideChar，再 WideChar→UTF-8）
    static std::string GbkToUtf8(const std::string& gbk) {
        if (gbk.empty()) return {};
        // GBK → WideChar
        int wlen = MultiByteToWideChar(CP_ACP, 0, gbk.c_str(), -1, nullptr, 0);
        if (wlen <= 0) return gbk; // 转换失败，原样返回
        std::wstring wstr(wlen - 1, 0);
        MultiByteToWideChar(CP_ACP, 0, gbk.c_str(), -1, wstr.data(), wlen);
        // WideChar → UTF-8
        int ulen = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (ulen <= 0) return gbk;
        std::string utf8(ulen - 1, 0);
        WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, utf8.data(), ulen, nullptr, nullptr);
        return utf8;
    }

    HINTERNET session_ = nullptr;
    std::mutex mu_;  // WinHttp 句柄非线程安全，加锁保护
};
