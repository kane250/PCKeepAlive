# PC KeepAlive - Windows PC 保活工具（纯原生版）

## 特点

- **纯原生 C++ + Win32 API**，无 .NET、无运行时依赖，exe 仅 225KB
- 双击即用，无需安装任何框架

## 功能

- **鼠标随机移动**：定期在当前位置附近随机偏移，保持 PC 活跃（间隔随机波动，基准 ±50%）
- **键盘随机活动**：定期发送无害按键事件（Shift down/up），不影响正在输入的内容（间隔随机波动，基准 ±50%）
- **阻止睡眠/休眠**：调用 Win32 `SetThreadExecutionState`，阻止系统睡眠、休眠和关闭屏幕
- **定期 Web 访问**：按可配置的网址列表定期发送 HTTP GET 请求（WinHTTP API），保持网络活跃（间隔随机波动，基准 ±50%）
- **开机自动启动**：通过注册表 `HKCU\...\Run` 实现开机自启，启动后自动开始保活
- **系统托盘图标**：程序运行时在右下角系统托盘显示图标，双击恢复窗口，右键菜单可显示窗口或退出

## 安装包

提供 NSIS 安装包 `KeepAlive-Setup.exe`：
- 安装到 `C:\Program Files\KeepAlive`
- 自动创建桌面快捷方式 + 开始菜单快捷方式
- 支持添加/删除「开机自启」（注册表 Run 键）
- 支持通过「控制面板 - 程序和功能」卸载

也可直接使用 `KeepAlive.exe`（免安装，双击运行）。

## 使用方法

1. 双击 `KeepAlive.exe` 运行
2. **功能开关区**：勾选/取消各功能模块
3. **网址列表**：点击「添加」输入网址，「删除选中」移除选中项，「清空」清除全部
4. **保存配置**：将当前设置保存到 `config.ini`（exe 同目录）
5. **启动**：开始保活，日志区实时显示运行状态
6. **停止**：停止所有保活活动
7. **开机自启**：勾选后写入注册表，开机自动启动并开始保活

## 配置文件

首次运行后在 exe 同目录生成 `config.ini`：

```ini
[Settings]
EnableMouse=1
EnableKeyboard=1
EnableSleep=1
EnableWeb=1
MouseMoveInterval=30
KeyboardMoveInterval=60
WebAccessInterval=120
MouseMoveRange=50
WebTimeout=15

[Urls]
Url1=https://www.baidu.com
Url2=https://www.bing.com
Url3=https://www.google.com
```

| 配置项 | 说明 | 默认值 |
|--------|------|--------|
| `EnableMouse` | 鼠标随机移动 | 1 |
| `EnableKeyboard` | 键盘随机活动 | 1 |
| `EnableSleep` | 阻止睡眠/休眠 | 1 |
| `EnableWeb` | 定期 Web 访问 | 1 |
| `MouseMoveInterval` | 鼠标移动基准间隔（秒，实际随机 ±50%） | 30 |
| `KeyboardMoveInterval` | 键盘活动基准间隔（秒，实际随机 ±50%） | 60 |
| `WebAccessInterval` | Web 访问基准间隔（秒，实际随机 ±50%） | 120 |
| `MouseMoveRange` | 鼠标移动范围（像素） | 50 |
| `WebTimeout` | Web 请求超时（秒） | 15 |

## 技术栈

| 模块 | API |
|------|-----|
| 鼠标键盘模拟 | Win32 `SendInput` |
| 防睡眠 | Win32 `SetThreadExecutionState` |
| Web 访问 | WinHTTP（Windows 自带） |
| 配置 | INI 文件（`GetPrivateProfileString` / `WritePrivateProfileString`） |
| 开机自启 | 注册表 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` |
| 系统托盘 | `Shell_NotifyIcon`（右下角图标，双击恢复，右键菜单） |
| GUI | Win32 API（窗口、按钮、复选框、列表框、编辑框） |

## 编译

```bash
# 编译 + strip 去调试符号（产出 ~275KB 独立 exe，无运行时 DLL 依赖）
x86_64-w64-mingw32-g++ -mwindows -O2 -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 \
    -static-libgcc -static-libstdc++ -static -o KeepAlive.exe main.cpp -lwinhttp
x86_64-w64-mingw32-strip KeepAlive.exe
```

> 不加 `-static` 则依赖 `libgcc_s_seh-1.dll` / `libstdc++-6.dll`（~225KB 但需随包附带 DLL）；加 `-static` 并 `strip` 后为 ~275KB 单文件自包含。**务必 strip**，否则调试符号会让 exe 膨胀到 ~2.8MB。

## 目录结构

```
PCKeepAlive-native/
├── dist/
│   └── KeepAlive.exe          # 275KB 纯原生 exe（strip 后，无运行时依赖）
├── src/
│   ├── main.cpp                  # 主程序（入口 + GUI + 所有服务实现）
│   ├── input_simulator.h         # SendInput 声明
│   ├── sleep_preventer.h         # SetThreadExecutionState 声明
│   ├── web_access.h              # WinHTTP 声明
│   ├── config.h                  # INI 配置声明
│   └── startup.h                # 注册表自启声明
└── README.md
```
