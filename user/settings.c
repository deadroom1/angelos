/* Settings, as a ring 3 program.
 * Progress is logged to serial so launch and persistence issues are visible.
 */

#include "libgui.h"
#include "../fs/vfs.h"

#define SETTINGS_PATH "/SETTINGS.CFG"
#define THEME_COUNT   4
#define ITEM_COUNT    6

#define WINDOW_X     11
#define WINDOW_Y      2
#define WINDOW_W     58
#define WINDOW_H     19
#define VALUE_COLUMN 30
#define FIRST_ROW     7

/* SYS_DEBUG is syscall number 6 in syscall.h */
static void dbg(const char *msg) {
    int len = 0;
    while (msg[len]) len++;
    gui_call3(6, (unsigned int)msg, (unsigned int)len, 0);
}

static const char *theme_names[THEME_COUNT] = {
    "Classic", "Amber", "Green", "Ice"
};

static const char *item_labels[ITEM_COUNT] = {
    "Theme",
    "Status clock",
    "Help line",
    "Save settings",
    "Restore defaults",
    "About AngelOS",
};

static int settings_theme;
static int settings_clock;
static int settings_help;
static int settings_dirty;      /* set when the user changed something */
static char file_buffer[128];

/* ── helpers ─────────────────────────────────────────── */
static int parse_number(const char *text) {
    int value = 0;
    int seen = 0;
    while (*text >= '0' && *text <= '9') {
        value = value * 10 + (*text - '0');
        text++;
        seen = 1;
    }
    return seen ? value : 0;
}

static int line_matches(const char *line, const char *key) {
    unsigned int length = gui_strlen(key);
    for (unsigned int index = 0; index < length; index++) {
        if (line[index] != key[index]) return 0;
    }
    return line[length] == '=';
}

static void defaults(void) {
    settings_theme = 0;
    settings_clock = 1;
    settings_help = 1;
}

/* Flips the value of one of the three toggles. Returns 1 when it applied. */
static int apply_change(int index) {
    if (index == 0) {
        settings_theme = (settings_theme + 1) % THEME_COUNT;
        return 1;
    }
    if (index == 1) {
        settings_clock = settings_clock ? 0 : 1;
        return 1;
    }
    if (index == 2) {
        settings_help = settings_help ? 0 : 1;
        return 1;
    }
    return 0;
}

/* ── persistence ─────────────────────────────────────── */
static void load_settings(void) {
    dbg("[settings] load_settings start\n");
    defaults();

    int fd = gui_open(SETTINGS_PATH, VFS_READ);
    if (fd < 0) {
        dbg("[settings] open failed, using defaults\n");
        return;
    }

    int got = gui_read(fd, file_buffer, sizeof(file_buffer) - 1);
    gui_close(fd);
    if (got <= 0) {
        dbg("[settings] read failed or empty\n");
        file_buffer[0] = 0;
        return;
    }
    file_buffer[got] = 0;
    dbg("[settings] file read ok\n");

    int position = 0;
    while (position < got) {
        char line[32];
        int length = 0;

        while (position < got && file_buffer[position] != '\n' && length < 31) {
            line[length++] = file_buffer[position++];
        }
        while (position < got && file_buffer[position] != '\n') position++;
        if (position < got) position++;
        line[length] = 0;

        if (line_matches(line, "theme")) {
            int value = parse_number(line + 6);
            if (value >= 0 && value < THEME_COUNT) settings_theme = value;
        } else if (line_matches(line, "clock")) {
            settings_clock = parse_number(line + 6) ? 1 : 0;
        } else if (line_matches(line, "help")) {
            settings_help = parse_number(line + 5) ? 1 : 0;
        }
    }
    dbg("[settings] load_settings done\n");
}

static int append(char *out, int position, const char *text) {
    while (*text) out[position++] = *text++;
    return position;
}

static int append_number(char *out, int position, int value) {
    char digits[12];
    int count = 0;
    if (value == 0) digits[count++] = '0';
    while (value > 0) {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    }
    while (count > 0) out[position++] = digits[--count];
    return position;
}

static int save_settings(void) {
    dbg("[settings] save_settings start\n");
    char text[64];
    int position = 0;

    position = append(text, position, "theme=");
    position = append_number(text, position, settings_theme);
    text[position++] = '\n';
    position = append(text, position, "clock=");
    position = append_number(text, position, settings_clock);
    text[position++] = '\n';
    position = append(text, position, "help=");
    position = append_number(text, position, settings_help);
    text[position++] = '\n';

    int fd = gui_open(SETTINGS_PATH, VFS_WRITE | VFS_CREATE | VFS_TRUNCATE);
    if (fd < 0) {
        dbg("[settings] save open failed\n");
        return 0;
    }

    int written = gui_write_file(fd, text, (unsigned int)position);
    gui_close(fd);
    dbg("[settings] save_settings done\n");
    if (written == position) settings_dirty = 0;
    return written == position;
}

