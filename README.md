# NewsFeed - 金融新闻聚合阅读器

C++20 桌面应用，从权威金融网站抓取重大财经新闻，过滤后分类展示。

## 功能特色

### 数据源
- **东方财富** — 财经头条、滚动新闻、宏观资讯、期货资讯、市场资讯（5 个栏目）
- **新浪财经** — 财经、股票、期货（3 个栏目）
- 双源去重，自动合并

### 高影响力新闻过滤
80+ 关键词智能过滤，只保留有重大市场影响力的新闻：
- **宏观政策** — 央行、利率、GDP、CPI、美联储、降准、LPR、MLF 等
- **金融市场** — A股、美股、北向资金、暴跌、暴涨、熔断等
- **期货大宗** — 原油、黄金、贵金属、能源、化工、OPEC 等
- **汇率债券** — 汇率、人民币、国债、收益率等
- **地缘事件** — 地缘、制裁、贸易战、关税、战争等
- **行业重大** — 半导体、新能源、房地产、AI 等
- **公司重大** — 退市、暴雷、违约、IPO、重组等

### 界面
- 暗色主题（GitHub Dark 风格）
- WebView2 渲染新闻卡片列表
- 点击新闻弹窗显示完整摘要（可滚动）
- "用系统浏览器打开"查看原文（默认浏览器新标签页）
- 状态栏显示过滤结果统计（过滤后/总抓取数）
- 状态栏右侧刷新按钮（⟳ 刷新，点击触发即时抓取）
- 右键菜单可用，"刷新"被拦截为内部数据刷新（不重载页面）
- 每 60 秒自动刷新
- Escape 键关闭弹窗

### 技术栈
- **C++23** (`/std:c++latest`)
- **simdjson** — On-Demand 前端，零拷贝高性能 JSON 解析
- **WinHTTP** — 系统原生 HTTPS 客户端，自动 gzip/deflate/brotli 解压，GBK→UTF-8 自动转码
- **WebView2** — 嵌入式浏览器控件（静态链接），右键刷新拦截为内部刷新
- **ankerl::unordered_dense** — 高性能哈希容器（URL 去重）
- **Win32 API** — Tab 控件、状态栏、消息循环

### 架构
- 纯 Win32 + WebView2 消息桥模式（参考 MarketViewer）
- 主线程定时器驱动（100ms tick）
- HTTP 请求 + JSON 解析均在主线程完成（无后台线程，无死锁风险）
- 单文件 HTML 内联模板（NavigateToString，无外部文件依赖）
- JS ↔ C++ 双向通信：postMessage + ExecuteScript
- NavigationStarting 拦截：右键刷新 → 内部数据刷新（不重载页面）
- 全部依赖由 VS2026 环境提供，零外部库

### 应用清单（manifest）
- 管理员权限（requireAdministrator）
- PerMonitorV2 DPI 感知
- Common Controls 6.0（现代控件样式）
- SegmentHeap 内存分配器
- Win7 ~ Win11 兼容性声明
- 内嵌到 exe（mt.exe 后处理）

## 项目结构

```
newsfeed/
├── CMakeLists.txt          # 构建配置（C++23, simdjson, WebView2 静态链接）
├── CMakeSettings.json      # VS CMake 预设
├── README.md
├── src/
│   ├── main.cpp            # 主窗口 + Tab + WebView2 + 定时器 + 消息处理
│   ├── news_fetcher.h      # NewsFetcher 类：多源抓取 + 关键词过滤 + HTML 渲染
│   ├── http_client.h       # WinHTTP HTTPS 客户端（gzip 解压 + GBK 转码）
│   ├── news_data.h         # NewsItem 结构体 / NewsCategory 枚举 / 来源映射
│   ├── webview_host.h      # WebView2 COM 封装（虚主机映射 + 消息桥 + 刷新拦截）
│   └── newsfeed.xml        # 应用 manifest
└── web/
    └── index.html          # 备用前端模板
```

## 使用

1. 运行 `NewsFeed.exe`（需管理员权限）
2. 自动抓取并显示高影响力金融新闻
3. 点击新闻卡片 → 弹窗查看完整摘要（可滚动）
4. 点击"用系统浏览器打开" → 默认浏览器查看原文
5. 状态栏右侧 ⟳ 刷新按钮 → 即时重新抓取
6. 右键菜单"刷新" → 同样触发内部数据刷新（不重载页面）
7. 每 60 秒自动刷新

## 构建

```powershell
# 需要 VS2026 + Windows SDK 10.0.26100.0
cmake -B out/build/x64-Release -G "Visual Studio 18 2026" -A x64
cmake --build out/build/x64-Release --config Release
```

输出：`out/build/x64-Release/Release/NewsFeed.exe`

## 依赖

全部由 VS2026 环境提供：
- WebView2 SDK（静态链接）
- simdjson 静态库
- WIL / WRL
- ankerl::unordered_dense
