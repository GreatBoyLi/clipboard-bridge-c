#include "mac_hotkeys.h"
#include "keyboard_map.h"
#include <ctype.h>
#include <string.h>

typedef struct { const char *name; uint16_t key; } key_name;

/* ANSI 布局的 macOS 虚拟键码。 */
static const key_name key_names[] = {
    {"a", 0}, {"b", 11}, {"c", 8}, {"d", 2}, {"e", 14}, {"f", 3}, {"g", 5},
    {"h", 4}, {"i", 34}, {"j", 38}, {"k", 40}, {"l", 37}, {"m", 46}, {"n", 45},
    {"o", 31}, {"p", 35}, {"q", 12}, {"r", 15}, {"s", 1}, {"t", 17}, {"u", 32},
    {"v", 9}, {"w", 13}, {"x", 7}, {"y", 16}, {"z", 6},
    {"0", 29}, {"1", 18}, {"2", 19}, {"3", 20}, {"4", 21}, {"5", 23},
    {"6", 22}, {"7", 26}, {"8", 28}, {"9", 25},
    {"space", 49}, {"tab", 48}, {"return", 36}, {"enter", 36},
    {"esc", 53}, {"escape", 53}, {"grave", 50}, {"`", 50},
    {"-", 27}, {"minus", 27}, {"=", 24}, {"equal", 24},
    {"[", 33}, {"]", 30}, {";", 41}, {"'", 39}, {",", 43}, {".", 47},
    {"/", 44}, {"\\", 42},
    {"f1", 122}, {"f2", 120}, {"f3", 99}, {"f4", 118}, {"f5", 96}, {"f6", 97},
    {"f7", 98}, {"f8", 100}, {"f9", 101}, {"f10", 109}, {"f11", 103}, {"f12", 111},
    {"left", 123}, {"right", 124}, {"down", 125}, {"up", 126},
};

typedef struct { const char *name; unsigned mod; } mod_name;
static const mod_name mod_names[] = {
    {"cmd", CB_MOD_COMMAND}, {"command", CB_MOD_COMMAND},
    {"shift", CB_MOD_SHIFT},
    {"opt", CB_MOD_OPTION}, {"option", CB_MOD_OPTION}, {"alt", CB_MOD_OPTION},
    {"ctrl", CB_MOD_CONTROL}, {"control", CB_MOD_CONTROL},
};

/* Mac 修饰键符号的 UTF-8 编码。 */
typedef struct { const char *utf8; unsigned mod; } mod_symbol;
static const mod_symbol mod_symbols[] = {
    {"\xE2\x8C\x98", CB_MOD_COMMAND}, /* ⌘ */
    {"\xE2\x87\xA7", CB_MOD_SHIFT},   /* ⇧ */
    {"\xE2\x8C\xA5", CB_MOD_OPTION},  /* ⌥ */
    {"\xE2\x8C\x83", CB_MOD_CONTROL}, /* ⌃ */
};

static void add_item(cb_mac_hotkeys *list, uint16_t key, unsigned mods, const char *bundle)
{
    for (size_t i = 0; i < list->count; ++i) {
        if (list->items[i].key == key && list->items[i].mods == mods) {
            strncpy(list->items[i].bundle, bundle, CB_HOTKEY_BUNDLE_MAX - 1);
            list->items[i].bundle[CB_HOTKEY_BUNDLE_MAX - 1] = '\0';
            return;
        }
    }
    if (list->count >= CB_HOTKEY_MAX) return;
    cb_mac_hotkey *item = &list->items[list->count++];
    item->key = key;
    item->mods = mods;
    strncpy(item->bundle, bundle, CB_HOTKEY_BUNDLE_MAX - 1);
    item->bundle[CB_HOTKEY_BUNDLE_MAX - 1] = '\0';
}

static void remove_item(cb_mac_hotkeys *list, uint16_t key, unsigned mods)
{
    for (size_t i = 0; i < list->count; ++i) {
        if (list->items[i].key == key && list->items[i].mods == mods) {
            list->items[i] = list->items[list->count - 1];
            list->count--;
            return;
        }
    }
}

void cb_hotkeys_defaults(cb_mac_hotkeys *list)
{
    memset(list, 0, sizeof(*list));
    add_item(list, CB_MAC_SPACE, CB_MOD_COMMAND, "");
    add_item(list, CB_MAC_A, CB_MOD_OPTION, "");
    add_item(list, CB_MAC_3, CB_MOD_COMMAND | CB_MOD_SHIFT, "");
    add_item(list, CB_MAC_4, CB_MOD_COMMAND | CB_MOD_SHIFT, "");
    add_item(list, CB_MAC_5, CB_MOD_COMMAND | CB_MOD_SHIFT, "");
    add_item(list, CB_MAC_W, CB_MOD_COMMAND | CB_MOD_SHIFT, "com.tencent.xinWeChat");
    add_item(list, CB_MAC_E, CB_MOD_COMMAND | CB_MOD_SHIFT, "com.tencent.qq");
}

