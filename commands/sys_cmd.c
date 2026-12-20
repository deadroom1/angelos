#include "sys_cmd.h"
#include "../drivers/vga.h"
#include "../fs/disk.h"
#include "../fs/cdrom.h"
#include "../fs/iso9660.h"
#include "../fs/inode.h"
#include "../utils/string.h"
#include "../arch/i386/cpu.h"
#include "../arch/i386/rdtsc.h"

extern uint32_t kernel_uptime_seconds(void);

static char current_dir[16] = "/";

static int make_path(const char *argument, char *path, size_t path_size) {
    if (!argument || argument[0] == 0) return 0;
    size_t base_length = strlen(current_dir);
    size_t argument_length = strlen(argument);
    size_t separator = (argument[0] == '/' || base_length == 1) ? 0 : 1;
    size_t total = argument[0] == '/' ? argument_length :
                   base_length + separator + argument_length;
    if (total >= path_size) return 0;
    if (argument[0] == '/') {
        strcpy(path, argument);
    } else {
        strcpy(path, current_dir);
        if (separator) path[base_length++] = '/';
        strcpy(path + base_length, argument);
    }
    path[total] = 0;
    return 1;
}

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" :: "a"(value), "Nd"(port));
}

static inline void outw(uint16_t port, uint16_t value) {
    __asm__ volatile ("outw %0, %1" :: "a"(value), "Nd"(port));
}

static void print_u32(uint32_t value);   /* defined below, next to cmd_time */

