#include "window.hpp"
#include "../../drivers/vga.h"

void ui_draw_window(int x, int y, int width, int height, const char *title) {
	int right = x + width - 1;
	int bottom = y + height - 1;

	vga_set_color(COLOR_DGRAY, COLOR_WHITE);
	if (right + 1 < VGA_WIDTH) {
		for (int row = y + 1; row <= bottom + 1 && row < VGA_HEIGHT; row++) {
			vga_puts_at(right + 1, row, " ");
		}
	}
	if (bottom + 1 < VGA_HEIGHT) {
		for (int column = x + 1; column <= right + 1 && column < VGA_WIDTH; column++) {
			vga_puts_at(column, bottom + 1, " ");
		}
	}

	vga_set_color(COLOR_BLACK, COLOR_YELLOW);
	for (int column = x; column <= right; column++) {
		vga_puts_at(column, y, " ");
		vga_puts_at(column, bottom, " ");
	}
	for (int row = y + 1; row < bottom; row++) {
		vga_puts_at(x, row, " ");
		vga_puts_at(right, row, " ");
	}
	if (title) {
		vga_set_color(COLOR_BLACK, COLOR_YELLOW);
		vga_puts_at(x + 2, y, title);
	}
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
}
