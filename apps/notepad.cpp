#include "notepad.hpp"
#include "window.hpp"
#include "../drivers/vga.h"
#include "../drivers/keyboard.h"
#include "../fs/inode.h"
#include "../utils/string.h"

#define NP_MAX_LINES   64
#define NP_LINE_COLS   76

#define NP_WINDOW_X     0
#define NP_WINDOW_Y     0
#define NP_WINDOW_W    80
#define NP_WINDOW_H    24

#define NP_TEXT_LEFT    2
#define NP_TEXT_TOP     1
#define NP_TEXT_ROWS   20
#define NP_STATUS_ROW  21
#define NP_BAR_ROW     22
#define NP_HINT_ROW    23

#define NP_TAB_WIDTH    4

/* ── ribbon bar geometry (bottom row) ────────────────── */
#define NP_BAR_MENU_X  (NP_WINDOW_X + 2)      /* 2  */
#define NP_BAR_HELP_X  (NP_WINDOW_X + 9)      /* 9  */
#define NP_DROP_BOTTOM (NP_BAR_ROW - 1)       /* 21 */
#define NP_MENU_ITEMS   2
#define NP_HELP_ITEMS   1

static const char NP_DEFAULT_PATH[] = "/NOTES.TXT";

static char np_path[FS_MAX_NAME_LEN];
static char np_lines[NP_MAX_LINES][NP_LINE_COLS + 1];
static char np_file_buffer[NP_MAX_LINES * (NP_LINE_COLS + 1) + 1];

static int np_line_count = 1;
static int np_cursor_line = 0;
static int np_cursor_col = 0;
static int np_scroll = 0;
static int np_modified = 0;
static int np_saved_flash = 0;
static const char *np_message = (const char *)0;

/* Read-only mode (files on the CD): the document comes from a buffer,
   editing and saving are disabled and ESC always leaves immediately. */
static int np_readonly = 0;
static const char *np_buffer = (const char *)0;
static size_t np_buffer_size = 0;

/* Set by the popup menu's "back to desktop" entry. */
static int np_leave = 0;
/* Ribbon-style bottom menu bar state: 0 = normal list, 1 = menu tab focused,
   2 = help tab focused, 3 = dropdown open. */
static int np_bar_active = 0;
/* Which tab has focus when the bar is active: 0 = menu, 1 = help. */
static int np_bar_focus = 0;


static int np_append(char *out, int position, const char *text) {
    while (*text) out[position++] = *text++;
    return position;
}