void cmd_cpuinfo(void) {
    vga_set_color(COLOR_LMAGENTA, COLOR_BLACK);

    if (!cpu_has_cpuid()) {
        vga_puts("CPU: CPUID not supported (486 or older)\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_puts("CPU Vendor: ");
    vga_puts(cpu_vendor());
    vga_putchar('\n');

    if (cpu_brand()[0] != 0) {
        vga_puts("CPU Brand:  ");
        vga_puts(cpu_brand());
        vga_putchar('\n');
    }

    vga_puts("CPU Family: ");
    print_u32(cpu_family());
    vga_puts("   Model: ");
    print_u32(cpu_model());
    vga_putchar('\n');

    vga_puts("Features:  ");
    if (cpu_has_fpu()) vga_puts(" FPU");
    if (cpu_has_tsc()) vga_puts(" TSC");
    vga_putchar('\n');

    vga_puts("TSC:       ");
    if (rdtsc_available()) {
        print_u32((uint32_t)(rdtsc_hz() / 1000000u));
        vga_puts(" MHz");
    } else {
        vga_puts("unavailable");
    }
    vga_putchar('\n');

    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_shutdown(void) {
    vga_set_color(COLOR_LRED, COLOR_BLACK);
    vga_puts("Shutting down...\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);

    /* Try common QEMU/Bochs power-off ports */
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);

    __asm__ volatile ("cli");
    for (;;) {
        __asm__ volatile ("hlt");
    }
}

void cmd_dir(void) {
    char listing[128] = {0};
    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    if (!fs_disk_available()) {
        vga_puts("HDD unavailable\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }
    vga_puts("Directory of ");
    vga_puts(current_dir);
    vga_putchar('\n');

    if (fs_list_dir(current_dir, listing, sizeof(listing)) > 0) {
        vga_puts(listing);
        vga_putchar('\n');
    } else {
        vga_puts("(empty)\n");
    }

    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_cd(const char *args) {
    char path[16];
    if (!args || args[0] == 0) {
        current_dir[0] = '/';
        current_dir[1] = 0;
        return;
    }

    if (strcmp(args, "..") == 0) {
        size_t length = strlen(current_dir);
        while (length > 1 && current_dir[length - 1] != '/') length--;
        if (length > 1) current_dir[length - 1] = 0;
        return;
    }
    if (make_path(args, path, sizeof(path)) && fs_is_dir(path)) {
        strcpy(current_dir, path);
        return;
    }

    vga_set_color(COLOR_LRED, COLOR_BLACK);
    vga_puts("Directory not found\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_cat(const char *args) {
    char buffer[128];
    char path[16];
    size_t size = 0;

    if (!args || args[0] == 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Usage: cat <file>\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    if (make_path(args, path, sizeof(path)) && fs_read_file(path, buffer, sizeof(buffer), &size)) {
        vga_puts(buffer);
        vga_putchar('\n');
    } else {
        vga_puts("File not found\n");
    }
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_restart(void) {
    vga_set_color(COLOR_YELLOW, COLOR_BLACK);
    vga_puts("Restarting...\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);

    outb(0x64, 0xFE);
    __asm__ volatile ("cli");
    for (;;) {
        __asm__ volatile ("hlt");
    }
}

static void print_u32(uint32_t value) {
    char buffer[16];
    int i = 0;
    if (value == 0) {
        vga_putchar('0');
        return;
    }

    while (value > 0 && i < 15) {
        buffer[i++] = (char)('0' + (value % 10));
        value /= 10;
    }

    for (int j = i - 1; j >= 0; j--) {
        vga_putchar(buffer[j]);
    }
}

void cmd_uptime(void) {
    uint32_t seconds = kernel_uptime_seconds();

    vga_set_color(COLOR_LGREEN, COLOR_BLACK);
    vga_puts("Uptime: ");
    print_u32(seconds);
    vga_puts(" seconds\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_df(void) {
    uint32_t total_blocks = 0;
    uint32_t free_blocks = 0;
    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    if (!fs_get_space(&total_blocks, &free_blocks)) {
        vga_puts("C: HDD unavailable\n");
    } else {
        vga_puts("C: HDD space\n");
        vga_puts("  total blocks: ");
        print_u32(total_blocks);
        vga_puts("\n  free blocks:  ");
        print_u32(free_blocks);
        vga_puts("\n  block size:   512 bytes\n");
    }
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_fsck(void) {
    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    vga_puts("Checking C: AngelFS...\n");
    if (fs_check()) {
        vga_puts("  status: clean\n");
        vga_puts("  metadata, bitmap, and file ranges are consistent\n");
    } else {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("  status: errors detected\n");
        vga_puts("  format is required after backing up the HDD image\n");
    }
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_countdown(const char *args) {
    if (!args || args[0] == 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Usage: countdown <seconds>\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    int value = 0;
    for (int i = 0; args[i]; i++) {
        if (args[i] < '0' || args[i] > '9') break;
        value = value * 10 + (args[i] - '0');
    }

    if (value <= 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Enter a positive number.\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    while (value >= 0) {
        char buffer[16];
        int pos = 0;
        int temp = value;
        if (temp == 0) {
            buffer[pos++] = '0';
        } else {
            int digits[10];
            int digit_count = 0;
            while (temp > 0) {
                digits[digit_count++] = temp % 10;
                temp /= 10;
            }
            for (int j = digit_count - 1; j >= 0; j--) {
                buffer[pos++] = '0' + digits[j];
            }
        }
        buffer[pos] = 0;
        vga_puts(buffer);
        vga_puts("\n");
        value--;
    }
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_banner(const char *args) {
    if (!args || args[0] == 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Usage: banner <text>\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_set_color(COLOR_LMAGENTA, COLOR_BLACK);
    vga_puts("---------------------------------------------------------------\n");
    vga_puts(args);
    vga_puts("\n");
    vga_puts("---------------------------------------------------------------\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_echo(const char *args) {
    if (!args || args[0] == 0) {
        vga_putchar('\n');
        return;
    }

    vga_set_color(COLOR_LGREEN, COLOR_BLACK);
    vga_puts(args);
    vga_putchar('\n');
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_touch(const char *args) {
    char path[16] = {0};
    if (!args || args[0] == 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Usage: touch <file>\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    if (make_path(args, path, sizeof(path)) && fs_create_file(path, "")) {
        vga_puts("Created file: ");
    } else {
        vga_puts("File exists or create failed: ");
    }
    vga_puts(path[0] ? path : args);
    vga_putchar('\n');
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_locate(void) {
    vga_set_color(COLOR_LMAGENTA, COLOR_BLACK);
    vga_puts("C:");
    vga_puts(current_dir);
    vga_putchar('\n');
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_fcheck(void) {
    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    vga_puts("C: HDD\n");
    if (!fs_disk_available()) {
        vga_puts("  status: unavailable\n");
    } else if (fs_exists("/")) {
        vga_puts("  status: formatted\n");
        vga_puts("  filesystem: AngelFS v");
        print_u32(fs_version());
        vga_puts("\n");
    } else {
        vga_puts("  status: unformatted\n");
        vga_puts("  filesystem: unknown\n");
    }
    vga_puts("D: CD\n");
    if (cdrom_available() && iso9660_available()) {
        vga_puts("  status: mounted read-only by ATAPI\n");
        vga_puts("  filesystem: ISO 9660\n");
    } else {
        vga_puts("  status: unavailable\n");
        vga_puts("  filesystem: unknown\n");
    }
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_cdrom_dir(const char *path) {
    char listing[256] = {0};
    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    vga_puts("D:");
    vga_puts(path ? path : "/");
    vga_puts("\n");
    if (!iso9660_available() || iso9660_list_dir(path, listing, sizeof(listing)) <= 0) {
        vga_puts("CD directory unavailable\n");
    } else {
        vga_puts(listing);
    }
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_cdrom_cat(const char *name) {
    char buffer[256];
    size_t size = 0;
    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    if (!name || !iso9660_read_file(name, buffer, sizeof(buffer), &size)) {
        vga_puts("CD file not found or unreadable\n");
    } else {
        vga_puts(buffer);
        if (size == 0 || buffer[size - 1] != '\n') vga_putchar('\n');
    }
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

const char *cmd_get_current_dir(void) {
    return current_dir;
}

void cmd_mkdir(const char *args) {
    char path[16] = {0};
    if (!args || args[0] == 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Usage: mkdir <dir>\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    if (make_path(args, path, sizeof(path)) && fs_create_dir(path)) {
        vga_puts("Created directory: ");
    } else {
        vga_puts("Directory exists or create failed: ");
    }
    vga_puts(path[0] ? path : args);
    vga_putchar('\n');
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_rmdir(const char *args) {
    char path[16] = {0};
    if (!args || args[0] == 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Usage: rmdir <dir>\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_set_color(COLOR_YELLOW, COLOR_BLACK);
    if (make_path(args, path, sizeof(path)) && fs_remove(path)) {
        vga_puts("Removed directory: ");
    } else {
        vga_puts("Remove failed: ");
    }
    vga_puts(path[0] ? path : args);
    vga_putchar('\n');
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

void cmd_rm(const char *args) {
    char path[16] = {0};
    if (!args || args[0] == 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Usage: rm <file>\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_set_color(COLOR_LRED, COLOR_BLACK);
    if (make_path(args, path, sizeof(path)) && fs_remove(path)) {
        vga_puts("Removed file: ");
    } else {
        vga_puts("Remove failed: ");
    }
    vga_puts(path[0] ? path : args);
    vga_putchar('\n');
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}
