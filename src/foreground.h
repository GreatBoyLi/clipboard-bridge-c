#ifndef CB_FOREGROUND_H
#define CB_FOREGROUND_H

/*
 * Windows 前台程序分类：告诉 Mac 当前是否为终端类程序，
 * 让 ⌘C / ⌘X / ⌘V 自动选择 Insert 组合或 Ctrl 组合。
 */
#ifdef _WIN32
/* 读取 %LOCALAPPDATA%\ClipboardBridge\terminal-apps.txt；文件不存在时写入带说明的模板。 */
void cb_foreground_init(void);
/* 1=终端类，0=其它程序。无法判断时（如管理员权限窗口）按终端处理，与旧行为一致。 */
int cb_foreground_is_terminal(void);
#else
static inline void cb_foreground_init(void) { }
static inline int cb_foreground_is_terminal(void) { return 1; }
#endif

#endif
