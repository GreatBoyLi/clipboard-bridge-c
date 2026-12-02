# Moonlight 键盘映射（Mac 可选功能）

Windows 继续运行现有剪贴板程序即可，通信协议没有变化。Mac 端按键转换后由官方 Moonlight 转发给 Windows，程序没有接管鼠标、妙控板、滚动或视频。

## 启用

关闭原来的键盘映射软件，退出旧的 Mac 桥接进程，然后重新编译：

```sh
bash scripts/build_mac.sh
```

在 macOS「系统设置 → 隐私与安全性 → 辅助功能」中，允许启动此程序的终端应用控制电脑，例如 Terminal 或 iTerm；若系统要求授予程序本身权限，按系统提示授权。授权后重启终端和程序。程序不会自动修改权限。

```sh
./build/clipboard-bridge \
  --connect 100.87.202.121 \
  --key-file "$HOME/.config/clipboard-bridge/pairing.key" \
  --keyboard
```

不加 `--keyboard` 时只同步剪贴板，不安装键盘监听。只有桥接已经认证且官方 Moonlight 位于前台时才映射，其他 Mac 应用沿用原来的按键。

## 规则

总原则：**Command + 任意键默认按 Ctrl 发送**（⌘W、⌘1~9、⌘N、⌘L、⌘P 等无需单独配置），只保留下表中的例外。

### 修饰键

| Mac 按键 | Windows 按键 |
| --- | --- |
| Control | Ctrl |
| Option | Win（单按一次 = 打开开始菜单） |
| Command | Ctrl（单按不发送任何键，避免激活菜单栏导致输入框失焦） |
| Shift | Shift |
| Control + Command | Ctrl + Alt |

### Command 例外

