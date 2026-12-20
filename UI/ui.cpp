#include "ui.hpp"
#include "window.hpp"
#include "messagebox.hpp"
#include "notepad.hpp"
#include "files.hpp"
#include "taskman.hpp"
#include "setting.hpp"
#include "registry_editor.hpp"
#include "../../kernel/usermode.h"
#include "../../drivers/vga.h"
#include "../../drivers/keyboard.h"
#include "../../commands/sys_cmd.h"
#include "../../fs/inode.h"
#include "../../fs/disk.h"
#include "../../utils/string.h"
#include "../../utils/stdlib.h"

extern "C" void shell_run(void);
extern "C" uint32_t kernel_uptime_seconds(void);

static const int MENU_X = 2;
static const int MENU_Y = 3;
static const int MENU_WIDTH = 28;
static const int MENU_HEIGHT = 14;
static const int MENU_ITEMS = 6;

static void desktop_colors(vga_color_t *foreground, vga_color_t *background) {
	uint8_t theme_foreground = (uint8_t)COLOR_WHITE;
	uint8_t theme_background = (uint8_t)COLOR_BLACK;
	settings_theme_colors(settings_get()->theme, &theme_foreground, &theme_background);
	*foreground = (vga_color_t)theme_foreground;
	*background = (vga_color_t)theme_background;
}

static void draw_clock(void) {
	uint32_t seconds = kernel_uptime_seconds();
	uint32_t hours = (seconds / 3600u) % 100u;
	uint32_t minutes = (seconds / 60u) % 60u;
	uint32_t current_seconds = seconds % 60u;
	char clock_text[16] = "Clock: 00:00:00";
	clock_text[7] = (char)('0' + hours / 10u);
	clock_text[8] = (char)('0' + hours % 10u);
	clock_text[10] = (char)('0' + minutes / 10u);
	clock_text[11] = (char)('0' + minutes % 10u);
	clock_text[13] = (char)('0' + current_seconds / 10u);
	clock_text[14] = (char)('0' + current_seconds % 10u);
	vga_color_t foreground;
	vga_color_t background;
	desktop_colors(&foreground, &background);
	vga_set_color(background, foreground);
	vga_puts_at(VGA_WIDTH - 15, 22, clock_text);
}

static void draw_desktop(void) {
	vga_color_t foreground;
	vga_color_t background;
	desktop_colors(&foreground, &background);

	vga_disable_cursor();
	vga_set_color(foreground, background);
	vga_clear();

	/* Top and bottom bars carry the inverted theme, so switching theme
	   always changes the whole screen and not just a few lines of text. */
	vga_set_color(background, foreground);
	for (int x = 0; x < VGA_WIDTH; x++) {
		vga_puts_at(x, 0, " ");
	}
	vga_puts_at(2, 0, "AngelOS");
	vga_puts_at(63, 0, "AG-0.01");

	vga_set_color(foreground, background);
	vga_print_centered(1, "AngelOS");
	vga_print_centered(2, "Build: AG-0.01 | Powered by Metro-OS Kernel");
	vga_print_centered(5, "Welcome to the AngelOS desktop");

	vga_set_color(background, foreground);
	for (int x = 0; x < VGA_WIDTH; x++) {
		vga_puts_at(x, 22, " ");
	}
	vga_puts_at(2, 22, "C: HDD | D: CD | AngelFS");
	if (settings_get()->show_clock) {
		draw_clock();
	}

	vga_set_color(foreground, background);
	if (settings_get()->show_help_bar) {
		vga_print_centered(23, "TAB: menu | ESC: close | ENTER: launch");
	} else {
		for (int x = 0; x < VGA_WIDTH; x++) {
			vga_puts_at(x, 23, " ");
		}
	}
}

