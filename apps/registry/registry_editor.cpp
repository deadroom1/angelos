/* Registry editor for the .rgs files that the boot CD installs on the HDD.
 *
 * Syntax colouring of a .rgs line:
 *   [RGS:TAG]   section tag              yellow
 *   key         key name before '='      blue
 *   ; text       description line         grey
 *   = value     everything from '=' on   default colour
 *
 * /SYSTEM.RGS is shown read-only, only /USER.RGS can be edited as free text.
 * The editor opens on /USER.RGS; TAB switches between the two files and ESC
 * leaves the editor.  Rejected keys (read-only, full line, ...) beep and show
 * a red hint so they never fail silently.
 */

#include "registry_editor.hpp"
#include "window.hpp"
#include "../../drivers/vga.h"
#include "../../drivers/keyboard.h"
#include "../../fs/inode.h"
#include "../../fs/registry.h"
#include "../../utils/string.h"
#include "../../arch/i386/ports.h"

#define RX_MAX_LINES   64
#define RX_LINE_COLS   76

#define RX_WINDOW_X     0
#define RX_WINDOW_Y     0
#define RX_WINDOW_W     80
#define RX_WINDOW_H     24

#define RX_TEXT_LEFT    2
#define RX_TEXT_TOP     1
#define RX_TEXT_ROWS    19
#define RX_LEGEND_ROW   20
#define RX_STATUS_ROW   21
#define RX_BAR_ROW      22
#define RX_HINT_ROW     23

/* ── ribbon bar geometry (bottom row) ────────────────── */
#define RX_BAR_MENU_X  (RX_WINDOW_X + 2)      /* 2  */
#define RX_BAR_HELP_X  (RX_WINDOW_X + 9)      /* 9  */
#define RX_DROP_BOTTOM (RX_BAR_ROW - 1)       /* 21 */
#define RX_MENU_ITEMS   2
#define RX_HELP_ITEMS   1

#define RX_FILE_SYSTEM  0
#define RX_FILE_USER    1
#define RX_FILE_COUNT   2
#define RX_PATH_MAX     8

/* Editor palette. RX_KEY uses the light blue of the VGA palette: plain blue
   is almost unreadable on a black background. */
#define RX_BG      COLOR_BLACK
#define RX_TEXT    COLOR_WHITE
#define RX_TAG     COLOR_YELLOW
#define RX_KEY     COLOR_LBLUE
#define RX_NOTE    COLOR_DGRAY

static const char RX_READONLY_MSG[] =
    "SYSTEM.RGS is read-only - edit USER.RGS instead";

typedef struct {
    char lines[RX_MAX_LINES][RX_LINE_COLS + 1];
    int line_count;
    int cursor_line;
    int cursor_col;
    int scroll;
    int modified;
    int present;        /* the file exists on the volume */
} rx_document_t;

static rx_document_t rx_docs[RX_PATH_MAX];
static char rx_file_buffer[RX_MAX_LINES * (RX_LINE_COLS + 1) + 1];

static int rx_active = RX_FILE_USER;
static int rx_saved_flash = 0;
static const char *rx_message = (const char *)0;

static const char *rx_paths[RX_PATH_MAX] = {
    REGISTRY_SYSTEM_PATH,
    REGISTRY_USER_PATH,
};
static int rx_path_count = RX_FILE_COUNT;

/* Ribbon-style bottom menu bar state: 0 = normal list, 1 = menu tab focused,
   2 = help tab focused, 3 = dropdown open. */
static int rx_bar_active = 0;
/* Which tab has focus when the bar is active: 0 = menu, 1 = help. */
static int rx_bar_focus = 0;
/* Set by the popup menu's "back to desktop" entry. */
static int rx_leave = 0;

/* ── small text helpers ─────────────────────────────────── */

static int rx_append(char *out, int position, const char *text) {
    while (*text) out[position++] = *text++;
    return position;
}