| Mac 按键 | Windows 效果 |
| --- | --- |
| ⌘C / ⌘X / ⌘V | 按 Windows 前台程序自动选择，见下方「复制、剪切、粘贴」 |
| ⇧⌘Z | Ctrl+Y（重做） |
| ⌘Tab / ⇧⌘Tab | Alt+Tab；按住 ⌘ 期间方向键也随 Alt 发送，可在切换栏中选择 |
| ⌘Q | Alt+F4（关闭当前程序） |
| ⌘M / ⌘H | 最小化当前窗口（Alt+Space，再按 N） |
| ⌘\` | Alt+Esc（在窗口之间切换） |

### 文字编辑（Mac 习惯）

| Mac 按键 | Windows 效果 |
| --- | --- |
| ⌘← / ⌘→ | Home / End（行首 / 行尾） |
| ⌘↑ / ⌘↓ | Ctrl+Home / Ctrl+End（文档开头 / 结尾） |
| ⌥← / ⌥→ | Ctrl+← / Ctrl+→（按单词跳） |
| ⌘⌫ | 删到行首（Shift+Home，再 Backspace） |
| fn⌘⌫ | 删到行尾（Shift+End，再 Delete） |
| ⌥⌫ / fn⌥⌫ | Ctrl+Backspace / Ctrl+Delete（按单词删除） |
| 以上加 ⇧ | 边移动边选中 |

### 窗口与桌面

| Mac 按键 | Windows 效果 |
| --- | --- |
| ⌃⌥← / → / ↑ / ↓ | Win + 方向键（窗口分屏、最大化、还原） |
| ⌃↑ | Win+Tab（任务视图） |
| ⌃← / ⌃→ | Win+Ctrl+← / →（切换虚拟桌面） |
| ⌥ + 其它键 | Win + 该键，例如 ⌥E 打开资源管理器 |

### 复制、剪切、粘贴

Windows 端监听前台窗口，一切换就告诉 Mac 当前是不是终端类程序，Mac 据此选择组合（按键仍经 Moonlight 发送，打字和粘贴顺序不会乱）：

| Windows 前台 | ⌘C | ⌘X | ⌘V |
| --- | --- | --- | --- |
| 终端类 | Ctrl+Insert | Shift+Delete | Shift+Insert |
| 其它程序 | Ctrl+C | Ctrl+X | Ctrl+V |
| 尚未判断 / 旧版 Windows | Ctrl+Insert | Ctrl+X | Shift+Insert |

- 终端类默认包括：Windows Terminal、cmd、PowerShell、WSL、Git Bash、MobaXterm、Xshell、PuTTY 等终端，以及 VS Code、Cursor、PyCharm、IntelliJ IDEA 等 VS Code / JetBrains 系编辑器。
- 可在 Windows 的 `%LOCALAPPDATA%\ClipboardBridge\terminal-apps.txt` 增删（首次连接时自动生成模板；每行一个程序名，`!程序名` 表示移除内置项；重启同步程序后生效）。
- 以管理员身份运行的窗口无法读取程序名，按终端类处理。
- ⌘V 仍会先等 Mac 新复制的内容同步完成再粘贴；`Control+C` 始终是真正的 Ctrl+C，可用来中断终端里的程序。

### 留给 Mac 处理（不发给 Windows）

| Mac 按键 | 效果 |
| --- | --- |
| ⌘Space | Mac Spotlight |
| ⌥A | Mac 上的截图软件 |
| ⇧⌘3 / ⇧⌘4 / ⇧⌘5 | Mac 自带截图 |
| ⇧⌘W | 打开并切到 Mac 微信 |
| ⇧⌘E | 打开并切到 Mac QQ |

按下这些组合时，程序先让 Moonlight 交出键盘焦点（画面不切走），再把快捷键交给 macOS，所以 Mac 上第三方软件的全局快捷键也能收到。Spotlight 或截图软件关闭后会自动切回 Moonlight；系统自带的 ⇧⌘4 框选结束后，需要点一下 Moonlight 窗口继续操作。

可在 `~/.config/clipboard-bridge/mac-hotkeys.conf` 自行增删（首次连接时自动生成带说明的模板，修改后断开再连接生效）：

```text
ctrl+cmd+a                          # 交给 macOS
shift+cmd+d = com.tencent.WeWorkMac # 打开并切到该 Mac 应用
!opt+a                              # 取消默认，改为发给 Windows
```

某些编辑器使用 Ctrl+Shift+Z 重做，可在启动参数末尾添加 `--redo ctrl-shift-z`，默认是 `--redo ctrl-y`。

### Command+Tab 切换 Windows / Mac 窗口

- 在 Mac 菜单栏勾选 **「Command+Tab 切换 Windows 窗口（⌃⌥Tab）」**（或 CLI 设 `CB_CMD_TAB_WIN=1`，默认开启）时，在 Moonlight 中按 `Command+Tab`（及 `Command+Shift+Tab`）映射为 Windows 的 `Alt+Tab`；
- 取消勾选（或 `CB_CMD_TAB_WIN=0`）时，在 Moonlight 中按 `Command+Tab` / `Command+Shift+Tab` 会先让 Moonlight 释放快捷键锁（不切走画面）并直接唤起 **macOS 原生应用切换栏**，可按住 `Command` 继续连按 `Tab` / 方向键挑选任意 Mac 应用，松开 `Command` 完成切换（纯 CLI 模式下回退为直接切回上一个 Mac 应用）；其他快捷键（如 `⌘C/⌘V`、`Option+E`、滚动）照常作用于 Windows；
- 在 Moonlight 中可随时按 **`Control + Option + Tab`**（`⌃⌥Tab`）实时切换两种模式，无需断开重连，菜单栏勾选状态会自动同步。
- **Moonlight 设置请保持「捕获系统快捷键（Capture system keyboard shortcuts）」开启（Always 或 In Fullscreen）**，确保 `Option` → Windows `Win` 键转发始终正常。

⌘V 使用 Windows 当前剪贴板，不会强制重发 Mac 的旧文字。Mac 有新复制的文字或图片待同步时，先等全部待发送内容确认写入，再执行 Shift+Insert；没有新内容时直接执行。这允许在 Windows 内部使用 ⌘C/V 复制和粘贴文件（目标应用需支持 Insert 组合）。Mac 与 Windows 之间已支持[图片及附带纯文本同步](images.md)，文件跨设备传输仍未实现。

连接建立前已有的 Mac 文字不会自动发送，需要重新复制。断线、确认超时、剪贴板读取失败或离开 Moonlight 会取消尚未执行的粘贴，不在重连后重放。

## 验证与边界

先进入 Moonlight 串流画面，松开全部修饰键再测试。确认 Moonlight 允许捕获系统快捷键，否则 Option 转换出的 Win 键可能无法转发。安全输入模式和其他键盘拦截工具可能阻止事件监听。

建议用 Windows 文本编辑器验证复制、粘贴、撤销、重做，再在终端验证 Control+C；Ctrl+Insert/Shift+Insert 的支持由应用决定。切换回 Mac 应用，确认 Command+C/V 仍正常；粘贴等待期间断开连接，确认不会迟到执行。左右修饰键目前合并处理。

```sh
bash scripts/test_mac.sh
```

自动测试覆盖协议、回环网络、修饰键和组合键按下/松开状态、保留 Windows 原生剪贴板、等待所有待同步内容的正确 ACK、错误 ACK/断线取消。它不模拟真实 Moonlight 或 Windows 应用，最终输入手感及应用兼容性需要两端实机验证。

前台识别通过 macOS 进程管理器直接查询当前前台 PID，不依赖终端程序未运行的 AppKit 主事件循环，也不依赖 AXFocusedApplication 查询。系统查询失败时暂停映射，避免使用过期焦点影响其他应用。使用的进程接口已被苹果标为弃用，但在当前 macOS 上已验证可用；未来系统兼容性需继续检查。新增的模拟焦点测试覆盖终端 → Moonlight → 其他应用以及断线和查询失败。

当前尚未映射 Command+W。Windows 浏览器通常使用 Ctrl+W 关闭当前标签页，而 Alt+F4 关闭当前窗口；两者不应直接混为一谈。
