#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace WebAccess {

// 同步访问单个 URL，返回 HTTP 状态码（0 表示失败）
int AccessUrl(const std::wstring& url, int timeoutSeconds);

// 依次访问所有 URL
void AccessAllUrls(const std::vector<std::wstring>& urls, int timeoutSeconds,
                   void (*logFn)(const std::wstring&));

} // namespace WebAccess
