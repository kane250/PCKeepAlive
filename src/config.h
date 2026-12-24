#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace Config {

struct Settings {
    bool enableMouse = true;
    bool enableKeyboard = true;
    bool enableSleep = true;
    bool enableWeb = true;
    int mouseInterval = 30;       // 秒
    int keyboardInterval = 60;    // 秒
    int webInterval = 120;        // 秒
    int mouseRange = 50;          // 像素
    int webTimeout = 15;          // 秒
    std::vector<std::wstring> urls;
};

// 从 INI 文件加载配置
Settings Load(const std::wstring& iniPath);

// 保存配置到 INI 文件
void Save(const std::wstring& iniPath, const Settings& s);

} // namespace Config