static int np_append_number(char *out, int position, int value) {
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

static void np_pad_row(char *row) {
    int length = (int)strlen(row);
    for (int index = length; index < NP_LINE_COLS; index++) row[index] = ' ';
    row[NP_LINE_COLS] = 0;
}

static void np_reset(void) {
    memset(np_lines, 0, sizeof(np_lines));
    np_line_count = 1;
    np_cursor_line = 0;
    np_cursor_col = 0;
    np_scroll = 0;
    np_modified = 0;
    np_saved_flash = 0;
}

static int np_length(int line) {
    return (int)strlen(np_lines[line]);
}

static void np_ensure_visible(void) {
    if (np_cursor_line < np_scroll) np_scroll = np_cursor_line;
    if (np_cursor_line >= np_scroll + NP_TEXT_ROWS) {
        np_scroll = np_cursor_line - NP_TEXT_ROWS + 1;
    }
    if (np_scroll < 0) np_scroll = 0;
}

static void np_insert(char character) {
    int length = np_length(np_cursor_line);
    if (length >= NP_LINE_COLS) return;
    if (np_cursor_col > length) np_cursor_col = length;

    for (int index = length; index > np_cursor_col; index--) {
        np_lines[np_cursor_line][index] = np_lines[np_cursor_line][index - 1];
    }
    np_lines[np_cursor_line][np_cursor_col] = character;
    np_lines[np_cursor_line][length + 1] = 0;
    np_cursor_col++;
    np_modified = 1;
    np_saved_flash = 0;
}

static void np_backspace(void) {
    if (np_cursor_col > 0) {
        int length = np_length(np_cursor_line);
        for (int index = np_cursor_col - 1; index < length; index++) {
            np_lines[np_cursor_line][index] = np_lines[np_cursor_line][index + 1];
        }
        np_cursor_col--;
        np_modified = 1;
        np_saved_flash = 0;
    } else if (np_cursor_line > 0) {
        int previous = np_cursor_line - 1;
        int previous_length = np_length(previous);
        int current_length = np_length(np_cursor_line);
        if (previous_length + current_length > NP_LINE_COLS) return;

        memcpy(np_lines[previous] + previous_length,
               np_lines[np_cursor_line],
               (size_t)current_length + 1);

        for (int index = np_cursor_line; index + 1 < np_line_count; index++) {
            memcpy(np_lines[index], np_lines[index + 1], NP_LINE_COLS + 1);
        }
        memset(np_lines[np_line_count - 1], 0, NP_LINE_COLS + 1);
        np_line_count--;
        np_cursor_line = previous;
        np_cursor_col = previous_length;
        np_modified = 1;
        np_saved_flash = 0;
    }
}

static void np_delete(void) {
    int length = np_length(np_cursor_line);
    if (np_cursor_col < length) {
        for (int index = np_cursor_col; index < length; index++) {
            np_lines[np_cursor_line][index] = np_lines[np_cursor_line][index + 1];
        }
        np_modified = 1;
        np_saved_flash = 0;
    } else if (np_cursor_line + 1 < np_line_count) {
        int next_length = np_length(np_cursor_line + 1);
        if (length + next_length > NP_LINE_COLS) return;

        memcpy(np_lines[np_cursor_line] + length,
               np_lines[np_cursor_line + 1],
               (size_t)next_length + 1);

        for (int index = np_cursor_line + 1; index + 1 < np_line_count; index++) {
            memcpy(np_lines[index], np_lines[index + 1], NP_LINE_COLS + 1);
        }
        memset(np_lines[np_line_count - 1], 0, NP_LINE_COLS + 1);
        np_line_count--;
        np_modified = 1;
        np_saved_flash = 0;
    }
}

static void np_newline(void) {
    if (np_line_count >= NP_MAX_LINES) return;

    int length = np_length(np_cursor_line);
    if (np_cursor_col > length) np_cursor_col = length;

    for (int index = np_line_count; index > np_cursor_line + 1; index--) {
        memcpy(np_lines[index], np_lines[index - 1], NP_LINE_COLS + 1);
    }

    int tail = length - np_cursor_col;
    memcpy(np_lines[np_cursor_line + 1],
           np_lines[np_cursor_line] + np_cursor_col,
           (size_t)tail);
    np_lines[np_cursor_line + 1][tail] = 0;
    np_lines[np_cursor_line][np_cursor_col] = 0;

    np_line_count++;
    np_cursor_line++;
    np_cursor_col = 0;
    np_modified = 1;
    np_saved_flash = 0;
}

static int np_serialize(size_t *out_size) {
    size_t position = 0;
    for (int line = 0; line < np_line_count; line++) {
        size_t length = strlen(np_lines[line]);
        memcpy(np_file_buffer + position, np_lines[line], length);
        position += length;
        if (line + 1 < np_line_count) np_file_buffer[position++] = '\n';
    }
    np_file_buffer[position] = 0;
    *out_size = position;
    return 1;
}

static int np_save(void) {
    size_t size = 0;
    np_serialize(&size);

    if (size == 0) {
        np_message = "Nothing to save: the document is empty";
        return 0;
    }
    if (!fs_check()) {
        np_message = "Save failed: AngelFS is not available on C: HDD";
        return 0;
    }

    int saved;
    if (fs_exists(np_path)) {
        saved = fs_write_file(np_path, np_file_buffer, size);
    } else {
        saved = fs_create_file(np_path, np_file_buffer);
    }

    if (!saved) {
        np_message = "Save failed: disk full or write error";
        return 0;
    }
    return 1;
}

static void np_parse(const char *data, size_t size) {
    int line = 0;
    int column = 0;
    for (size_t index = 0; index < size && line < NP_MAX_LINES; index++) {
        char character = data[index];
        if (character == '\n') {
            np_lines[line][column] = 0;
            line++;
            column = 0;
        } else if (character == '\r') {
            continue;
        } else if (column < NP_LINE_COLS) {
            np_lines[line][column++] = character;
        }
    }
    if (line < NP_MAX_LINES) {
        np_lines[line][column] = 0;
        line++;
    }
    np_line_count = line > 0 ? line : 1;
}

static void np_load(void) {
    /* Read-only documents arrive as a buffer (CD content). */
    if (np_buffer) {
        np_parse(np_buffer, np_buffer_size);
        return;
    }
    if (!fs_check()) return;

    size_t size = 0;
    if (!fs_read_file(np_path, np_file_buffer, sizeof(np_file_buffer), &size)) return;
    
    /* اگر فایل خالی بود، هیچ کاری نکن */
    if (size == 0) return;

    np_parse(np_file_buffer, size);
}

/* ── ribbon-style bottom menu bar (mirrors the file manager) ── */
static void np_set_path(const char *path);

static void np_fill_row(int row, int from_x, int to_x) {
    char spaces[NP_LINE_COLS + 1];
    int width = to_x - from_x + 1;
    if (width < 0) width = 0;
    if (width > NP_LINE_COLS) width = NP_LINE_COLS;
    for (int index = 0; index < width; index++) spaces[index] = ' ';
    spaces[width] = 0;
    vga_puts_at(from_x, row, spaces);
}

static void np_draw_button(int x, const char *text, int state) {
    if (state == 2) {
        vga_set_color(COLOR_BLACK, COLOR_YELLOW);
    } else if (state == 1) {
        vga_set_color(COLOR_BLACK, COLOR_LGRAY);
    } else {
        vga_set_color(COLOR_BLACK, COLOR_WHITE);
    }
    vga_puts_at(x, NP_BAR_ROW, text);
}

static void np_draw_bar(void) {
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    np_fill_row(NP_BAR_ROW, NP_WINDOW_X + 1, NP_WINDOW_X + NP_WINDOW_W - 2);

    np_draw_button(NP_BAR_MENU_X, " menu ",
                   np_bar_focus == 0 ? (np_bar_active ? 2 : 1) : 0);
    np_draw_button(NP_BAR_HELP_X, " help ",
                   np_bar_focus == 1 ? (np_bar_active ? 2 : 1) : 0);
}

static int np_drop_count(int which) {
    return which == 0 ? NP_MENU_ITEMS : NP_HELP_ITEMS;
}

/* The menu tab: create a new file, back to desktop.  The help tab has
   "about notepad". */
static const char *np_drop_item(int which, int index) {
    if (which == 0) {
        if (index == 0) return " Create a New File ";
        return " Back to desktop ";
    }
    return " about notepad ";
}

/* The box grows upwards from the bar so its bottom edge meets the button. */
static void np_drop_box(int which, int *out_x, int *out_y, int *out_w,
                        int *out_h) {
    *out_h = np_drop_count(which) + 3;      /* border + padding + items + border */
    *out_y = NP_DROP_BOTTOM - *out_h + 1;
    *out_x = (which == 0) ? NP_BAR_MENU_X : NP_BAR_HELP_X;
    *out_w = (which == 0) ? 46 : 32;
}

static void np_draw_dropdown(int which, int selected) {
    int x, y, w, h;
    np_drop_box(which, &x, &y, &w, &h);
    int right = x + w - 1;
    int bottom = y + h - 1;

    vga_set_color(COLOR_DGRAY, COLOR_DGRAY);
    for (int row = y + 1; row <= bottom + 1; row++) {
        np_fill_row(row, x + 1, right + 1);
    }

    vga_set_color(COLOR_BLACK, COLOR_YELLOW);
    np_fill_row(y, x, right);
    np_fill_row(bottom, x, right);
    for (int row = y + 1; row < bottom; row++) {
        np_fill_row(row, x, x);
        np_fill_row(row, right, right);
    }

    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    for (int row = y + 1; row < bottom; row++) {
        np_fill_row(row, x + 1, right - 1);
    }

    for (int index = 0; index < np_drop_count(which); index++) {
        int row = y + 2 + index;
        if (index == selected) {
            vga_set_color(COLOR_WHITE, COLOR_LBLUE);
            np_fill_row(row, x + 1, right - 1);
        } else {
            vga_set_color(COLOR_BLACK, COLOR_WHITE);
        }
        vga_puts_at(x + 3, row, np_drop_item(which, index));
    }
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
}

/* ── about notepad dialog ─────────────────────────────── */
static void np_about(void) {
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
        np_fill_row(row, x + 1, right + 1);
    }

    vga_set_color(COLOR_BLACK, COLOR_YELLOW);
    np_fill_row(y, x, right);
    np_fill_row(bottom, x, right);
    for (int row = y + 1; row < bottom; row++) {
        np_fill_row(row, x, x);
        np_fill_row(row, right, right);
    }
    vga_puts_at(x + 2, y, " about notepad ");

    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    for (int row = y + 1; row < bottom; row++) {
        np_fill_row(row, x + 1, right - 1);
    }

    vga_set_color(COLOR_BLACK, COLOR_LCYAN);
    vga_puts_at(x + 4, y + 2, "AngelOS Notepad Version: 0.0.1");

    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts_at(x + 4, y + 4, "Create and edit text, open files from");
    vga_puts_at(x + 4, y + 5, "the file manager, save with Ctrl+S.");
    vga_puts_at(x + 4, y + 6, "The CD is read-only: new files and edits");
    vga_puts_at(x + 4, y + 7, "always go to the hard disk.");

    vga_set_color(COLOR_BLACK, COLOR_YELLOW);
    np_fill_row(y + 11, x + 23, x + 28);
    vga_puts_at(x + 23, y + 11, "[ OK ]");

    for (;;) {
        char key = keyboard_getchar();
        if (key == '\n' || key == '\r' || key == ' ' ||
            key == 'o' || key == 'O' || key == '\033') {
            break;
        }
    }
}

