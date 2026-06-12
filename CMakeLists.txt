cmake_minimum_required(VERSION 3.20)
project(NewsFeed LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED OFF)
add_compile_options(/std:c++latest)

# ---- 源文件 ----
add_executable(NewsFeed WIN32
    src/main.cpp
)

# ---- Include 路径 ----
# WebView2.h, simdjson.h, wil/com.h, wrl.h 均已在 VS2026 MSVC 工具链中
target_include_directories(NewsFeed PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

# ---- 链接库 ----
target_link_libraries(NewsFeed PRIVATE
    simdjson
    WebView2LoaderStatic
    shlwapi
    comctl32
    ole32
    oleaut32
    version
)

# ---- 编译定义 ----
target_compile_definitions(NewsFeed PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

# ---- 强制 UTF-8 源码和执行字符集 ----
target_compile_options(NewsFeed PRIVATE /utf-8)

# ---- 嵌入自定义 manifest ----
set(MT_EXE "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/mt.exe")
add_custom_command(TARGET NewsFeed POST_BUILD
    COMMAND "${MT_EXE}" -manifest "${CMAKE_SOURCE_DIR}/src/newsfeed.xml"
        "-outputresource:$<TARGET_FILE:NewsFeed>$<SEMICOLON>#1"
    COMMENT "Embedding manifest..."
)

# ---- 复制 web 资源到 exe 同目录 ----
add_custom_command(TARGET NewsFeed POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:NewsFeed>/web"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/web" "$<TARGET_FILE_DIR:NewsFeed>/web"
    COMMENT "Copying web assets..."
)

