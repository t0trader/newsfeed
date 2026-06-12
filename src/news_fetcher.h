#pragma once
#include "news_data.h"
#include "http_client.h"
#include "simdjson.h"
#include <unordered_dense.h>
#include <vector>
#include <string>
#include <string_view>
#include <format>
#include <chrono>
#include <ctime>

// ==================== 新闻数据源配置 ====================
struct NewsSourceConfig {
    struct EastMoneyColumn { int id; const char* name; };
    struct SinaLid { int id; const char* name; };

    static constexpr EastMoneyColumn eastMoneyColumns[] = {
        {350, "财经头条"}, {200, "滚动新闻"}, {354, "宏观资讯"}, {347, "期货资讯"}, {355, "市场资讯"}
    };
    static constexpr SinaLid sinaLids[] = {
        {2509, "财经"}, {2511, "股票"}, {1558, "期货"}
    };
};

// ==================== 高影响力新闻过滤器 ====================
class HighImpactFilter {
public:
    static bool Passes(const std::string& title, const std::string& summary) {
        static const char* kw[] = {
            // 宏观政策
            "央行", "货币政策", "利率", "降息", "加息", "降准", "LPR", "MLF", "逆回购",
            "国务院", "发改委", "财政部", "两会", "政府工作报告",
            "GDP", "CPI", "PPI", "PMI", "社融", "M2", "进出口", "贸易顺差", "贸易逆差",
            "美联储", "FOMC", "非农", "通胀", "PCE",
            // 金融市场
            "A股", "港股", "美股", "纳斯达克", "标普", "道琼斯", "恒生",
            "上证", "深证", "创业板", "科创板", "北向资金", "外资",
            "涨停", "跌停", "熔断", "暴跌", "暴涨", "大涨", "大跌",
            // 期货大宗
            "原油", "黄金", "白银", "铜", "铝", "铁矿石", "螺纹钢",
            "期货", "大宗商品", "OPEC", "减产", "增产",
            "能源", "化工", "煤炭", "天然气", "石油",
            "贵金属", "金价", "银价",
            // 汇率债券
            "汇率", "人民币", "美元", "欧元", "日元",
            "国债", "收益率", "债市", "利率债",
            // 地缘事件
            "地缘", "制裁", "贸易战", "关税", "脱钩",
            "战争", "冲突", "中东", "俄乌", "台海",
            "疫情", "自然灾害", "地震", "洪水",
            // 行业重大
            "半导体", "芯片", "新能源", "光伏", "锂电池", "电动车",
            "房地产", "楼市", "土地", "开发商",
            "银行", "保险", "券商", "金融监管",
            "AI", "人工智能", "算力", "大模型",
            // 公司重大
            "退市", "暴雷", "违约", "破产", "重组", "收购",
            "IPO", "上市", "私有化",
        };
        for (auto* k : kw) {
            if (title.find(k) != std::string::npos || summary.find(k) != std::string::npos)
                return true;
        }
        return false;
    }
};

// ==================== 抓取结果 ====================
struct FetchResult {
    std::string html;       // 渲染好的 HTML 片段
    int count = 0;          // 通过过滤的新闻条数
    int totalFetched = 0;   // 抓取到的总条数（过滤前）
    bool ok = false;        // 是否成功
};

// ==================== 新闻抓取器 ====================
class NewsFetcher {
public:
    NewsFetcher() = default;

    bool Initialize() { return http_.Initialize(); }

    // 抓取所有源，返回渲染好的 HTML + 统计
    FetchResult Fetch() {
        FetchResult result;
        simdjson::ondemand::parser parser;
        ankerl::unordered_dense::set<std::string> seen;

        auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();

        // 东方财富
        for (auto& col : NewsSourceConfig::eastMoneyColumns) {
            fetchEastMoney(parser, col.id, col.name, now_ms, seen, result);
        }

        // 新浪财经
        for (auto& lid : NewsSourceConfig::sinaLids) {
            fetchSina(parser, lid.id, lid.name, now_ms, seen, result);
        }

        result.ok = !result.html.empty();
        return result;
    }

private:
    // ==================== simdjson On-Demand 字符串提取 ====================
    static std::string odStr(simdjson::ondemand::value v) {
        std::string_view sv;
        if (v.get_string().get(sv)) return {};
        return std::string(sv);
    }