static void draw_menu(int selected) {
	ui_draw_window(MENU_X, MENU_Y, MENU_WIDTH, MENU_HEIGHT, " MAIN MENU ");

	const char *items[MENU_ITEMS] = {"Applications", "Terminal", "information",
	                                 "settings", "Registry", "shutdown"};
	for (int index = 0; index < MENU_ITEMS; index++) {
		const char *prefix = index == selected ? "> " : "  ";
		int row = MENU_Y + 2 + index;
		vga_set_color(index == selected ? COLOR_WHITE : COLOR_BLACK,
				  index == selected ? COLOR_BLACK : COLOR_WHITE);
		vga_puts_at(MENU_X + 2, row, prefix);
		vga_puts_at(MENU_X + 5, row, items[index]);
	}
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_puts_at(MENU_X + 3, MENU_Y + MENU_HEIGHT - 2, "Use arrows and Enter");
	vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

static void wait_for_escape(void) {
	while (keyboard_getchar() != '\033') {
	}
}

extern "C" void ui_show_format_success(void) {
	ui_show_message(" Filesystem ", "HDD formatted successfully");
	vga_print_centered(15, "Press ENTER to continue");
	while (keyboard_getchar() != '\n') {
	}
}

/* PCem has no serial log: when the install could not copy everything, the
 * exact failed steps are listed here instead of vanishing with the boot
 * trace - "The program is not on the volume" then has a visible reason. */
extern "C" void ui_show_install_report(const char *report) {
	if (!report || !report[0]) return;

	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_clear();
	/* Tall enough for every failed step: on PCem the roundtrip line at the
	   end is the one that decides between a drive and a filesystem fault,
	   so nothing may be cut off. */
	ui_draw_window(3, 3, 74, 17, " Install report ");
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_puts_at(6, 5, "Some files were NOT copied from the boot CD:");
	vga_puts_at(6, 6, "blk=N volume block, e=expected, g=got bytes");

	char line[72];
	int length = 0;
	int row = 8;
	for (const char *cursor = report; *cursor && row <= 17; cursor++) {
		char c = *cursor;
		if (c == ';') c = ' ';
		if (length >= 66) {
			line[length] = 0;
			vga_puts_at(6, row++, line);
			length = 0;
			if (row > 17) break;
		}
		line[length++] = c;
	}
	if (length > 0 && row <= 17) {
		line[length] = 0;
		vga_puts_at(6, row, line);
	}

	vga_print_centered(18, "Press ENTER or ESC to continue");
	while (int key = keyboard_getchar()) {
		if (key == '\n' || key == '\033') break;
	}
}

extern "C" int ui_confirm_filesystem_format(void) {
	ui_show_message(" Format C: HDD? ", "HDD is not formatted");
	vga_print_centered(13, "Format HDD? [Y/N]");
	while (1) {
		char key = keyboard_getchar();
		if (key == 'y' || key == 'Y') {
			if (fs_format()) {
				ui_show_format_success();
				return 1;
			}
			ui_show_message(" Filesystem ", "HDD format failed");
			/* ATA status byte and the failing stage, so a failure on
			   real hardware (PCem, a physical disk) can be reported
			   instead of guessed at. */
			char detail[40];
			char status_text[8];
			char stage_text[8];
			strcpy(detail, "ata status=");
			utoa(fs_disk_last_status(), status_text, 16);
			strcpy(detail + strlen(detail), status_text);
			strcpy(detail + strlen(detail), " stage=");
			utoa(fs_disk_last_stage(), stage_text, 10);
			strcpy(detail + strlen(detail), stage_text);
			vga_print_centered(13, detail);
			vga_print_centered(15, "Press ENTER to continue");
			while (keyboard_getchar() != '\n') {
			}
			return 0;
		}
		if (key == 'n' || key == 'N') {
			ui_show_message(" Filesystem ", "Format cancelled");
			vga_print_centered(15, "Press ENTER to continue");
			while (keyboard_getchar() != '\n') {
			}
			return 2;
		}
	}
}

static void open_terminal(void) {
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_clear();
	ui_draw_window(1, 1, 78, 23, " Terminal ");
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_set_clip(2, 2, 76, 21);
	shell_run();
	vga_reset_clip();
}

typedef struct {
	const char *name;
	void (*run)(void);   /* a kernel-side app, or NULL */
	const char *path;    /* an ELF on the volume, or NULL */
} desktop_app_t;

static const desktop_app_t app_table[] = {
	{"Notepad", notepad_run, 0},
	{"Files", files_run, 0},
	{"Tasks", taskman_run, 0},
	{"Settings", 0, "/settings.elf"},
};

static const int APP_COUNT = (int)(sizeof(app_table) / sizeof(app_table[0]));

static int launch_volume_program(const char *path) {
	static char *arguments[1];
	arguments[0] = (char *)path;

	int slot = usermode_exec(path, 1, arguments);
	if (slot < 0) {
		ui_show_message(" Launch failed ", "The program is not on the volume");
		vga_print_centered(15, "Boot from the CD to install it");
		while (keyboard_getchar() != '\033') {
		}
		return 0;
	}

	usermode_wait(slot);
	return 1;
}

static void open_applications(void) {
	int selected = 0;
	int width = 44;
	int height = 8 + APP_COUNT;
	int x = (VGA_WIDTH - width) / 2;
	int y = 6;

	for (;;) {
		vga_set_color(COLOR_BLACK, COLOR_WHITE);
		vga_clear();
		ui_draw_window(x, y, width, height, " Applications ");

		vga_set_color(COLOR_BLACK, COLOR_WHITE);
		vga_puts_at(x + 3, y + 2, "Select an application");

		for (int index = 0; index < APP_COUNT; index++) {
			int row = y + 4 + index;
			int is_selected = index == selected;
			if (is_selected) {
				vga_set_color(COLOR_WHITE, COLOR_BLACK);
				for (int column = x + 2; column < x + width - 2; column++) {
					vga_puts_at(column, row, " ");
				}
			}
			vga_set_color(is_selected ? COLOR_WHITE : COLOR_BLACK,
					  is_selected ? COLOR_BLACK : COLOR_WHITE);
			vga_puts_at(x + 3, row, is_selected ? "> " : "  ");
			vga_puts_at(x + 5, row, app_table[index].name);
		}

		vga_set_color(COLOR_BLACK, COLOR_WHITE);
		vga_puts_at(x + 3, y + height - 2, "Enter: open   ESC: back");

		char key = keyboard_getchar();
		if (key == '\033') return;
		if (key == KEY_UP) {
			selected = (selected + APP_COUNT - 1) % APP_COUNT;
		} else if (key == KEY_DOWN || key == '\t') {
			selected = (selected + 1) % APP_COUNT;
		} else if (key == '\n') {
			const desktop_app_t &app = app_table[selected];
			if (app.path) {
				if (launch_volume_program(app.path)) {
					settings_load();
					draw_desktop(); // <--- رفرش دسکتاپ بعد از تغییر تنظیمات
				}
			} else if (app.run) {
				app.run();
			}
			return;
		}
	}
}

static void open_system_info(void) {
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_clear();
	ui_draw_window(10, 3, 60, 18, " information ");
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_puts_at(15, 5, "System Information");
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_puts_at(15, 6, "----------------------------------------");
	vga_set_color(COLOR_BLACK, COLOR_WHITE);
	vga_puts_at(15, 8, "System Name: AngelOS");
	vga_puts_at(15, 9, "Build ID: AG-0.01");
	vga_puts_at(15, 10, "Kernel ID: D34DR00M-1.5.5");
	if (fs_version()) {
		char version_text[12];
		char fs_line[40];
		utoa(fs_version(), version_text, 10);
		strcpy(fs_line, "Filesystem: AngelFS v");
		strcpy(fs_line + strlen(fs_line), version_text);
		vga_puts_at(15, 12, fs_line);
	} else {
		vga_puts_at(15, 12, "Filesystem: not mounted");
	}
	vga_puts_at(15, 13, fs_check() ? "Integrity: clean" : "Integrity: errors detected");
	vga_print_centered(18, "Press ESC to return");
	wait_for_escape();
}

static void open_settings(void) {
	if (launch_volume_program("/settings.elf")) {
		settings_load();
		draw_desktop(); // <--- رفرش دسکتاپ بعد از خروج از تنظیمات
	}
}

extern "C" void ui_run(void) {
	int menu_open = 0;
	int selected = 0;

	settings_load();
	draw_desktop();
	uint32_t last_clock = kernel_uptime_seconds();
	while (1) {
		if (!keyboard_has_char()) {
			uint32_t current_clock = kernel_uptime_seconds();
			if (current_clock != last_clock) {
				draw_clock();
				last_clock = current_clock;
			}
			__asm__ volatile("hlt");
			continue;
		}
		char key = keyboard_getchar();
		if (key == '\t' && !menu_open) {
			menu_open = 1;
			draw_menu(selected);
			continue;
		}
		if (!menu_open) continue;

		if (key == '\033') {
			menu_open = 0;
			draw_desktop();
		} else if (key == KEY_UP) {
			selected = (selected + MENU_ITEMS - 1) % MENU_ITEMS;
			draw_menu(selected);
		} else if (key == KEY_DOWN) {
			selected = (selected + 1) % MENU_ITEMS;
			draw_menu(selected);
		} else if (key == '\t') {
			selected = (selected + 1) % MENU_ITEMS;
			draw_menu(selected);
		} else if (key == '\n') {
			if (selected == 0) {
				open_applications();
				draw_desktop();
			} else if (selected == 1) {
				open_terminal();
				draw_desktop();
			} else if (selected == 2) {
				open_system_info();
				draw_desktop();
			} else if (selected == 3) {
				open_settings();
				draw_desktop();
			} else if (selected == 4) {
				registry_run();
				draw_desktop();
			} else {
				cmd_shutdown();
			}
			menu_open = 0;
		}
	}
}