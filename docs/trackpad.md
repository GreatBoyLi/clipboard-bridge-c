# 妙控板：三指导航与 120Hz 原生比例平滑滚动

本版本已用 **端到端 120Hz 平滑滚动引擎** 替换旧版的“动态修改 Windows 系统滚动行数（1~5 行）”方案，彻底消除双重加速、阶梯换档跳变、200ms 冷却锁以及 `WM_SETTINGCHANGE` 全局广播卡顿。

## 工作原理

1. **Mac 端精确拦截触控板滚轮**：
   - 当官方 Moonlight 位于前台、连接已认证、Windows 端声明就绪且输入来自触控板连续滚动（`IsContinuous == 1`）时拦截 `kCGEventScrollWheel`：
     - **无修饰键**：直接提取垂直 + 水平原生亚像素增量及触摸/惯性阶段；
     - **`Shift` + 上下滚动**（如 draw.io / 表格横向平移）：自动还原 macOS 交换到 `Axis2` 的位移，走同样精准的 120Hz 平滑滚轮通道；
     - **`Control` + 上下滚动**（如 draw.io / 浏览器 / 编辑器缩放）：屏蔽松手惯性并在抬手时立刻发 `STOP`，配合 Windows 端每档标准 `±120` 步进累加，杜绝缩放过冲和乱跳；
     - **外接实体鼠标滚轮**及 **`Option`/`Command` + 滚动**全部原样透传给 Moonlight。
   - **三指前进/后退**（右滑后退、左滑前进）通过 `CFRunLoopSource` 即时唤醒事件线程，消除原来的 0~50ms 定时器延迟。

2. **低延迟 UDP 快车道（自动 TCP 回退）**：
   - 剪贴板文字/图片/文件传输仍走原有 TCP 连接，不会阻塞滚动。
   - 认证后 Windows 在同一绑定 IP 和端口上开启非阻塞 UDP 套接字并生成 64 位随机令牌；Mac 探测成功后，触控板事件在回调内直接发出 28 字节认证 UDP 数据报（零轮询等待）。
   - 若网络环境屏蔽 UDP，自动无感使用 `TCP_NODELAY` + 即时唤醒管道回退传输。

3. **Windows 端 120Hz 去抖注入引擎（零系统设置副作用）**：
   - **绝不修改 Windows 系统滚动行数**，不再启动独立恢复守护进程；仅只读获取 `SPI_GETWHEELSCROLLLINES` / `SPI_GETWHEELSCROLLCHARS` 用于 1:1 像素比例归一化。
   - 独立高优先级线程使用高精度定时器（`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`），空闲时 0% CPU 阻塞等待，首包到达立即输出第一拍。
   - **应用自适应节拍**：浏览器/VS Code 等现代应用以 **120Hz、最小 ±1 亚像素粒度**注入；当鼠标位于 PyCharm/IntelliJ 等 Java Swing（`SunAwt*`）窗口时，自动切换为 **60Hz + 合并有效步长（≥8 单位）**，避免高频微增量冲刷单线程 EDT 导致卡顿，同时保持总位移 100% 守恒。
   - **整行模式**：资源管理器、文件选择对话框、桌面、注册表编辑器及老式 Win32 列表/树/文本控件只能按整行滚动，收到不足一行的滚轮量会丢弃或攒成突然跳动。鼠标位于这些窗口时改为 60Hz、每次只输出正好整行的量（`120 / 系统每格行数`），停手后不足一行的余量四舍五入，总距离误差不超过半行。
   - 触摸期间采用极短去抖时间常数（14ms / Java 20ms）抹平网络包聚簇同时保持跟手；惯性期间采用 22ms / 28ms 滤波；收到 `MayBegin / Began`（手指轻触触控板）或反向滑动、离开 Moonlight、断线时**瞬间清空残余缓冲**，实现 Mac 级一碰即停。
   - 通过 `SendInput(MOUSEEVENTF_WHEEL / MOUSEEVENTF_HWHEEL)` 以最小 `±1` 亚像素粒度注入，垂直与水平双指滚动均支持。

## 构建与启动

两端均需更新源码并重新编译（停止旧进程后编译）：

- **Mac**：运行 `bash scripts/build_mac.sh`，在菜单栏打开 `build/Clipboard Bridge.app`，确认勾选「键盘快捷键映射」与「两指平滑滚动」（可选「三指前进/后退」）。
- **Windows**：在 Visual Studio x64 Native Tools Command Prompt 运行 `scripts\build_windows.bat`，在托盘程序「连接设置」保持平滑滚动同步为 `1`。

CLI 启动方式保持兼容：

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

### 可选微调参数

- `CB_SCROLL_SCALE`（Mac 端环境变量，默认 `1.0`，允许范围 `0.1`～`5.0`）：默认为 1:1 贴近 Mac 原生像素位移。若觉得略快可设为 `0.8`，略慢可设为 `1.2`。
- `CB_SCROLL_INVERT`（Mac 端环境变量或菜单栏勾选「反转滚动方向」）：一键切换自然/传统滚动方向。
- 兼容别名：Mac 支持 `CB_SMOOTH_SCROLL=1`（等同 `CB_SCROLL_LINES=1`），Windows 支持 `--smooth-scroll`（等同 `--scroll-lines`）。

## 注意事项与边界

- **管理员窗口（UIPI）**：与 Caps Lock 映射相同，非管理员运行 `clipboard-bridge.exe` 时无法向“以管理员身份运行”的窗口（如任务管理器）注入滚动；浏览器、VS Code、资源管理器、Office、微信等日常应用均正常。
- **浏览器自带平滑滚动**：Chrome / Edge 默认开启 Smooth Scrolling，如希望极致的零延迟跟手感，可在 `chrome://flags/#smooth-scrolling` 中关闭对比体验。
- **无需 Private API（仅滚动时）**：仅开启「两指平滑滚动」而关闭「三指前进/后退」时，Mac 端不再加载私有 `MultitouchSupport.framework`，完全基于公开 `CGEventTap`。

## 验证

- Mac 端全量回归与 Sanitizer 检查：`bash scripts/test_mac.sh`、`bash scripts/test_desktop_mac.sh`、`bash scripts/build_mac.sh`。
- Windows 端在 Visual Studio x64 Native Tools Command Prompt 运行 `scripts\build_windows.bat`，自动编译并执行 `test_scroll_engine.exe` 及全部协议/网络测试。
