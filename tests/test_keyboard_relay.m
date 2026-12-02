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
static int pid_posts;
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
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskCommand);
        input(kCGEventFlagsChanged, 55, 0);
        assert(emitted == 2 && emitted_keys[0] == 58 && emitted_keys[1] == 58);
        assert(emitted_flags[0] & kCGEventFlagMaskAlternate);
        assert(emitted_flags[1] == 0);
        /* Option+E 映射为 Command+E 并定向投递给 Moonlight PID，不能泄漏到全局热键流。 */
        emitted = 0; pid_posts = 0;
        input(kCGEventFlagsChanged, 58, kCGEventFlagMaskAlternate);
        input(kCGEventKeyDown, 14, kCGEventFlagMaskAlternate); /* keycode 14 = E */
        input(kCGEventKeyUp, 14, kCGEventFlagMaskAlternate);
        input(kCGEventFlagsChanged, 58, 0);
        assert(emitted == 4 && pid_posts == 4);
        assert(emitted_keys[0] == 55 && (emitted_flags[0] & kCGEventFlagMaskCommand));
        assert(emitted_keys[1] == 14 && emitted_types[1] == kCGEventKeyDown && (emitted_flags[1] & kCGEventFlagMaskCommand));
        assert(emitted_keys[2] == 14 && emitted_types[2] == kCGEventKeyUp && (emitted_flags[2] & kCGEventFlagMaskCommand));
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

        /* macOS 原生模式下：Command+Shift+Tab 先释放 Windows Shift，再完整放行直到 Command 松开。 */
        emitted = 0;
        input(kCGEventFlagsChanged, 56, kCGEventFlagMaskShift);
        input(kCGEventFlagsChanged, 55, kCGEventFlagMaskShift | kCGEventFlagMaskCommand);
        CGEventRef tab_down = CGEventCreateKeyboardEvent(event_source, CB_MAC_TAB, true);
        CGEventSetFlags(tab_down, kCGEventFlagMaskShift | kCGEventFlagMaskCommand);
        assert(key_callback((CGEventTapProxy)(uintptr_t)1, kCGEventKeyDown, tab_down, NULL) == tab_down);
        CFRelease(tab_down);
        assert(mac_cmd_tab_active == 1 && forwarded_mods == 0);
        CGEventRef tab_up = CGEventCreateKeyboardEvent(event_source, CB_MAC_TAB, false);
        CGEventSetFlags(tab_up, kCGEventFlagMaskCommand);
        assert(key_callback((CGEventTapProxy)(uintptr_t)1, kCGEventKeyUp, tab_up, NULL) == tab_up);
        CFRelease(tab_up);
        CGEventRef cmd_up = CGEventCreateKeyboardEvent(event_source, 55, false);
        CGEventSetType(cmd_up, kCGEventFlagsChanged);
        CGEventSetFlags(cmd_up, 0);
        assert(key_callback((CGEventTapProxy)(uintptr_t)1, kCGEventFlagsChanged, cmd_up, NULL) == cmd_up);
        CFRelease(cmd_up);
        assert(mac_cmd_tab_active == 0 && !wait_neutral);
        /* 放行期间绝不向 Windows 补发 Alt 点击。 */
        for (int i = 0; i < emitted; ++i) assert(!(emitted_flags[i] & kCGEventFlagMaskAlternate));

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

        CFRelease(event_source); event_source = NULL;
        puts("Mac command event relay tests passed");
    }
}