static int lookup_key(const char *token, size_t len, uint16_t *key)
{
    char lower[16];
    if (len == 0 || len >= sizeof(lower)) return -1;
    for (size_t i = 0; i < len; ++i) lower[i] = (char)tolower((unsigned char)token[i]);
    lower[len] = '\0';
    for (size_t i = 0; i < sizeof(key_names) / sizeof(key_names[0]); ++i) {
        if (strcmp(lower, key_names[i].name) == 0) { *key = key_names[i].key; return 0; }
    }
    return -1;
}

static int lookup_mod(const char *token, size_t len, unsigned *mod)
{
    char lower[16];
    if (len == 0 || len >= sizeof(lower)) return -1;
    for (size_t i = 0; i < len; ++i) lower[i] = (char)tolower((unsigned char)token[i]);
    lower[len] = '\0';
    for (size_t i = 0; i < sizeof(mod_names) / sizeof(mod_names[0]); ++i) {
        if (strcmp(lower, mod_names[i].name) == 0) { *mod = mod_names[i].mod; return 0; }
    }
    return -1;
}

int cb_hotkey_parse_combo(const char *text, uint16_t *key, unsigned *mods)
{
    const char *p = text;
    unsigned result = 0;
    int have_key = 0;
    uint16_t found = 0;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '+') ++p;
        if (!*p) break;
        int symbol = 0;
        for (size_t i = 0; i < sizeof(mod_symbols) / sizeof(mod_symbols[0]); ++i) {
            size_t n = strlen(mod_symbols[i].utf8);
            if (strncmp(p, mod_symbols[i].utf8, n) == 0) {
                result |= mod_symbols[i].mod;
                p += n;
                symbol = 1;
                break;
            }
        }
        if (symbol) continue;
        const char *start = p;
        /* 单个符号键（如 "+" 后的 "-"、"="）也作为一个完整记号。 */
        if (*p && !isalnum((unsigned char)*p)) ++p;
        else while (*p && *p != '+' && *p != ' ' && *p != '\t' && (unsigned char)*p < 0x80) ++p;
        size_t len = (size_t)(p - start);
        if (len == 0) return -1;
        unsigned mod = 0;
        if (lookup_mod(start, len, &mod) == 0) {
            result |= mod;
            continue;
        }
        if (have_key || lookup_key(start, len, &found) != 0) return -1;
        have_key = 1;
    }
    if (!have_key) return -1;
    *key = found;
    *mods = result;
    return 0;
}

int cb_hotkeys_apply_line(cb_mac_hotkeys *list, const char *line)
{
    char buffer[256];
    size_t len = strlen(line);
    if (len >= sizeof(buffer)) return -1;
    memcpy(buffer, line, len + 1);
    char *hash = strchr(buffer, '#');
    if (hash) *hash = '\0';
    char *start = buffer;
    while (*start == ' ' || *start == '\t') ++start;
    char *end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) *--end = '\0';
    if (!*start) return 0;
    int remove = 0;
    if (*start == '!') { remove = 1; ++start; }
    const char *bundle = "";
    /* "cmd+=" 中紧跟 "+" 的 "=" 是按键；分隔符是第一个不紧跟 "+"、且后面还有内容的 "="。 */
    char *equal = strchr(start, '=');
    while (equal && (equal == start || equal[-1] == '+' || equal[1] == '\0')) equal = strchr(equal + 1, '=');
    if (equal) {
        *equal = '\0';
        char *value = equal + 1;
        while (*value == ' ' || *value == '\t') ++value;
        char *combo_end = equal;
        while (combo_end > start && (combo_end[-1] == ' ' || combo_end[-1] == '\t')) *--combo_end = '\0';
        if (!*value || strlen(value) >= CB_HOTKEY_BUNDLE_MAX) return -1;
        for (const char *c = value; *c; ++c)
            if (!(isalnum((unsigned char)*c) || *c == '.' || *c == '-' || *c == '_')) return -1;
        bundle = value;
    }
    uint16_t key = 0;
    unsigned mods = 0;
    if (cb_hotkey_parse_combo(start, &key, &mods) != 0) return -1;
    /* 至少需要一个修饰键，避免误把普通字母整个截走。 */
    if (mods == 0) return -1;
    if (remove) remove_item(list, key, mods);
    else add_item(list, key, mods, bundle);
    return 0;
}

const cb_mac_hotkey *cb_hotkeys_find(const cb_mac_hotkeys *list, uint16_t key, unsigned mods)
{
    for (size_t i = 0; i < list->count; ++i)
        if (list->items[i].key == key && list->items[i].mods == mods) return &list->items[i];
    return NULL;
}
