# 妙控板：三指导航与动态滚动行数控制

本功能在不改写 Moonlight 原生滚轮事件的前提下，提供两项妙控板体验增强：

1. **三指前进 / 后退**（右滑后退、左滑前进）：仅在 Moonlight 位于前台且已认证连接时触发，通过 `CFRunLoopSource` 即时唤醒事件线程发送 `Alt+Left` / `Alt+Right`。
2. **两指滚动行数控制（1～5 行）**：滚动事件本身完全交由 Moonlight 原生转发，以保证浏览器、资源管理器、IDE 与经典 Win32 应用的一致兼容性；Mac 端按两指滑动速度动态请求 Windows 临时调整“每次滚动行数”，停止或断开时自动恢复原值。

## 速度阈值（两指滚动行数）

按触控板高度/秒线性映射到 Windows `1～5` 行（四舍五入取整，配合小幅滞回与 200ms 防抖）：

- `<= 1.4` 高度/秒：保持 **1 行**（日常慢滑/正常阅读精细滚动，不乱加速）
- 约 `1.7` 起：**2 行**
- 约 `2.3` 起：**3 行**
- 约 `2.9` 起：**4 行**
- `>= 3.5`～`3.8` 起：**5 行**（快速大幅扫滑长页面）

## 安全恢复机制

- Windows 端使用独立守护子进程通过 `SystemParametersInfoW(SPI_SETWHEELSCROLLLINES, ..., SPIF_SENDCHANGE)` 临时修改当前会话行数，**绝不写入注册表/用户配置文件**（不使用 `SPIF_UPDATEINIFILE`）。
- 离开 Moonlight、停止滑动超过 500ms、网络断线、超过 1.2 秒未收到续租，或主进程退出/异常结束时，守护进程自动恢复用户原来的滚动行数。
- 多台 Mac 切换或退出托盘时，托盘程序会等待守护进程恢复完成再继续。

## 构建与启动

- **Mac**：运行 `bash scripts/build_mac.sh`，在菜单栏打开 `build/Clipboard Bridge.app`，勾选「键盘快捷键映射」与「两指滚动行数控制」（可选「三指前进/后退」）。
- **Windows**：在 Visual Studio x64 Native Tools Command Prompt 运行 `scripts\build_windows.bat`，在托盘「连接设置」中保持「滚动行数同步」为 `1`。

CLI 启动方式：

```powershell
.\build\clipboard-bridge.exe --listen 100.87.202.121 `
  --key-file "$env:USERPROFILE\.config\clipboard-bridge\pairing.key" --scroll-lines
```

```bash
CB_THREE_FINGER=1 CB_SCROLL_LINES=1 \
./build/clipboard-bridge \
  --connect 100.87.202.121 \
  --key-file "$HOME/.config/clipboard-bridge/pairing.key" \
  --keyboard
```

## 验证

- Mac 端全量回归与 Sanitizer 检查：`bash scripts/test_mac.sh`、`bash scripts/test_desktop_mac.sh`、`bash scripts/build_mac.sh`。
- Windows 端在 Visual Studio x64 Native Tools Command Prompt 运行 `scripts\build_windows.bat`，自动编译并执行 `test_scroll_lines.exe` 及全部协议/网络测试。
