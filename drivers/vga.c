#include "vga.h"

static uint16_t *const VGA_MEM = (uint16_t *)0xB8000;
static int cursor_x = 0, cursor_y = 0;
static uint8_t current_color = 0;
static int clip_x = 0, clip_y = 0;
static int clip_width = VGA_WIDTH, clip_height = VGA_HEIGHT;

static inline void vga_outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" :: "a"(value), "Nd"(port));
}

static inline uint8_t vga_inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static uint8_t vga_ac_read(uint8_t index) {
    (void)vga_inb(0x3DA);
    vga_outb(0x3C0, index);
    uint8_t value = vga_inb(0x3C1);
    vga_outb(0x3C0, 0x20);
    return value;
}

static void vga_ac_write(uint8_t index, uint8_t value) {
    (void)vga_inb(0x3DA);
    vga_outb(0x3C0, index);
    vga_outb(0x3C0, value);
    vga_outb(0x3C0, 0x20);
}

static void disable_blink_mode(void) {
    uint8_t mode = vga_ac_read(0x10);
    vga_ac_write(0x10, (uint8_t)(mode & ~0x09u));
}

static inline uint16_t make_entry(char c, uint8_t color) {
    return (uint16_t)c | ((uint16_t)color << 8);
}

static inline uint8_t make_color(vga_color_t fg, vga_color_t bg) {
    return fg | (bg << 4);
}

void vga_init(void) {
    disable_blink_mode();
    current_color = make_color(COLOR_LGRAY, COLOR_BLACK);
    vga_clear();
    vga_disable_cursor();
}

void vga_clear(void) {
    for (int row = clip_y; row < clip_y + clip_height; row++) {
        for (int column = clip_x; column < clip_x + clip_width; column++) {
            VGA_MEM[row * VGA_WIDTH + column] = make_entry(' ', current_color);
        }
    }
    cursor_x = clip_x;
    cursor_y = clip_y;
    vga_set_cursor(cursor_x, cursor_y);
}

void vga_set_color(vga_color_t fg, vga_color_t bg) {
    current_color = make_color(fg, bg);
}

void vga_set_default_colors(vga_color_t fg, vga_color_t bg) {
    current_color = make_color(fg, bg);
}

void vga_disable_cursor(void) {
    __asm__ volatile (
        "outb %0, %1" :: "a"((uint8_t)0x0A), "Nd"((uint16_t)0x3D4));
    __asm__ volatile (
        "outb %0, %1" :: "a"((uint8_t)0x20), "Nd"((uint16_t)0x3D5));
}

void vga_set_clip(int x, int y, int width, int height) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= VGA_WIDTH) x = VGA_WIDTH - 1;
    if (y >= VGA_HEIGHT) y = VGA_HEIGHT - 1;
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    if (x + width > VGA_WIDTH) width = VGA_WIDTH - x;
    if (y + height > VGA_HEIGHT) height = VGA_HEIGHT - y;

    clip_x = x;
    clip_y = y;
    clip_width = width;
    clip_height = height;
    cursor_x = clip_x;
    cursor_y = clip_y;
    vga_set_cursor(cursor_x, cursor_y);
}

void vga_reset_clip(void) {
    clip_x = 0;
    clip_y = 0;
    clip_width = VGA_WIDTH;
    clip_height = VGA_HEIGHT;
    cursor_x = cursor_y = 0;
    vga_set_cursor(0, 0);
}

void vga_set_cursor(int x, int y) {
    (void)x;
    (void)y;
}

void vga_putchar(char c) {
    int clip_right = clip_x + clip_width;
    int clip_bottom = clip_y + clip_height;

    if (cursor_x < clip_x || cursor_x >= clip_right) cursor_x = clip_x;
    if (cursor_y < clip_y || cursor_y >= clip_bottom) cursor_y = clip_y;

    if (c == '\n') {
        cursor_x = clip_x;
        cursor_y++;
    } else if (c == '\r') {
        cursor_x = clip_x;
    } else if (c == '\b') {
        if (cursor_x > clip_x) {
            cursor_x--;
            VGA_MEM[cursor_y * VGA_WIDTH + cursor_x] = make_entry(' ', current_color);
        }
    } else {
        VGA_MEM[cursor_y * VGA_WIDTH + cursor_x] = make_entry(c, current_color);
        cursor_x++;
    }

    if (cursor_x >= clip_right) { cursor_x = clip_x; cursor_y++; }
    if (cursor_y >= clip_bottom) {
        for (int row = clip_y; row < clip_bottom - 1; row++) {
            for (int column = clip_x; column < clip_right; column++) {
                VGA_MEM[row * VGA_WIDTH + column] =
                    VGA_MEM[(row + 1) * VGA_WIDTH + column];
            }
        }
        for (int column = clip_x; column < clip_right; column++) {
            VGA_MEM[(clip_bottom - 1) * VGA_WIDTH + column] =
                make_entry(' ', current_color);
        }
        cursor_y = clip_bottom - 1;
    }
    vga_set_cursor(cursor_x, cursor_y);
}

void vga_puts(const char *str) {
    while (*str) vga_putchar(*str++);
}

void vga_puts_at(int x, int y, const char *str) {
    if (!str || y < 0 || y >= VGA_HEIGHT) return;
    int column = x < 0 ? 0 : x;
    while (*str && column < VGA_WIDTH) {
        VGA_MEM[y * VGA_WIDTH + column] = make_entry(*str, current_color);
        column++;
        str++;
    }
}

void vga_print_centered(int y, const char *str) {
    int len = 0;
    while (str[len]) len++;
    int x = (VGA_WIDTH - len) / 2;
    if (x < 0) x = 0;
    vga_puts_at(x, y, str);
}