    // ==================== HTML 转义 ====================
    static std::string escH(const std::string& in) {
        std::string out;
        out.reserve(in.size() + 16);
        for (char c : in) {
            if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else if (c == '&') out += "&amp;";
            else if (c == '"') out += "&quot;";
            else out += c;
        }
        return out;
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

    // ==================== 添加一张新闻卡片 ====================
    static void addCard(FetchResult& r, const std::string& t, const std::string& s,
                        const std::string& m, const std::string& tm,
                        const std::string& u, const char* tag) {
        if (!HighImpactFilter::Passes(t, s)) return;
        std::string meta = std::string(tag) + " · " + m + " · "
            + (tm.size() >= 16 ? tm.substr(0, 16) : tm);
        r.html += "<div class='card' onclick=\"showPopup('"
            + escJS(t) + "','" + escJS(meta) + "','"
            + escJS(s) + "','" + escJS(u) + "')\">"
            "<div class='title'>" + escH(t) + "</div>"
            "<div class='meta'><span class='tag'>" + escH(tag) + "</span> "
            + escH(m) + " · " + escH(tm.size() >= 16 ? tm.substr(0, 16) : tm) + "</div>";
        if (!s.empty()) r.html += "<div class='summary'>" + escH(s) + "</div>";
        r.html += "</div>";
        r.count++;
    }

    // ==================== 东方财富 ====================
    void fetchEastMoney(simdjson::ondemand::parser& parser, int colId, const char* colName,
                        int64_t now_ms, ankerl::unordered_dense::set<std::string>& seen,
                        FetchResult& r) {
        auto url = std::format(
            "https://np-listapi.eastmoney.com/comm/web/getNewsByColumns"
            "?client=web&biz=web_home_channel&column={}&page=1&pageSize=30&req_trace={}",
            colId, now_ms);
        auto resp = http_.GetUtf8(url, "https://finance.eastmoney.com/");
        if (!resp.ok) return;

        auto doc = parser.iterate(resp.body);
        for (auto entry : doc["data"]["list"]) {
            std::string t = odStr(entry["title"]);
            std::string u = odStr(entry["uniqueUrl"]);
            if (t.empty() || u.empty()) continue;
            if (seen.contains(u)) continue;
            seen.insert(u);
            r.totalFetched++;
            addCard(r, t, odStr(entry["summary"]), odStr(entry["mediaName"]),
                    odStr(entry["showTime"]), u, colName);
        }
    }

    // ==================== 新浪财经 ====================
    void fetchSina(simdjson::ondemand::parser& parser, int lid, const char* lidName,
                   int64_t now_ms, ankerl::unordered_dense::set<std::string>& seen,
                   FetchResult& r) {
        auto url = std::format(
            "https://feed.mix.sina.com.cn/api/roll/get?pageid=153&lid={}&num=30&page=1&r={}",
            lid, now_ms);
        auto resp = http_.GetUtf8(url, "https://finance.sina.com.cn/");
        if (!resp.ok) return;

        auto doc = parser.iterate(resp.body);
        for (auto entry : doc["result"]["data"]) {
            std::string t = odStr(entry["title"]);
            std::string u = odStr(entry["url"]);
            if (t.empty() || u.empty()) continue;
            if (seen.contains(u)) continue;
            seen.insert(u);
            r.totalFetched++;
            int64_t ctime = 0;
            entry["ctime"].get_int64().get(ctime);
            std::string tm;
            if (ctime > 0) {
                time_t tt = static_cast<time_t>(ctime);
                struct tm tm_buf; localtime_s(&tm_buf, &tt);
                char buf[64]; std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm_buf);
                tm = buf;
            }
            addCard(r, t, odStr(entry["summary"]), odStr(entry["media_name"]), tm, u, lidName);
        }
    }

    HttpClient http_;
};
