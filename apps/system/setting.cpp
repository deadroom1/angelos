#include "setting.hpp"
#include "../../drivers/vga.h"
#include "../../fs/inode.h"
#include "../../utils/string.h"

static const char SETTINGS_PATH[] = "/SETTINGS.CFG";

typedef struct {
    const char *name;
    uint8_t foreground;
    uint8_t background;
} settings_theme_t;

static const settings_theme_t theme_table[SETTINGS_THEME_COUNT] = {
    {"Classic", (uint8_t)COLOR_WHITE,  (uint8_t)COLOR_BLACK},
    {"Amber",   (uint8_t)COLOR_YELLOW, (uint8_t)COLOR_BLACK},
    {"Green",   (uint8_t)COLOR_LGREEN, (uint8_t)COLOR_BLACK},
    {"Ice",     (uint8_t)COLOR_LCYAN,  (uint8_t)COLOR_BLUE},
};

static angelos_settings_t current_settings;

extern "C" const angelos_settings_t *settings_get(void) {
    return &current_settings;
}

extern "C" void settings_defaults(void) {
    current_settings.theme = 0;
    current_settings.show_clock = 1;
    current_settings.show_help_bar = 1;
}

extern "C" void settings_theme_colors(uint8_t theme, uint8_t *foreground, uint8_t *background) {
    if (theme >= SETTINGS_THEME_COUNT) theme = 0;
    if (foreground) *foreground = theme_table[theme].foreground;
    if (background) *background = theme_table[theme].background;
}

static int line_starts_with_key(const char *line, const char *key) {
    size_t length = strlen(key);
    return strncmp(line, key, length) == 0 && line[length] == '=';
}

static int parse_value(const char *text, int fallback) {
    int value = 0;
    int seen = 0;
    while (*text >= '0' && *text <= '9') {
        value = value * 10 + (*text - '0');
        text++;
        seen = 1;
    }
    return seen ? value : fallback;
}

extern "C" void settings_load(void) {
    settings_defaults();

    if (!fs_check()) return;

    static char buffer[160];
    size_t size = 0;
    if (!fs_read_file(SETTINGS_PATH, buffer, sizeof(buffer), &size)) return;

    size_t position = 0;
    while (position < size) {
        char line[32];
        size_t length = 0;

        while (position < size && buffer[position] != '\n' &&
               length < sizeof(line) - 1) {
            line[length++] = buffer[position++];
        }
        while (position < size && buffer[position] != '\n') position++;
        if (position < size) position++;
        line[length] = 0;

        if (line_starts_with_key(line, "theme")) {
            int value = parse_value(line + 6, 0);
            if (value >= 0 && value < SETTINGS_THEME_COUNT) {
                current_settings.theme = (uint8_t)value;
            }
        } else if (line_starts_with_key(line, "clock")) {
            current_settings.show_clock = parse_value(line + 6, 1) ? 1 : 0;
        } else if (line_starts_with_key(line, "help")) {
            current_settings.show_help_bar = parse_value(line + 5, 1) ? 1 : 0;
        }
    }

    /* اعمال رنگ‌های جدید روی VGA */
    uint8_t fg, bg;
    settings_theme_colors(current_settings.theme, &fg, &bg);
    vga_set_default_colors((vga_color_t)fg, (vga_color_t)bg);
}