#include "messagebox.hpp"
#include "window.hpp"
#include "../../drivers/vga.h"

void ui_show_message(const char *title, const char *message) {
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_clear();
	ui_draw_window(18, 9, 44, 7, title);
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_print_centered(12, message);
	vga_print_centered(14, "Press ESC to return");
}
