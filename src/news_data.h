#pragma once
#include <string>
#include <vector>
#include <chrono>
#include <cstdint>

// 新闻分类
enum class NewsCategory : uint8_t {
    All = 0,       // 全部
    Macro,          // 宏观经济
    Market,         // 市场资讯
    Company,        // 公司新闻
    Futures,        // 期货资讯
    Strategy,       // 策略观点
    Count
};

inline const wchar_t* CategoryName(NewsCategory cat) {
    switch (cat) {
    case NewsCategory::All:      return L"全部";
    case NewsCategory::Macro:    return L"宏观";
    case NewsCategory::Market:   return L"市场";
    case NewsCategory::Company:  return L"公司";
    case NewsCategory::Futures:  return L"期货";
    case NewsCategory::Strategy: return L"策略";
    default:                     return L"其他";
    }
}

inline const char* CategoryNameUtf8(NewsCategory cat) {
    switch (cat) {
    case NewsCategory::All:      return "全部";
    case NewsCategory::Macro:    return "宏观";
    case NewsCategory::Market:   return "市场";
    case NewsCategory::Company:  return "公司";
    case NewsCategory::Futures:  return "期货";
    case NewsCategory::Strategy: return "策略";
    default:                     return "其他";
    }
}

// 新闻来源
enum class NewsSource : uint8_t {
    EastMoney = 0,
    SinaFinance,
    Count
};

inline const char* SourceName(NewsSource src) {
    switch (src) {
    case NewsSource::EastMoney:   return "东方财富";
    case NewsSource::SinaFinance: return "新浪财经";
    default:                      return "未知";
    }
}

// 单条新闻
struct NewsItem {
    std::string title;        // 标题
    std::string summary;      // 摘要
    std::string url;          // 原文链接
    std::string source;       // 来源名称
    std::string mediaName;    // 媒体/作者
    std::string publishTime;  // 发布时间字符串 "2026-06-10 14:30:00"
    int64_t     timestamp = 0; // Unix 时间戳（秒）
    NewsCategory category = NewsCategory::All;
    NewsSource   newsSource = NewsSource::EastMoney;

    // 用于去重的 URL
    bool operator==(const NewsItem& o) const { return url == o.url; }
};

// 东方财富 column ID → NewsCategory 映射
inline NewsCategory EastMoneyColumnToCategory(int columnId) {
    switch (columnId) {
    case 350: return NewsCategory::All;       // 财经头条
    case 200: return NewsCategory::All;       // 滚动新闻
    case 354: return NewsCategory::Macro;     // 宏观资讯
    case 203: return NewsCategory::Macro;     // 经济新闻
    case 355: return NewsCategory::Market;    // 市场资讯
    case 359: return NewsCategory::Market;    // 股市直播
    case 201: return NewsCategory::Company;   // 公司新闻
    case 352: return NewsCategory::Company;   // 公司资讯
    case 347: return NewsCategory::Futures;   // 期货资讯
    case 358: return NewsCategory::Strategy;  // 机构观点
    case 356: return NewsCategory::Strategy;  // 策略资讯
    case 205: return NewsCategory::Strategy;  // 券商策略
    default:  return NewsCategory::All;
    }
}

// 新浪 lid → NewsCategory 映射
inline NewsCategory SinaLidToCategory(int lid) {
    switch (lid) {
    case 2509: return NewsCategory::All;      // 财经
    case 2516: return NewsCategory::Macro;    // 国内财经
    case 2511: return NewsCategory::Market;   // 股票
    case 1558: return NewsCategory::Futures;  // 期货
    case 2517: return NewsCategory::Strategy; // 财经评论
    default:   return NewsCategory::All;
    }
}