/* ── drawing ─────────────────────────────────────────── */
static void draw_row(int row, int selected, const char *label, const char *value) {
    int foreground = selected ? GUI_WHITE : GUI_BLACK;
    int background = selected ? GUI_BLACK : GUI_WHITE;

    gui_fill(WINDOW_X + 2, row, WINDOW_W - 4, 1, foreground, background);

    if (label) {
        gui_text(WINDOW_X + 4, row, selected ? "> " : "  ", foreground, background);
        gui_text(WINDOW_X + 6, row, label, foreground, background);
    }
    if (value) {
        gui_text(WINDOW_X + VALUE_COLUMN, row, value, foreground, background);
    }
}

static void draw(int selected, const char *note) {
    gui_clear(GUI_BLACK, GUI_WHITE);
    gui_window(WINDOW_X, WINDOW_Y, WINDOW_W, WINDOW_H, " settings ");

    gui_text(WINDOW_X + 4, WINDOW_Y + 2, "System settings", GUI_BLACK, GUI_WHITE);
    gui_text(WINDOW_X + 4, WINDOW_Y + 3,
             "-----------------------------------------------", GUI_BLACK, GUI_WHITE);

    for (int index = 0; index < ITEM_COUNT; index++) {
        const char *text = 0;

        if (index == 0) {
            text = theme_names[settings_theme];
        } else if (index == 1) {
            text = settings_clock ? "On" : "Off";
        } else if (index == 2) {
            text = settings_help ? "On" : "Off";
        } else if (index < 5) {
            text = "[ Enter ]";
        }

        draw_row(FIRST_ROW + index, index == selected, item_labels[index], text);
    }

    gui_fill(WINDOW_X + 2, WINDOW_Y + 15, WINDOW_W - 4, 1, GUI_BLACK, GUI_WHITE);
    gui_text(WINDOW_X + 4, WINDOW_Y + 15, "Saved automatically to /SETTINGS.CFG",
             GUI_BLACK, GUI_WHITE);

    gui_fill(WINDOW_X + 2, WINDOW_Y + 16, WINDOW_W - 4, 1, GUI_BLACK, GUI_WHITE);
    gui_text(WINDOW_X + 4, WINDOW_Y + 16,
             note ? note : "Arrows: select   Enter: change   ESC: back",
             GUI_BLACK, GUI_WHITE);
}

static void show_about(void) {
    dbg("[about] start\n");
    gui_clear(GUI_BLACK, GUI_WHITE);
    gui_window(WINDOW_X, WINDOW_Y, WINDOW_W, WINDOW_H, " About ");

    int left = WINDOW_X + 6;
    gui_text(left, WINDOW_Y + 3, "AngelOS", GUI_BLACK, GUI_WHITE);
    gui_text(left, WINDOW_Y + 4, "Build ID", GUI_BLACK, GUI_WHITE);
    gui_text(left + 14, WINDOW_Y + 4, "AG-0.01", GUI_BLACK, GUI_WHITE);
    gui_text(left, WINDOW_Y + 5, "Kernel ID", GUI_BLACK, GUI_WHITE);
    gui_text(left + 14, WINDOW_Y + 5, "D34DR00M-1.5.5", GUI_BLACK, GUI_WHITE);
    gui_text(left, WINDOW_Y + 6, "Filesystem", GUI_BLACK, GUI_WHITE);
    gui_text(left + 14, WINDOW_Y + 6, "AngelFS", GUI_BLACK, GUI_WHITE);
    gui_text(left, WINDOW_Y + 8, "This window is a ring 3 program.", GUI_BLACK, GUI_WHITE);
    gui_text(left, WINDOW_Y + 9, "It edits /SETTINGS.CFG through file", GUI_BLACK, GUI_WHITE);
    gui_text(left, WINDOW_Y + 10, "descriptors, not kernel calls.", GUI_BLACK, GUI_WHITE);
    gui_text(left, WINDOW_Y + 15, "Press ESC to return", GUI_BLACK, GUI_WHITE);

    while (gui_key_read() != KEY_ESC) {
    }
    dbg("[about] done\n");
}

/* ── entry point ─────────────────────────────────────── */
int main(int argc, char **argv) {
    (void)argv;
    (void)argc;

    dbg("[settings] main start\n");
    load_settings();
    dbg("[settings] entering loop\n");

    int selected = 0;
    const char *note = 0;

    for (;;) {
        draw(selected, note);
        note = 0;

        int key = gui_key_read();
        if (key == KEY_ESC) {
            /* Leaving the window keeps whatever the user changed, so the
               desktop always comes back with the selected theme applied. */
            if (settings_dirty) save_settings();
            break;
        }

        if (key == KEY_UP) {
            selected = (selected + ITEM_COUNT - 1) % ITEM_COUNT;
        } else if (key == KEY_DOWN || key == KEY_TAB) {
            selected = (selected + 1) % ITEM_COUNT;
        } else if (key == KEY_ENTER || key == ' ') {
            if (selected < 3) {
                if (apply_change(selected)) settings_dirty = 1;
            } else if (selected == 3) {
                note = save_settings() ? "Settings saved" : "Save failed";
            } else if (selected == 4) {
                defaults();
                settings_dirty = 1;
                note = "Defaults restored";
            } else {
                show_about();
            }
        } else if (key == KEY_LEFT || key == KEY_RIGHT) {
            if (selected < 3 && apply_change(selected)) settings_dirty = 1;
        }
    }
    dbg("[settings] main exit\n");
    return 0;
}