/* Prompts for a file name on the status row.  Returns 1 on accept. */
static int np_prompt_name(char *out, size_t out_size) {
    char buffer[64];
    int length = 0;
    buffer[0] = 0;

    for (;;) {
        char row[NP_LINE_COLS + 1];
        int position = np_append(row, 0, "New file name:");
        position = np_append(row, position, " ");
        position = np_append(row, position, buffer);
        position = np_append(row, position, "_");
        row[position] = 0;
        np_pad_row(row);
        vga_set_color(COLOR_WHITE, COLOR_BLUE);
        vga_puts_at(NP_TEXT_LEFT, NP_HINT_ROW, row);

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

/* The "Create a New File" menu entry: prompts for a name, creates the
   file next to the current one and opens it in the notepad. */
static void np_create_new_file(void) {
    if (np_readonly) {
        np_message = "The CD is read-only: switch to home first";
        return;
    }
    char name[64];
    if (!np_prompt_name(name, sizeof(name))) return;

    char path[FS_MAX_NAME_LEN];
    /* Copy the directory part of np_path (everything up to and
       including the last '/'). */
    size_t prefix_length = 0;
    for (size_t index = strlen(np_path); index > 0; index--) {
        if (np_path[index - 1] == '/') {
            prefix_length = index;
            break;
        }
    }

    if (prefix_length + strlen(name) + 1 > sizeof(path)) {
        np_message = "Name too long for this folder";
        return;
    }
    memcpy(path, np_path, prefix_length);
    strcpy(path + prefix_length, name);

    if (!fs_check()) {
        np_message = "Create failed: AngelFS is not available on C: HDD";
        return;
    }
    if (fs_exists(path)) {
        np_message = "That name already exists";
        return;
    }
    if (!fs_create_file(path, "")) {
        np_message = "Create failed: disk full or invalid name";
        return;
    }

    np_set_path(path);
    np_reset();
    np_load();
    np_message = "New file created";
}

/* Runs a dropdown until the user picks an entry or closes it. */
static void np_drop_activate(int which, int index) {
    if (which == 1) {
        np_about();
        return;
    }
    if (index == 0) {
        np_create_new_file();
        return;
    }
    np_leave = 1;
}

static void np_dropdown(int which) {
    int selected = 0;
    np_bar_active = 1;
    np_bar_focus = which;

    for (;;) {
        np_draw_dropdown(which, selected);

        char key = keyboard_getchar();
        if (key == '\033') {
            np_bar_active = 0;
            return;
        }

        if (key == KEY_LEFT || key == KEY_RIGHT || key == '\t') {
            which ^= 1;
            np_bar_focus = which;
            selected = 0;
            continue;
        }
        if (key == KEY_UP) {
            if (selected > 0) selected--;
            continue;
        }
        if (key == KEY_DOWN) {
            if (selected + 1 < np_drop_count(which)) selected++;
            continue;
        }

        int activate = 0;
        if (key >= '1' && key <= '0' + np_drop_count(which)) {
            selected = key - '1';
            activate = 1;
        } else if (key == '\n' || key == '\r' || key == ' ') {
            activate = 1;
        }

        if (activate) {
            np_bar_active = 0;
            np_drop_activate(which, selected);
            return;
        }
    }
}

static void np_draw(void) {
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_clear();

    char title[48];
    int title_length = np_append(title, 0, " Notepad - ");
    title_length = np_append(title, title_length, np_path);
    if (np_readonly) title_length = np_append(title, title_length, " (read-only)");
    if (np_modified) title_length = np_append(title, title_length, " *");
    title_length = np_append(title, title_length, " ");
    title[title_length] = 0;
    ui_draw_window(NP_WINDOW_X, NP_WINDOW_Y, NP_WINDOW_W, NP_WINDOW_H, title);

    char row[NP_LINE_COLS + 1];
    for (int visible = 0; visible < NP_TEXT_ROWS; visible++) {
        int line = np_scroll + visible;
        if (line < np_line_count) {
            int length = np_length(line);
            if (length > NP_LINE_COLS) length = NP_LINE_COLS;
            memcpy(row, np_lines[line], (size_t)length);
            row[length] = 0;
        } else {
            row[0] = 0;
        }
        np_pad_row(row);
        vga_set_color(COLOR_BLACK, COLOR_WHITE);
        vga_puts_at(NP_TEXT_LEFT, NP_TEXT_TOP + visible, row);
    }

    int cursor_row = np_cursor_line - np_scroll;
    if (cursor_row >= 0 && cursor_row < NP_TEXT_ROWS &&
        np_cursor_col >= 0 && np_cursor_col < NP_LINE_COLS) {
        char cell[2];
        int length = np_length(np_cursor_line);
        cell[0] = np_cursor_col < length ? np_lines[np_cursor_line][np_cursor_col] : ' ';
        cell[1] = 0;
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        vga_puts_at(NP_TEXT_LEFT + np_cursor_col, NP_TEXT_TOP + cursor_row, cell);
    }

    char status[NP_LINE_COLS + 1];
    int position = 0;
    position = np_append(status, position, " Line ");
    position = np_append_number(status, position, np_cursor_line + 1);
    position = np_append(status, position, "/");
    position = np_append_number(status, position, np_line_count);
    position = np_append(status, position, "  Col ");
    position = np_append_number(status, position, np_cursor_col + 1);
    position = np_append(status, position, "  ");
    position = np_append(status, position, np_path);
    if (np_saved_flash) {
        position = np_append(status, position, "  [saved]");
    } else if (np_modified) {
        position = np_append(status, position, "  [modified]");
    }
    status[position] = 0;
    np_pad_row(status);
    vga_set_color(COLOR_BLACK, COLOR_LGRAY);
    vga_puts_at(NP_TEXT_LEFT, NP_STATUS_ROW, status);

    char row_buffer[NP_LINE_COLS + 1];
    int hint_length;
    if (np_message) {
        hint_length = np_append(row_buffer, 0, np_message);
        vga_set_color(COLOR_WHITE, COLOR_LRED);
    } else if (np_bar_active) {
        hint_length = np_append(row_buffer, 0,
            "LEFT/RIGHT: menu / help   ENTER: open   ESC: back");
        vga_set_color(COLOR_BLACK, COLOR_LGRAY);
    } else if (np_readonly) {
        hint_length = np_append(row_buffer, 0,
                                "Read-only document   Arrows: move   ESC: exit");
        vga_set_color(COLOR_BLACK, COLOR_WHITE);
    } else {
        hint_length = np_append(row_buffer, 0,
                                "Ctrl+S: save   Arrows: move   DEL: delete   ESC: exit");
        vga_set_color(COLOR_BLACK, COLOR_WHITE);
    }
    row_buffer[hint_length] = 0;
    np_pad_row(row_buffer);
    vga_puts_at(NP_TEXT_LEFT, NP_HINT_ROW, row_buffer);

    np_draw_bar();
}

static int np_confirm_exit(void) {
    char prompt[NP_LINE_COLS + 1];
    int position = np_append(prompt, 0, "Unsaved changes - S: save   D: discard   ESC: cancel");
    prompt[position] = 0;
    np_pad_row(prompt);
    vga_set_color(COLOR_WHITE, COLOR_LRED);
    vga_puts_at(NP_TEXT_LEFT, NP_HINT_ROW, prompt);

    for (;;) {
        char key = keyboard_getchar();
        if (key == 's' || key == 'S') {
            return np_save() ? 1 : 0;
        }
        if (key == 'd' || key == 'D') return 1;
        if (key == '\033') return 0;
    }
}

static void np_start(void) {
    np_reset();
    np_leave = 0;
    np_message = (const char *)0;
    np_load();
    np_modified = 0;
    np_saved_flash = 0;

    for (;;) {
        if (np_leave) return;
        np_ensure_visible();
        np_draw();

        char key = keyboard_getchar();
        np_message = (const char *)0;

        /* ── menu bar focus: TAB moved us here ── */
        if (np_bar_active) {
            if (key == '\033' || key == '\t') {
                np_bar_active = 0;
                continue;
            }
            if (key == KEY_LEFT || key == KEY_RIGHT) {
                np_bar_focus ^= 1;
                continue;
            }
            if (key == '\n' || key == '\r' || key == ' ' || key == KEY_DOWN) {
                np_dropdown(np_bar_focus);
                if (np_leave) return;
                continue;
            }
            if (key == 'm' || key == 'M') {
                np_dropdown(0);
            } else if (key == 'h' || key == 'H') {
                np_dropdown(1);
            }
            if (np_leave) return;
            continue;
        }

        /* TAB steps onto the menu bar, starting at "menu". */
        if (key == '\t') {
            np_bar_active = 1;
            np_bar_focus = 0;
            continue;
        }

        if (key == '\033') {
            if (np_modified) {
                np_ensure_visible();
                if (np_confirm_exit()) return;
                continue;
            }
            return;
        }

        if (key == KEY_SAVE) {
            if (np_readonly) {
                np_message = "Read-only document: saving is disabled";
                continue;
            }
            if (np_save()) {
                np_modified = 0;
                np_saved_flash = 1;
            } else {
                np_saved_flash = 0;
            }
            continue;
        }

        np_saved_flash = 0;

        if (key == KEY_UP) {
            if (np_cursor_line > 0) {
                np_cursor_line--;
                int length = np_length(np_cursor_line);
                if (np_cursor_col > length) np_cursor_col = length;
            }
        } else if (key == KEY_DOWN) {
            if (np_cursor_line + 1 < np_line_count) {
                np_cursor_line++;
                int length = np_length(np_cursor_line);
                if (np_cursor_col > length) np_cursor_col = length;
            }
        } else if (key == KEY_LEFT) {
            if (np_cursor_col > 0) {
                np_cursor_col--;
            } else if (np_cursor_line > 0) {
                np_cursor_line--;
                np_cursor_col = np_length(np_cursor_line);
            }
        } else if (key == KEY_RIGHT) {
            int length = np_length(np_cursor_line);
            if (np_cursor_col < length) {
                np_cursor_col++;
            } else if (np_cursor_line + 1 < np_line_count) {
                np_cursor_line++;
                np_cursor_col = 0;
            }
        } else if (key == KEY_HOME) {
            np_cursor_col = 0;
        } else if (key == KEY_END) {
            np_cursor_col = np_length(np_cursor_line);
        } else if (np_readonly) {
            /* Arrows and HOME/END work above; every editing key is ignored. */
        } else if (key == KEY_DELETE) {
            np_delete();
        } else if (key == '\b') {
            np_backspace();
        } else if (key == '\n') {
            np_newline();
        } else if ((unsigned char)key >= 0x20 && (unsigned char)key != 0x7f) {
            np_insert(key);
        }
    }
}

static void np_set_path(const char *path) {
    const char *source = (path && path[0]) ? path : NP_DEFAULT_PATH;
    strncpy(np_path, source, FS_MAX_NAME_LEN - 1);
    np_path[FS_MAX_NAME_LEN - 1] = 0;
}

extern "C" void notepad_run(void) {
    np_set_path(NP_DEFAULT_PATH);
    np_start();
}

extern "C" void notepad_run_file(const char *path) {
    np_set_path(path);
    np_start();
}

extern "C" void notepad_view_buffer(const char *label, const char *data,
                                    size_t size) {
    np_set_path(label);
    np_readonly = 1;
    np_buffer = data;
    np_buffer_size = size;
    np_start();
    np_buffer = (const char *)0;
    np_buffer_size = 0;
    np_readonly = 0;
}