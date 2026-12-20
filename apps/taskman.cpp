#include "taskman.hpp"
#include "window.hpp"
#include "../drivers/vga.h"
#include "../drivers/keyboard.h"
#include "../kernel/task.h"
#include "../arch/i386/timer.h"
#include "../utils/string.h"

#define TM_WINDOW_X   3
#define TM_WINDOW_Y   1
#define TM_WINDOW_W  74
#define TM_WINDOW_H  21

#define TM_COL_ID     6
#define TM_COL_NAME  10
#define TM_COL_STATE 28
#define TM_COL_TICKS 42
#define TM_COL_SWITCH 54

static int tm_append(char *out, int position, const char *text) {
    while (*text) out[position++] = *text++;
    return position;
}

static int tm_number(char *out, int position, uint32_t value) {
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

static void tm_draw(void) {
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_clear();
    ui_draw_window(TM_WINDOW_X, TM_WINDOW_Y, TM_WINDOW_W, TM_WINDOW_H, " Tasks ");

    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts_at(TM_COL_ID, TM_WINDOW_Y + 2, "ID");
    vga_puts_at(TM_COL_NAME, TM_WINDOW_Y + 2, "Name");
    vga_puts_at(TM_COL_STATE, TM_WINDOW_Y + 2, "State");
    vga_puts_at(TM_COL_TICKS, TM_WINDOW_Y + 2, "Ticks");
    vga_puts_at(TM_COL_SWITCH, TM_WINDOW_Y + 2, "Switches");

    for (int column = TM_WINDOW_X + 2; column < TM_WINDOW_X + TM_WINDOW_W - 2; column++) {
        vga_puts_at(column, TM_WINDOW_Y + 3, "-");
    }

    const task_t *running = task_current();
    int row = TM_WINDOW_Y + 4;

    for (int index = 0; index < task_slot_count(); index++) {
        const task_t *task = task_at(index);
        if (!task) continue;

        int is_current = task == running;
        vga_set_color(is_current ? COLOR_WHITE : COLOR_BLACK,
                      is_current ? COLOR_BLACK : COLOR_WHITE);

        char field[24];
        int length = tm_number(field, 0, task->id);
        field[length] = 0;
        vga_puts_at(TM_COL_ID, row, field);

        vga_puts_at(TM_COL_NAME, row, task->name);
        vga_puts_at(TM_COL_STATE, row, task_state_name(task->state));

        length = tm_number(field, 0, task->ticks);
        field[length] = 0;
        vga_puts_at(TM_COL_TICKS, row, field);

        length = tm_number(field, 0, task->switches);
        field[length] = 0;
        vga_puts_at(TM_COL_SWITCH, row, field);

        row++;
    }

    vga_set_color(COLOR_BLACK, COLOR_LGRAY);
    for (int column = TM_WINDOW_X + 2; column < TM_WINDOW_X + TM_WINDOW_W - 2; column++) {
        vga_puts_at(column, TM_WINDOW_Y + TM_WINDOW_H - 3, " ");
    }
    char summary[48];
    int position = tm_append(summary, 0, " Live tasks: ");
    position = tm_number(summary, position, (uint32_t)task_live_count());
    position = tm_append(summary, position, "   ESC: back");
    summary[position] = 0;
    vga_puts_at(TM_WINDOW_X + 3, TM_WINDOW_Y + TM_WINDOW_H - 3, summary);

    vga_set_color(COLOR_BLACK, COLOR_WHITE);
}

extern "C" void taskman_run(void) {
    for (;;) {
        tm_draw();

        /* Sleep rather than spin: the scheduler hands the CPU to the other
           tasks and brings us back for the next refresh. */
        timer_sleep(250);

        while (keyboard_has_char()) {
            if (keyboard_getchar() == '\033') return;
        }
    }
}
