#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#include <assert.h>
/* 模拟主线程不运行事件循环时的旧缓存，以及直接前台进程查询。 */
@interface TestApp : NSObject
@property pid_t pid;
+ (instancetype)runningApplicationWithProcessIdentifier:(pid_t)pid;
- (NSString *)bundleIdentifier;
- (pid_t)processIdentifier;
@end
@implementation TestApp
+ (instancetype)runningApplicationWithProcessIdentifier:(pid_t)pid {
    TestApp *app = [TestApp new]; app.pid = pid; return app;
}
- (NSString *)bundleIdentifier { return self.pid == 200 ? @"com.moonlight-stream.Moonlight" : @"com.apple.Terminal"; }
- (pid_t)processIdentifier { return self.pid; }
@end
@interface TestWorkspace : NSObject
+ (instancetype)sharedWorkspace;
- (TestApp *)frontmostApplication;
@end
@implementation TestWorkspace
+ (instancetype)sharedWorkspace { return [TestWorkspace new]; }
- (TestApp *)frontmostApplication { return [TestApp runningApplicationWithProcessIdentifier:100]; }
@end
static int focus_pid = 100, query_fail;
static CGEventFlags test_flags(CGEventSourceStateID state) { (void)state; return 0; }
#define CGEventSourceFlagsState test_flags
/* 模拟直接进程查询，前台 PID 会变化，不受旧工作区缓存影响。 */
static OSErr test_front(ProcessSerialNumber *psn) {
    if (query_fail) return procNotFound;
    psn->highLongOfPSN = 0;
    psn->lowLongOfPSN = (UInt32)focus_pid;
    return noErr;
}
static OSStatus test_process_pid(const ProcessSerialNumber *psn, pid_t *pid) {
    *pid = (pid_t)psn->lowLongOfPSN; return noErr;
}
#define GetFrontProcess test_front
#define GetProcessPID test_process_pid
#define NSRunningApplication TestApp
#define NSWorkspace TestWorkspace
/* 截获输出，不把测试按键发给任何真实应用。 */
static int emitted, reject_alt = 1;
static unsigned short emitted_keys[32];
static CGEventFlags emitted_flags[32];
static CGEventType emitted_types[32];
static void record_event(CGEventRef event) {
    assert(emitted < 32);
    CGEventFlags flags = CGEventGetFlags(event);
    if (reject_alt) assert(!(flags & kCGEventFlagMaskAlternate));
    emitted_keys[emitted] = (unsigned short)CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
    emitted_flags[emitted] = flags;
    emitted_types[emitted++] = CGEventGetType(event);
}
static int pid_posts, mac_switches, last_switched_reverse;
static pid_t last_switched_from, last_switched_to;
static void test_activate_mac(pid_t moonlight_pid, int reverse, pid_t preferred_pid) {
    ++mac_switches;
    last_switched_from = moonlight_pid;
    last_switched_reverse = reverse;
    last_switched_to = preferred_pid;
}
#define cb_activate_mac_app test_activate_mac
static int hotkey_calls;
static uint16_t hotkey_key;
static CGEventFlags hotkey_flags;
static char hotkey_bundle[128];
static void test_hotkey_action(pid_t moonlight_pid, uint16_t key, CGEventFlags flags, const char *bundle) {
    assert(moonlight_pid == 200);
    ++hotkey_calls;
    hotkey_key = key;
    hotkey_flags = flags;
    snprintf(hotkey_bundle, sizeof(hotkey_bundle), "%s", bundle ? bundle : "");
}
#define cb_mac_hotkey_action test_hotkey_action
static void test_post_pid(pid_t pid, CGEventRef event) {
    assert(pid == 200);
    assert(CGEventGetIntegerValueField(event, kCGEventSourceUserData) == 0x43424b45LL);
    ++pid_posts;
    record_event(event);
}
#define CGEventTapPostEvent(p, e) assert(0)
#define CGEventPostToPid test_post_pid
#include "../src/keyboard_macos.m"
static void input(CGEventType type, CGKeyCode key, CGEventFlags flags) {
    CGEventRef event = CGEventCreateKeyboardEvent(event_source, key, type != kCGEventKeyUp);
    assert(event);
    CGEventSetType(event, type); CGEventSetFlags(event, flags);
    assert(key_callback((CGEventTapProxy)(uintptr_t)1, type, event, NULL) == NULL);
    CFRelease(event);
}
int main(void) {
    @autoreleasepool {
        focus_pid = 200; cb_keyboard_connected(1);
        event_source = CGEventSourceCreate(kCGEventSourceStatePrivate);
        assert(event_source);
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        assert(emitted == 0); // Command 尚未决定用途，不能先发 Alt。
        input(kCGEventKeyDown, CB_MAC_C, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_C, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 4);
        assert(emitted_keys[0] == 59 && (emitted_flags[0] & kCGEventFlagMaskControl));
        assert(emitted_keys[1] == CB_MAC_INSERT && emitted_types[1] == kCGEventKeyDown);
        assert(emitted_keys[2] == CB_MAC_INSERT && emitted_types[2] == kCGEventKeyUp);
        assert(emitted_keys[3] == 59 && emitted_flags[3] == 0);
        emitted = 0;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_V, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_V, kCGEventFlagMaskCommand);
        assert(emitted == 0 && paste_phase == 1);
        /* 请求只交接状态，不读取 Mac 的旧文字；无待同步文字也能原生粘贴。 */
        assert(cb_keyboard_take_paste() == 1 && paste_phase == 2);
        assert(cb_keyboard_take_paste() == 0);
        cb_keyboard_finish_paste(1);
        timer_callback(NULL, NULL);
        assert(emitted == 4 && emitted_keys[0] == 56);
        assert(emitted_keys[1] == CB_MAC_INSERT && emitted_types[1] == kCGEventKeyDown);
        assert(emitted_keys[2] == CB_MAC_INSERT && emitted_types[2] == kCGEventKeyUp);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 4); // 松开 Command 不再发送迟到的 Alt。
        /* Windows 前台是普通程序时，⌘C → Ctrl+C，⌘V → Ctrl+V。 */
        cb_keyboard_set_windows_terminal(0);
        emitted = 0;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_C, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_C, kCGEventFlagMaskCommand);
        assert(emitted == 4 && emitted_keys[1] == CB_MAC_C && emitted_flags[1] == kCGEventFlagMaskControl);
        input(kCGEventKeyDown, CB_MAC_V, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_V, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(cb_keyboard_take_paste() == 1);
        cb_keyboard_finish_paste(1);
        emitted = 0;
        timer_callback(NULL, NULL);
        assert(emitted == 4 && emitted_keys[0] == 59 && (emitted_flags[0] & kCGEventFlagMaskControl));
        assert(emitted_keys[1] == CB_MAC_V && emitted_types[1] == kCGEventKeyDown);
        assert(emitted_keys[3] == 59 && emitted_flags[3] == 0);
        /* 回到未知状态（断线或旧版 Windows）后恢复 Insert 组合。 */
        cb_keyboard_set_windows_terminal(-1);
        assert(clipboard_mode() == CB_CLIP_UNKNOWN);
        emitted = 0;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_A, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_A, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 4);
        assert(emitted_keys[0] == 59 && (emitted_flags[0] & kCGEventFlagMaskControl));
        assert(emitted_keys[1] == CB_MAC_A && emitted_types[1] == kCGEventKeyDown);
        assert(emitted_keys[2] == CB_MAC_A && emitted_types[2] == kCGEventKeyUp);
        assert(emitted_keys[3] == 59 && emitted_flags[3] == 0);
        /* 新组合全部生成 Ctrl 按下 → 原键按下/松开 → Ctrl 松开，不包含 Alt。 */
        const CGKeyCode common[] = {CB_MAC_S, CB_MAC_F, CB_MAC_X, CB_MAC_T, CB_MAC_R};
        for (unsigned i = 0; i < sizeof(common) / sizeof(common[0]); ++i) {
            emitted = 0;
            input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
            input(kCGEventKeyDown, common[i], kCGEventFlagMaskCommand);
            input(kCGEventKeyUp, common[i], kCGEventFlagMaskCommand);
            input(kCGEventFlagsChanged, 55, 0);
            assert(emitted == 4);
            assert(emitted_keys[0] == 59 && (emitted_flags[0] & kCGEventFlagMaskControl));
            assert(emitted_keys[1] == common[i] && emitted_types[1] == kCGEventKeyDown);
            assert(emitted_keys[2] == common[i] && emitted_types[2] == kCGEventKeyUp);
            assert(emitted_keys[3] == 59 && emitted_flags[3] == 0);
        }
        emitted = 0; reject_alt = 0;
        /* 单按 Command 不发送任何键，避免激活 Windows 菜单栏。 */
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 0);
        /* 单按 Option 仍是一次 Win（打开开始菜单）。 */
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskAlternate);
        assert(emitted == 0);
        input(kCGEventFlagsChanged, 58, 0);
        assert(emitted == 2 && emitted_keys[0] == 55 && emitted_keys[1] == 55);
        assert(emitted_flags[0] & kCGEventFlagMaskCommand);
        assert(emitted_flags[1] == 0);
        /* Option+E 映射为 Command+E 并定向投递给 Moonlight PID，不能泄漏到全局热键流。 */
        emitted = 0; pid_posts = 0;
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskAlternate);
        input(kCGEventKeyDown, 14, kCGEventFlagMaskAlternate); /* keycode 14 = E */
        input(kCGEventKeyUp, 14, kCGEventFlagMaskAlternate);
        input(kCGEventFlagsChanged, 58, 0);
        assert(emitted == 4 && pid_posts == 4);
        assert(emitted_keys[0] == 55 && (emitted_flags[0] & kCGEventFlagMaskCommand));
        /* E 本身不带 Command 标记：Moonlight 已由上一个修饰键事件得知 Win 按住，
         * Mac 上的全局快捷键工具则看不到「⌘E」。 */
        assert(emitted_keys[1] == 14 && emitted_types[1] == kCGEventKeyDown && !(emitted_flags[1] & kCGEventFlagMaskCommand));
        assert(emitted_keys[2] == 14 && emitted_types[2] == kCGEventKeyUp && !(emitted_flags[2] & kCGEventFlagMaskCommand));
        assert(emitted_keys[3] == 55 && emitted_flags[3] == 0);
        /* 带本程序合成标记的事件必须直接放行，防止二次反转。 */
        CGEventRef tagged = CGEventCreateKeyboardEvent(event_source, 14, true);
        CGEventSetFlags(tagged, kCGEventFlagMaskCommand);
        CGEventSetIntegerValueField(tagged, kCGEventSourceUserData, CB_SYNTHETIC_KEY_TAG);
        assert(key_callback((CGEventTapProxy)(uintptr_t)1, kCGEventKeyDown, tagged, NULL) == tagged);
        CFRelease(tagged);

        /* Command+Tab 切换 Windows / macOS 模式及 Ctrl+Option+Tab 实时热键。 */
        cmd_tab_windows = 1; mac_cmd_tab_active = 0; emitted = 0;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_TAB, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_TAB, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 4);
        assert(emitted_keys[0] == 58 && (emitted_flags[0] & kCGEventFlagMaskAlternate));
        assert(emitted_keys[1] == CB_MAC_TAB && emitted_types[1] == kCGEventKeyDown);
        assert(emitted_keys[2] == CB_MAC_TAB && emitted_types[2] == kCGEventKeyUp);
        assert(emitted_keys[3] == 58 && emitted_flags[3] == 0);

        /* 按 Ctrl+Option+Tab 热键切换到 macOS 原生模式，Tab 本身被吞掉不发给 Windows。 */
        emitted = 0;
        input(kCGEventFlagsChanged, 59, kCGEventFlagMaskControl);
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskControl | kCGEventFlagMaskAlternate);
        input(kCGEventKeyDown, CB_MAC_TAB, kCGEventFlagMaskControl | kCGEventFlagMaskAlternate);
        input(kCGEventKeyUp, CB_MAC_TAB, kCGEventFlagMaskControl | kCGEventFlagMaskAlternate);
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskControl);
        input(kCGEventFlagsChanged, 59, 0);
        assert(cmd_tab_windows == 0);
        for (int i = 0; i < emitted; ++i) assert(emitted_keys[i] != CB_MAC_TAB);

        /* macOS 模式下：记录上一个 Mac 应用，按 Command+Shift+Tab 先释放 Windows Shift 再直接切回 Mac 应用。 */
        focus_pid = 100; assert(!check_context());
        assert(previous_mac_pid == 100);
        focus_pid = 200; assert(check_context());
        emitted = 0; mac_switches = 0;
        input(kCGEventFlagsChanged, 56, kCGEventFlagMaskShift);
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskShift | kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_TAB, kCGEventFlagMaskShift | kCGEventFlagMaskCommand);
        assert(mac_cmd_tab_active == 1 && forwarded_mods == 0);
        assert(mac_switches == 1 && last_switched_from == 200 &&
               last_switched_reverse == 1 && last_switched_to == 100);
        input(kCGEventKeyUp, CB_MAC_TAB, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(mac_cmd_tab_active == 0 && !wait_neutral);
        /* 切换期间绝不向 Windows 补发 Alt 或 Tab。 */
        for (int i = 0; i < emitted; ++i) {
            assert(!(emitted_flags[i] & kCGEventFlagMaskAlternate));
            assert(emitted_keys[i] != CB_MAC_TAB);
        }

        /* 其余快捷键（如 Command+C）照常映射给 Windows。 */
        emitted = 0; reject_alt = 1;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_C, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_C, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 4 && emitted_keys[1] == CB_MAC_INSERT);

        /* 再次按 Ctrl+Option+Tab 切回 Windows 模式。 */
        reject_alt = 0;
        input(kCGEventFlagsChanged, 59, kCGEventFlagMaskControl);
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskControl | kCGEventFlagMaskAlternate);
        input(kCGEventKeyDown, CB_MAC_TAB, kCGEventFlagMaskControl | kCGEventFlagMaskAlternate);
        input(kCGEventKeyUp, CB_MAC_TAB, kCGEventFlagMaskControl | kCGEventFlagMaskAlternate);
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskControl);
        input(kCGEventFlagsChanged, 59, 0);
        assert(cmd_tab_windows == 1);

        /* ⌘W、⌘1：默认按 Ctrl 发送（关闭 / 切换浏览器标签）。 */
        const CGKeyCode tab_keys[] = {CB_MAC_W, 18 /* 1 */, 25 /* 9 */};
        for (unsigned i = 0; i < sizeof(tab_keys) / sizeof(tab_keys[0]); ++i) {
            emitted = 0;
            input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
            input(kCGEventKeyDown, tab_keys[i], kCGEventFlagMaskCommand);
            input(kCGEventKeyUp, tab_keys[i], kCGEventFlagMaskCommand);
            input(kCGEventFlagsChanged, 55, 0);
            assert(emitted == 4);
            assert(emitted_keys[0] == 59 && (emitted_flags[0] & kCGEventFlagMaskControl));
            assert(emitted_keys[1] == tab_keys[i] && emitted_flags[1] == kCGEventFlagMaskControl);
            assert(emitted_keys[3] == 59 && emitted_flags[3] == 0);
        }

        /* ⌘M：Alt+Space 打开窗口菜单，再按 N 最小化；M 本身不发给 Windows。 */
        emitted = 0;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_M, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_M, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 6);
        assert(emitted_keys[0] == 58 && (emitted_flags[0] & kCGEventFlagMaskAlternate));
        assert(emitted_keys[1] == CB_MAC_SPACE && emitted_types[1] == kCGEventKeyDown);
        assert(emitted_keys[2] == CB_MAC_SPACE && emitted_types[2] == kCGEventKeyUp);
        assert(emitted_keys[3] == 58 && emitted_flags[3] == 0);
        assert(emitted_keys[4] == CB_MAC_N && emitted_flags[4] == 0);
        assert(emitted_keys[5] == CB_MAC_N && emitted_types[5] == kCGEventKeyUp);

        /* ⌘⌫：Shift+Home 选中到行首，再 Backspace 删除。 */
        emitted = 0;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_BACKSPACE, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_BACKSPACE, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 6);
        assert(emitted_keys[0] == 56 && (emitted_flags[0] & kCGEventFlagMaskShift));
        assert(emitted_keys[1] == CB_MAC_HOME && (emitted_flags[1] & kCGEventFlagMaskShift));
        assert(emitted_keys[3] == 56 && emitted_flags[3] == 0);
        assert(emitted_keys[4] == CB_MAC_BACKSPACE && emitted_flags[4] == 0);

        /* ⌘←：Home，不带任何修饰键。 */
        emitted = 0;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_LEFT, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_LEFT, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 2 && emitted_keys[0] == CB_MAC_HOME && emitted_flags[0] == 0);

        /* ⌥←：Ctrl+←（按单词跳），松开 Option 不触发开始菜单。 */
        emitted = 0;
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskAlternate);
        input(kCGEventKeyDown, CB_MAC_LEFT, kCGEventFlagMaskAlternate);
        input(kCGEventKeyUp, CB_MAC_LEFT, kCGEventFlagMaskAlternate);
        input(kCGEventFlagsChanged, 58, 0);
        assert(emitted == 4);
        assert(emitted_keys[0] == 59 && (emitted_flags[0] & kCGEventFlagMaskControl));
        assert(emitted_keys[1] == CB_MAC_LEFT && emitted_flags[1] == kCGEventFlagMaskControl);
        assert(emitted_keys[3] == 59 && emitted_flags[3] == 0);

        /* 留给 Mac 的快捷键：不向 Windows 发送按键，交给 Mac 处理。 */
        cb_hotkeys_defaults(&mac_hotkeys);
        emitted = 0; hotkey_calls = 0;
        input(kCGEventFlagsChanged, 56, kCGEventFlagMaskShift);
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskShift | kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_W, kCGEventFlagMaskShift | kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_W, kCGEventFlagMaskShift | kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskShift);
        input(kCGEventFlagsChanged, 56, 0);
        assert(hotkey_calls == 1 && hotkey_key == CB_MAC_W);
        assert(strcmp(hotkey_bundle, "com.tencent.xinWeChat") == 0);
        for (int i = 0; i < emitted; ++i) assert(emitted_keys[i] != CB_MAC_W);
        assert(forwarded_mods == 0);

        emitted = 0; hotkey_calls = 0;
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskAlternate);
        input(kCGEventKeyDown, CB_MAC_A, kCGEventFlagMaskAlternate);
        input(kCGEventKeyUp, CB_MAC_A, kCGEventFlagMaskAlternate);
        input(kCGEventFlagsChanged, 58, 0);
        assert(hotkey_calls == 1 && hotkey_key == CB_MAC_A && hotkey_bundle[0] == 0);
        assert(hotkey_flags == kCGEventFlagMaskAlternate);
        assert(emitted == 0); /* 既不发 A，也不在松开 Option 时补发 Win。 */

        emitted = 0; hotkey_calls = 0;
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventKeyDown, CB_MAC_SPACE, kCGEventFlagMaskCommand);
        input(kCGEventKeyUp, CB_MAC_SPACE, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(hotkey_calls == 1 && hotkey_key == CB_MAC_SPACE && emitted == 0);

        CFRelease(event_source); event_source = NULL;
        puts("Mac command event relay tests passed");
    }
}