static int rx_append_number(char *out, int position, int value) {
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

static void rx_pad(char *row) {
    int length = (int)strlen(row);
    for (int index = length; index < RX_LINE_COLS; index++) row[index] = ' ';
    row[RX_LINE_COLS] = 0;
}

/* Short PC-speaker blip: a rejected keystroke (read-only file, full line, ...)
   must be felt as well as read in the hint row. */
static void rx_beep(void) {
    outb(0x43, 0xB6);              /* PIT channel 2: lobyte/hibyte, square wave */
    outb(0x42, 0xA9);              /* divisor 0x04A9 -> roughly 880 Hz */
    outb(0x42, 0x04);
    uint8_t gate = inb(0x61);
    outb(0x61, (uint8_t)(gate | 0x03));
    for (volatile int delay = 0; delay < 300000; delay++) { }
    outb(0x61, (uint8_t)(gate & 0xFC));
}

/* ── document editing ───────────────────────────────────── */

static int rx_length(const rx_document_t *doc, int line) {
    return (int)strlen(doc->lines[line]);
}

static void rx_ensure_visible(rx_document_t *doc) {
    if (doc->cursor_line < doc->scroll) doc->scroll = doc->cursor_line;
    if (doc->cursor_line >= doc->scroll + RX_TEXT_ROWS) {
        doc->scroll = doc->cursor_line - RX_TEXT_ROWS + 1;
    }
    if (doc->scroll < 0) doc->scroll = 0;
}

static void rx_insert(rx_document_t *doc, char character) {
    int line = doc->cursor_line;
    int length = rx_length(doc, line);
    if (length >= RX_LINE_COLS) {
        rx_message = "Line is full: 76 columns max";
        rx_beep();
        return;
    }
    if (doc->cursor_col > length) doc->cursor_col = length;

    for (int index = length; index > doc->cursor_col; index--) {
        doc->lines[line][index] = doc->lines[line][index - 1];
    }
    doc->lines[line][doc->cursor_col] = character;
    doc->lines[line][length + 1] = 0;
    doc->cursor_col++;
    doc->modified = 1;
    rx_saved_flash = 0;
}

static void rx_backspace(rx_document_t *doc) {
    int line = doc->cursor_line;
    if (doc->cursor_col > 0) {
        int length = rx_length(doc, line);
        for (int index = doc->cursor_col - 1; index < length; index++) {
            doc->lines[line][index] = doc->lines[line][index + 1];
        }
        doc->cursor_col--;
        doc->modified = 1;
        rx_saved_flash = 0;
    } else if (line > 0) {
        int previous = line - 1;
        int previous_length = rx_length(doc, previous);
        int current_length = rx_length(doc, line);
        if (previous_length + current_length > RX_LINE_COLS) {
            rx_message = "Cannot join: 76 columns max";
            rx_beep();
            return;
        }

        memcpy(doc->lines[previous] + previous_length, doc->lines[line],
               (size_t)current_length + 1);

        for (int index = line; index + 1 < doc->line_count; index++) {
            memcpy(doc->lines[index], doc->lines[index + 1], RX_LINE_COLS + 1);
        }
        memset(doc->lines[doc->line_count - 1], 0, RX_LINE_COLS + 1);
        doc->line_count--;
        doc->cursor_line = previous;
        doc->cursor_col = previous_length;
        doc->modified = 1;
        rx_saved_flash = 0;
    }
}

static void rx_delete(rx_document_t *doc) {
    int line = doc->cursor_line;
    int length = rx_length(doc, line);
    if (doc->cursor_col < length) {
        for (int index = doc->cursor_col; index < length; index++) {
            doc->lines[line][index] = doc->lines[line][index + 1];
        }
        doc->modified = 1;
        rx_saved_flash = 0;
    } else if (line + 1 < doc->line_count) {
        int next_length = rx_length(doc, line + 1);
        if (length + next_length > RX_LINE_COLS) {
            rx_message = "Cannot join: 76 columns max";
            rx_beep();
            return;
        }

        memcpy(doc->lines[line] + length, doc->lines[line + 1],
               (size_t)next_length + 1);

        for (int index = line + 1; index + 1 < doc->line_count; index++) {
            memcpy(doc->lines[index], doc->lines[index + 1], RX_LINE_COLS + 1);
        }
        memset(doc->lines[doc->line_count - 1], 0, RX_LINE_COLS + 1);
        doc->line_count--;
        doc->modified = 1;
        rx_saved_flash = 0;
    }
}

static void rx_newline(rx_document_t *doc) {
    if (doc->line_count >= RX_MAX_LINES) {
        rx_message = "Document is full: 64 lines max";
        rx_beep();
        return;
    }

    int line = doc->cursor_line;
    int length = rx_length(doc, line);
    if (doc->cursor_col > length) doc->cursor_col = length;

    for (int index = doc->line_count; index > line + 1; index--) {
        memcpy(doc->lines[index], doc->lines[index - 1], RX_LINE_COLS + 1);
    }

    int tail = length - doc->cursor_col;
    memcpy(doc->lines[line + 1], doc->lines[line] + doc->cursor_col, (size_t)tail);
    doc->lines[line + 1][tail] = 0;
    doc->lines[line][doc->cursor_col] = 0;

    doc->line_count++;
    doc->cursor_line++;
    doc->cursor_col = 0;
    doc->modified = 1;
    rx_saved_flash = 0;
}

/* ── loading and saving ─────────────────────────────────── */

static int rx_load(rx_document_t *doc, const char *path) {
    memset(doc, 0, sizeof(*doc));
    doc->line_count = 1;

    if (!fs_check()) return 0;

    size_t size = 0;
    if (!fs_read_file(path, rx_file_buffer, sizeof(rx_file_buffer), &size)) {
        return 0;
    }
    doc->present = 1;
    if (size == 0) return 1;

    int line = 0;
    int column = 0;
    for (size_t index = 0; index < size && line < RX_MAX_LINES; index++) {
        char character = rx_file_buffer[index];
        if (character == '\n') {
            doc->lines[line][column] = 0;
            line++;
            column = 0;
        } else if (character == '\r') {
            continue;
        } else if (column < RX_LINE_COLS) {
            doc->lines[line][column++] = character;
        }
    }
    if (line < RX_MAX_LINES) {
        doc->lines[line][column] = 0;
        line++;
    }
    doc->line_count = line > 0 ? line : 1;
    return 1;
}

static size_t rx_serialize(const rx_document_t *doc) {
    size_t position = 0;
    for (int line = 0; line < doc->line_count; line++) {
        size_t length = strlen(doc->lines[line]);
        memcpy(rx_file_buffer + position, doc->lines[line], length);
        position += length;
        if (line + 1 < doc->line_count) rx_file_buffer[position++] = '\n';
    }
    rx_file_buffer[position] = 0;
    return position;
}

static int rx_save(rx_document_t *doc, const char *path) {
    size_t size = rx_serialize(doc);
    if (size == 0) {
        rx_message = "Nothing to save: the file is empty";
        return 0;
    }
    if (!fs_check()) {
        rx_message = "Save failed: C: HDD is not available";
        return 0;
    }

    int saved = fs_exists(path) ? fs_write_file(path, rx_file_buffer, size)
                                : fs_create_file(path, rx_file_buffer);
    if (!saved) {
        rx_message = "Save failed: disk full or write error";
        return 0;
    }
    doc->present = 1;
    return 1;
}

/* ── drawing ────────────────────────────────────────────── */

static void rx_paint(const char *text, int row, int from, int to,
                     vga_color_t color) {
    if (to <= from) return;
    vga_set_color(color, RX_BG);
    for (int index = from; index < to; index++) {
        char cell[2];
        cell[0] = text[index];
        cell[1] = 0;
        vga_puts_at(RX_TEXT_LEFT + index, row, cell);
    }
}

/* Paints one source line using the .rgs colour rules. */
static void rx_draw_line(const rx_document_t *doc, int line, int row) {
    char text[RX_LINE_COLS + 1];
    int length = rx_length(doc, line);
    if (length > RX_LINE_COLS) length = RX_LINE_COLS;
    memcpy(text, doc->lines[line], (size_t)length);
    for (int index = length; index < RX_LINE_COLS; index++) text[index] = ' ';
    text[RX_LINE_COLS] = 0;

    /* The whole line starts in the default colour. */
    vga_set_color(RX_TEXT, RX_BG);
    vga_puts_at(RX_TEXT_LEFT, row, text);

    int start = 0;
    while (start < length && (text[start] == ' ' || text[start] == '\t')) start++;
    if (start >= length) return;

    /* "; description" - the whole line is grey. */
    if (text[start] == ';') {
        rx_paint(text, row, start, RX_LINE_COLS, RX_NOTE);
        return;
    }

    /* "[RGS:TAG]" - the tag itself is yellow. */
    if (text[start] == '[') {
        int end = start;
        while (end < length && text[end] != ']') end++;
        if (end < length) end++;
        rx_paint(text, row, start, end, RX_TAG);
        return;
    }

    /* "key=value" - only the key name is blue, the value keeps the default
       colour. */
    int equals = -1;
    for (int index = start; index < length; index++) {
        if (text[index] == '=') {
            equals = index;
            break;
        }
    }
    if (equals > start) rx_paint(text, row, start, equals, RX_KEY);
}

static void rx_clear_row(int row) {
    vga_set_color(RX_TEXT, RX_BG);
    for (int column = 0; column < RX_LINE_COLS; column++) {
        vga_puts_at(RX_TEXT_LEFT + column, row, " ");
    }
}

/* Colour key shown under the text, painted with the real editor colours. */
static void rx_draw_legend(void) {
    rx_clear_row(RX_LEGEND_ROW);

    vga_set_color(RX_TAG, RX_BG);
    vga_puts_at(RX_TEXT_LEFT, RX_LEGEND_ROW, "[RGS:TAG]");
    vga_set_color(RX_NOTE, RX_BG);
    vga_puts_at(RX_TEXT_LEFT + 11, RX_LEGEND_ROW, "; description");
    vga_set_color(RX_KEY, RX_BG);
    vga_puts_at(RX_TEXT_LEFT + 26, RX_LEGEND_ROW, "key");
    vga_set_color(RX_TEXT, RX_BG);
    vga_puts_at(RX_TEXT_LEFT + 30, RX_LEGEND_ROW,
                "= value    1 = enabled   0 = disabled");
}

static void rx_draw_status(const rx_document_t *doc, int readonly) {
    char status[RX_LINE_COLS + 1];
    int position = 0;
    position = rx_append(status, position, " ");
    position = rx_append(status, position, rx_paths[rx_active]);
    position = rx_append(status, position, "   Line ");
    position = rx_append_number(status, position, doc->cursor_line + 1);
    position = rx_append(status, position, "/");
    position = rx_append_number(status, position, doc->line_count);
    position = rx_append(status, position, "  Col ");
    position = rx_append_number(status, position, doc->cursor_col + 1);

    if (readonly) {
        position = rx_append(status, position, "   [read-only]");
    } else if (rx_saved_flash) {
        position = rx_append(status, position, "   [saved]");
    } else if (doc->modified) {
        position = rx_append(status, position, "   [modified]");
    } else if (!doc->present) {
        position = rx_append(status, position, "   [not on volume]");
    }
    status[position] = 0;
    rx_pad(status);
    vga_set_color(COLOR_BLACK, COLOR_LGRAY);
    vga_puts_at(RX_TEXT_LEFT, RX_STATUS_ROW, status);
}

static void rx_draw_hint(void) {
    char hint[RX_LINE_COLS + 1];
    vga_color_t foreground = COLOR_BLACK;
    vga_color_t background = COLOR_WHITE;
    int position;

    if (rx_message) {
        position = rx_append(hint, 0, rx_message);
        foreground = COLOR_WHITE;
        background = COLOR_LRED;
    } else if (rx_bar_active) {
        position = rx_append(hint, 0,
            "LEFT/RIGHT: menu / help   ENTER: open   ESC: back");
        foreground = COLOR_BLACK;
        background = COLOR_LGRAY;
    } else if (rx_active == RX_FILE_SYSTEM) {
        position = rx_append(hint, 0, "Arrows: move   ESC: exit");
    } else {
        position = rx_append(hint, 0,
                             "Ctrl+S: save   Arrows: move   DEL: delete   ESC: exit");
    }
    hint[position] = 0;
    rx_pad(hint);
    vga_set_color(foreground, background);
    vga_puts_at(RX_TEXT_LEFT, RX_HINT_ROW, hint);
}

/* ── ribbon-style bottom menu bar (mirrors the file manager) ── */
static void rx_fill_row(int row, int from_x, int to_x) {
    char spaces[RX_LINE_COLS + 1];
    int width = to_x - from_x + 1;
    if (width < 0) width = 0;
    if (width > RX_LINE_COLS) width = RX_LINE_COLS;
    for (int index = 0; index < width; index++) spaces[index] = ' ';
    spaces[width] = 0;
    vga_puts_at(from_x, row, spaces);
}

static void rx_draw_button(int x, const char *text, int state) {
    if (state == 2) {
        vga_set_color(COLOR_BLACK, COLOR_YELLOW);
    } else if (state == 1) {
        vga_set_color(COLOR_BLACK, COLOR_LGRAY);
    } else {
        vga_set_color(COLOR_BLACK, COLOR_WHITE);
    }
    vga_puts_at(x, RX_BAR_ROW, text);
}

static void rx_draw_bar(void) {
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    rx_fill_row(RX_BAR_ROW, RX_WINDOW_X + 1, RX_WINDOW_X + RX_WINDOW_W - 2);

    rx_draw_button(RX_BAR_MENU_X, " menu ",
                   rx_bar_focus == 0 ? (rx_bar_active ? 2 : 1) : 0);
    rx_draw_button(RX_BAR_HELP_X, " help ",
                   rx_bar_focus == 1 ? (rx_bar_active ? 2 : 1) : 0);
}

static int rx_drop_count(int which) {
    return which == 0 ? RX_MENU_ITEMS : RX_HELP_ITEMS;
}

/* The menu tab: create a new regfile, back to desktop.  The help tab has
   "about regedit". */
static const char *rx_drop_item(int which, int index) {
    if (which == 0) {
        if (index == 0) return " Create a New RegFile ";
        return " Back to desktop ";
    }
    return " about regedit ";
}

/* The box grows upwards from the bar so its bottom edge meets the button. */
static void rx_drop_box(int which, int *out_x, int *out_y, int *out_w,
                        int *out_h) {
    *out_h = rx_drop_count(which) + 3;      /* border + padding + items + border */
    *out_y = RX_DROP_BOTTOM - *out_h + 1;
    *out_x = (which == 0) ? RX_BAR_MENU_X : RX_BAR_HELP_X;
    *out_w = (which == 0) ? 46 : 32;
}

static void rx_draw_dropdown(int which, int selected) {
    int x, y, w, h;
    rx_drop_box(which, &x, &y, &w, &h);
    int right = x + w - 1;
    int bottom = y + h - 1;

    vga_set_color(COLOR_DGRAY, COLOR_DGRAY);
    for (int row = y + 1; row <= bottom + 1; row++) {
        rx_fill_row(row, x + 1, right + 1);
    }

    vga_set_color(COLOR_BLACK, COLOR_YELLOW);
    rx_fill_row(y, x, right);
    rx_fill_row(bottom, x, right);
    for (int row = y + 1; row < bottom; row++) {
        rx_fill_row(row, x, x);
        rx_fill_row(row, right, right);
    }

    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    for (int row = y + 1; row < bottom; row++) {
        rx_fill_row(row, x + 1, right - 1);
    }

    for (int index = 0; index < rx_drop_count(which); index++) {
        int row = y + 2 + index;
        if (index == selected) {
            vga_set_color(COLOR_WHITE, COLOR_LBLUE);
            rx_fill_row(row, x + 1, right - 1);
        } else {
            vga_set_color(COLOR_BLACK, COLOR_WHITE);
        }
        vga_puts_at(x + 3, row, rx_drop_item(which, index));
    }
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
}

/* ── about regedit dialog ─────────────────────────────── */
static void rx_about(void) {
    const int x = 14;
    const int y = 6;
    const int w = 52;
    const int h = 13;
    const int right = x + w - 1;
    const int bottom = y + h - 1;

    /* Clean background: the dialog is modal. */
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_clear();

    vga_set_color(COLOR_DGRAY, COLOR_DGRAY);
    for (int row = y + 1; row <= bottom + 1; row++) {
        rx_fill_row(row, x + 1, right + 1);
    }

    vga_set_color(COLOR_BLACK, COLOR_YELLOW);
    rx_fill_row(y, x, right);
    rx_fill_row(bottom, x, right);
    for (int row = y + 1; row < bottom; row++) {
        rx_fill_row(row, x, x);
        rx_fill_row(row, right, right);
    }
    vga_puts_at(x + 2, y, " about regedit ");

    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    for (int row = y + 1; row < bottom; row++) {
        rx_fill_row(row, x + 1, right - 1);
    }

    vga_set_color(COLOR_BLACK, COLOR_LCYAN);
    vga_puts_at(x + 4, y + 2, "AngelOS Registry Editor Version: 0.01");

    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts_at(x + 4, y + 4, "Create .rgs regfiles, edit /USER.RGS and");
    vga_puts_at(x + 4, y + 5, "switch between the files from the menu bar.");
    vga_puts_at(x + 4, y + 6, "The SYSTEM.RGS file is read-only.");

    vga_set_color(COLOR_BLACK, COLOR_YELLOW);
    rx_fill_row(y + 11, x + 23, x + 28);
    vga_puts_at(x + 23, y + 11, "[ OK ]");

    for (;;) {
        char key = keyboard_getchar();
        if (key == '\n' || key == '\r' || key == ' ' ||
            key == 'o' || key == 'O' || key == '\033') {
            break;
        }
    }
}

/* Prompts for a regfile name on the hint row.  Returns 1 on accept. */
static int rx_prompt_name(char *out, size_t out_size) {
    char buffer[64];
    int length = 0;
    buffer[0] = 0;

    for (;;) {
        char row[RX_LINE_COLS + 1];
        int position = rx_append(row, 0, "New regfile name:");
        position = rx_append(row, position, " ");
        position = rx_append(row, position, buffer);
        position = rx_append(row, position, "_");
        row[position] = 0;
        rx_pad(row);
        vga_set_color(COLOR_WHITE, COLOR_BLUE);
        vga_puts_at(RX_TEXT_LEFT, RX_HINT_ROW, row);

        char key = keyboard_getchar();
        if (key == '\033') return 0;
        if (key == '\n') break;
        if (key == '\b' && length > 0) {
            buffer[--length] = 0;
        } else if ((unsigned char)key >= 0x20 && (unsigned char)key != 0x7f &&
                   length < (int)sizeof(buffer) - 1) {
            buffer[length++] = key;
            buffer[length] = 0;
        }
    }

    if (length == 0) return 0;
    strncpy(out, buffer, out_size - 1);
    out[out_size - 1] = 0;
    return 1;
}

/* The "Create a New RegFile" menu entry: prompts for a name, creates the
   regfile next to the current one and opens it in the editor. */
static void rx_create_new_regfile(void) {
    if (rx_active == RX_FILE_SYSTEM) {
        rx_message = "The SYSTEM.RGS file is read-only: create the new regfile on USER.RGS";
        return;
    }

    char name[64];
    if (!rx_prompt_name(name, sizeof(name))) return;

    char full_name[80];
    size_t length = strlen(name);
    if (length + 5 > sizeof(full_name)) {
        rx_message = "Name too long for a regfile";
        return;
    }
    strcpy(full_name, name);
    if (length < 4 || strcmp(name + length - 4, ".rgs") != 0) {
        strcpy(full_name + length, ".rgs");
        length += 4;
    }
    full_name[length] = 0;

    /* Copy the directory part of the current regfile path. */
    char path[FS_MAX_NAME_LEN];
    size_t prefix_length = 0;
    for (size_t index = strlen(rx_paths[rx_active]); index > 0; index--) {
        if (rx_paths[rx_active][index - 1] == '/') {
            prefix_length = index;
            break;
        }
    }
    if (prefix_length + length + 1 > sizeof(path)) {
        rx_message = "Name too long for this folder";
        return;
    }
    memcpy(path, rx_paths[rx_active], prefix_length);
    strcpy(path + prefix_length, full_name);

    if (!fs_check()) {
        rx_message = "Create failed: C: HDD is not available";
        return;
    }
    if (fs_exists(path)) {
        rx_message = "That name already exists";
        return;
    }
    if (!fs_create_file(path, "")) {
        rx_message = "Create failed: disk full or invalid name";
        return;
    }

    if (rx_path_count < RX_PATH_MAX) {
        rx_paths[rx_path_count] = path;
        rx_load(&rx_docs[rx_path_count], path);
        rx_active = rx_path_count;
        rx_path_count++;
        rx_message = "New regfile created";
    }
}

/* Runs a dropdown until the user picks an entry or closes it. */
static void rx_drop_activate(int which, int index) {
    if (which == 1) {
        rx_about();
        return;
    }
    if (index == 0) {
        rx_create_new_regfile();
        return;
    }
    rx_leave = 1;
}

static void rx_dropdown(int which) {
    int selected = 0;
    rx_bar_active = 1;
    rx_bar_focus = which;

    for (;;) {
        rx_draw_dropdown(which, selected);

        char key = keyboard_getchar();
        if (key == '\033') {
            rx_bar_active = 0;
            return;
        }

        if (key == KEY_LEFT || key == KEY_RIGHT || key == '\t') {
            which ^= 1;
            rx_bar_focus = which;
            selected = 0;
            continue;
        }
        if (key == KEY_UP) {
            if (selected > 0) selected--;
            continue;
        }
        if (key == KEY_DOWN) {
            if (selected + 1 < rx_drop_count(which)) selected++;
            continue;
        }

        int activate = 0;
        if (key >= '1' && key <= '0' + rx_drop_count(which)) {
            selected = key - '1';
            activate = 1;
        } else if (key == '\n' || key == '\r' || key == ' ') {
            activate = 1;
        }

        if (activate) {
            rx_bar_active = 0;
            rx_drop_activate(which, selected);
            return;
        }
    }
}

static void rx_draw(void) {
    const rx_document_t *doc = &rx_docs[rx_active];
    int readonly = rx_active == RX_FILE_SYSTEM;

    vga_set_color(RX_TEXT, RX_BG);
    vga_clear();

    char title[64];
    int position = rx_append(title, 0, " Registry Editor - ");
    position = rx_append(title, position, rx_paths[rx_active]);
    if (readonly) position = rx_append(title, position, " (read-only)");
    if (doc->modified) position = rx_append(title, position, " *");
    position = rx_append(title, position, " ");
    title[position] = 0;
    ui_draw_window(RX_WINDOW_X, RX_WINDOW_Y, RX_WINDOW_W, RX_WINDOW_H, title);

    for (int visible = 0; visible < RX_TEXT_ROWS; visible++) {
        int line = doc->scroll + visible;
        if (line < doc->line_count) {
            rx_draw_line(doc, line, RX_TEXT_TOP + visible);
        } else {
            rx_clear_row(RX_TEXT_TOP + visible);
        }
    }

    int cursor_row = doc->cursor_line - doc->scroll;
    if (cursor_row >= 0 && cursor_row < RX_TEXT_ROWS &&
        doc->cursor_col >= 0 && doc->cursor_col < RX_LINE_COLS) {
        char cell[2];
        int length = rx_length(doc, doc->cursor_line);
        cell[0] = doc->cursor_col < length
                      ? doc->lines[doc->cursor_line][doc->cursor_col]
                      : ' ';
        cell[1] = 0;
        vga_set_color(RX_BG, RX_TEXT);
        vga_puts_at(RX_TEXT_LEFT + doc->cursor_col, RX_TEXT_TOP + cursor_row, cell);
    }

    rx_draw_legend();
    rx_draw_status(doc, readonly);
    rx_draw_hint();
    rx_draw_bar();
}

/* ── main loop ──────────────────────────────────────────── */

static void rx_move_cursor(rx_document_t *doc, int delta_line, int delta_col) {
    if (delta_line != 0) {
        int target = doc->cursor_line + delta_line;
        if (target < 0) target = 0;
        if (target >= doc->line_count) target = doc->line_count - 1;
        doc->cursor_line = target;
        int length = rx_length(doc, target);
        if (doc->cursor_col > length) doc->cursor_col = length;
    }
    if (delta_col != 0) {
        int target = doc->cursor_col + delta_col;
        if (target < 0) target = 0;
        int length = rx_length(doc, doc->cursor_line);
        if (target > length) target = length;
        doc->cursor_col = target;
    }
}

static void rx_editor_init(void) {
    rx_message = (const char *)0;
    rx_saved_flash = 0;
    rx_bar_active = 0;
    rx_bar_focus = 0;
    rx_leave = 0;

    for (int index = 0; index < rx_path_count; index++) {
        rx_load(&rx_docs[index], rx_paths[index]);
        rx_docs[index].modified = 0;
    }
}

static void rx_editor_loop(void) {
    for (;;) {
        if (rx_leave) return;
        rx_document_t *doc = &rx_docs[rx_active];
        int readonly = rx_active == RX_FILE_SYSTEM;

        rx_ensure_visible(doc);
        rx_draw();

        char key = keyboard_getchar();
        rx_message = (const char *)0;

        /* ── menu bar focus: TAB moved us here ── */
        if (rx_bar_active) {
            if (key == '\033' || key == '\t') {
                rx_bar_active = 0;
                continue;
            }
            if (key == KEY_LEFT || key == KEY_RIGHT) {
                rx_bar_focus ^= 1;
                continue;
            }
            if (key == '\n' || key == '\r' || key == ' ' || key == KEY_DOWN) {
                rx_dropdown(rx_bar_focus);
                if (rx_leave) return;
                continue;
            }
            if (key == 'm' || key == 'M') {
                rx_dropdown(0);
            } else if (key == 'h' || key == 'H') {
                rx_dropdown(1);
            }
            if (rx_leave) return;
            continue;
        }

        /* TAB steps onto the menu bar, starting at "menu". */
        if (key == '\t') {
            rx_bar_active = 1;
            rx_bar_focus = 0;
            continue;
        }

        if (key == '\033') return;

        if (key == KEY_SAVE) {
            if (readonly) {
                rx_message = RX_READONLY_MSG;
                rx_beep();
            } else if (rx_save(doc, rx_paths[rx_active])) {
                doc->modified = 0;
                rx_saved_flash = 1;
            }
            continue;
        }

        rx_saved_flash = 0;

        if (key == KEY_UP) {
            rx_move_cursor(doc, -1, 0);
        } else if (key == KEY_DOWN) {
            rx_move_cursor(doc, 1, 0);
        } else if (key == KEY_LEFT) {
            if (doc->cursor_col > 0) {
                doc->cursor_col--;
            } else if (doc->cursor_line > 0) {
                doc->cursor_line--;
                doc->cursor_col = rx_length(doc, doc->cursor_line);
            }
        } else if (key == KEY_RIGHT) {
            int length = rx_length(doc, doc->cursor_line);
            if (doc->cursor_col < length) {
                doc->cursor_col++;
            } else if (doc->cursor_line + 1 < doc->line_count) {
                doc->cursor_line++;
                doc->cursor_col = 0;
            }
        } else if (key == KEY_HOME) {
            doc->cursor_col = 0;
        } else if (key == KEY_END) {
            doc->cursor_col = rx_length(doc, doc->cursor_line);
        } else if (key == KEY_DELETE || key == '\b' || key == '\n') {
            if (readonly) {
                rx_message = RX_READONLY_MSG;
                rx_beep();
            } else if (key == KEY_DELETE) {
                rx_delete(doc);
            } else if (key == '\b') {
                rx_backspace(doc);
            } else {
                rx_newline(doc);
            }
        } else if ((unsigned char)key >= 0x20 && (unsigned char)key != 0x7f) {
            if (readonly) {
                rx_message = RX_READONLY_MSG;
                rx_beep();
            } else {
                rx_insert(doc, key);
            }
        }
    }
}

extern "C" void registry_run(void) {
    rx_editor_init();
    rx_active = RX_FILE_USER;
    rx_editor_loop();
}

/* Opens the registry editor directly on `path` (used by the file
   association: a ".rgs" file is opened with this program). */
extern "C" void registry_run_file(const char *path) {
    rx_editor_init();

    int index = -1;
    for (int position = 0; position < rx_path_count; position++) {
        if (strcmp(rx_paths[position], path) == 0) {
            index = position;
            break;
        }
    }
    if (index < 0 && rx_path_count < RX_PATH_MAX) {
        rx_paths[rx_path_count] = path;
        rx_load(&rx_docs[rx_path_count], path);
        rx_docs[rx_path_count].modified = 0;
        index = rx_path_count++;
    }
    rx_active = index;
    rx_editor_loop();
}
