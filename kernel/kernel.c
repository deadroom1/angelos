#include "../drivers/vga.h"
#include "../drivers/keyboard.h"
#include "../errors/bsod.h"
#include "../commands/sys_cmd.h"
#include "../interrupts/idt.h"
#include "../interrupts/irq.h"
#include "../memory/mm.h"
#include "../arch/i386/cpu.h"
#include "../arch/i386/fpu.h"
#include "../arch/i386/rdtsc.h"
#include "../arch/i386/idt.h"
#include "../arch/i386/paging.h"
#include "../arch/i386/timer.h"
#include "../drivers/serial.h"
#include "../fs/inode.h"
#include "../fs/disk.h"
#include "../fs/cdrom.h"
#include "../fs/iso9660.h"
#include "../fs/registry.h"
#include "../fs/install.h"
#include "../lib/types.h"
#include "../lib/multiboot.h"
#include "task.h"
#include "usermode.h"
#include "../fs/vfs.h"
#include "../utils/string.h"
#include "../UI/includes/ui.hpp"

/* --- هدرهای مربوط به تنظیمات --- */
#include "../apps/includes/setting.hpp"

#define MIN_RAM_MB 128
#define MAX_RAM_MB 256
#define RAM_TOLERANCE_KB 2048

uint32_t kernel_uptime_seconds(void) {
    return timer_ticks() / 100u;
}

static size_t kstrlen(const char *s) {
    size_t n = 0; while (s[n]) n++; return n;
}

static int kstrcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a - *b;
}

static int kstrncmp(const char *a, const char *b, size_t n) {
    while (n-- && *a && *a == *b) { a++; b++; }
    return n == (size_t)-1 ? 0 : *a - *b;
}

static uint32_t parse_mmap_total_kb(multiboot_info_t *info) {
    if (!(info->flags & 0x40)) return 0;

    uint32_t total_kb = 0;
    uint8_t *addr = (uint8_t *)(unsigned long)info->mmap_addr;
    uint8_t *end = addr + info->mmap_length;
    while (addr < end && (size_t)(end - addr) >= sizeof(uint32_t)) {
        multiboot_mmap_entry_t *entry = (multiboot_mmap_entry_t *)addr;
        size_t entry_size = (size_t)entry->size + sizeof(entry->size);
        if (entry->size < 20 || entry_size > (size_t)(end - addr)) break;

        if (entry->type == 1) {
            uint64_t len_kb = entry->len / 1024;
            if (len_kb > 0xFFFFFFFFULL - total_kb) {
                total_kb = 0xFFFFFFFFu;
            } else {
                total_kb += (uint32_t)len_kb;
            }
        }
        addr += entry_size;
    }
    return total_kb;
}

static uint32_t get_total_memory_kb(void *mboot) {
    multiboot_info_t *info = (multiboot_info_t *)mboot;
    uint32_t lower_upper_kb = 0;
    uint32_t mmap_kb = parse_mmap_total_kb(info);

    if (info->flags & 0x1) {
        lower_upper_kb = info->mem_lower + info->mem_upper;
    }

    if (mmap_kb != 0) return mmap_kb;
    if (lower_upper_kb != 0) return lower_upper_kb;

    bsod_fatal(BSOD_MEMORY, "Multiboot memory info unavailable");
    return 0;
}

static void check_memory_limit(void *mboot) {
    uint32_t total_kb = get_total_memory_kb(mboot);
    uint32_t min_kb = MIN_RAM_MB * 1024u - RAM_TOLERANCE_KB;
    uint32_t max_kb = MAX_RAM_MB * 1024u;
    if (total_kb < min_kb) {
        bsod_fatal_code(BSOD_MEMORY, "RAM size too low", total_kb);
    }
    if (total_kb > max_kb) {
        bsod_fatal_code(BSOD_MEMORY, "RAM size too high", total_kb);
    }
}

/* ── boot splash ─────────────────────────────────────── */
static const char *logo[] = {
    "     A   A  N   N   GGG   EEEEE  L       OOO   SSS ",
    "    A A  A  NN  N  G      E      L      O   O  S    ",
    "   A   A A  N N N  G  GG  EEEE   L      O   O   SSS ",
    "   A     A  N  NN  G   G  E      L      O   O      S",
    "   A     A  N   N   GGG   EEEEE  LLLLL   OOO   SSS ",
    NULL
};

static void draw_splash(void) {
    vga_clear();
    vga_set_color(COLOR_LGREEN, COLOR_BLACK);

    int logo_lines = 0;
    while (logo[logo_lines]) logo_lines++;

    int start_y = (VGA_HEIGHT - logo_lines - 2) / 2;

    for (int i = 0; logo[i]; i++) {
        int len = (int)kstrlen(logo[i]);
        int x = (VGA_WIDTH - len) / 2;
        if (x < 0) x = 0;
        vga_puts_at(x, start_y + i, logo[i]);
    }

    vga_set_color(COLOR_DGRAY, COLOR_BLACK);
    const char *sub = "AngelOS  Build: AG-0.01";
    int sx = (VGA_WIDTH - (int)kstrlen(sub)) / 2;
    vga_puts_at(sx, start_y + logo_lines + 1, sub);
    vga_print_centered(start_y + logo_lines + 2, "Powered by Metro-OS Kernel");

    vga_set_color(COLOR_LGREEN, COLOR_BLACK);
    timer_sleep(1000);
}

/* ── boot progress trace ────────────────────────────────
 * PCem has no serial console, so a crash right after the format dialog can
 * only be located by the last line that appeared on screen. Each boot phase
 * prints one line (rows 17-21, below the dialog window); the splash clears
 * them again once the desktop is about to start. While the format dialog was
 * shown every line pauses briefly so a fast crash still leaves its phase
 * readable on screen. */
int boot_trace_delay = 0;

static void ktrace(int row, const char *text) {
    char line[VGA_WIDTH];
    size_t index = 0;
    while (*text && index < sizeof(line) - 1) line[index++] = *text++;
    while (index < sizeof(line) - 1) line[index++] = ' ';
    line[index] = 0;
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts_at(0, row, line);
    if (boot_trace_delay > 0) timer_sleep((uint32_t)boot_trace_delay);
}

static void ktrace_count(int row, const char *prefix, uint32_t value) {
    char text[VGA_WIDTH];
    size_t index = 0;
    while (*prefix && index < sizeof(text) - 1) text[index++] = *prefix++;
    char digits[12];
    int count = 0;
    if (value == 0) digits[count++] = '0';
    while (value > 0 && count < (int)sizeof(digits)) {
        digits[count++] = (char)('0' + (value % 10u));
        value /= 10u;
    }
    while (count > 0 && index < sizeof(text) - 1) text[index++] = digits[--count];
    text[index] = 0;
    ktrace(row, text);
}

/* ── shell ───────────────────────────────────────────── */
#define CMD_BUF 128
#define SHELL_HISTORY_SIZE 8
#define SHELL_COMMAND_COUNT 31

static char shell_history[SHELL_HISTORY_SIZE][CMD_BUF];
static int shell_history_count = 0;
static const char *shell_commands[SHELL_COMMAND_COUNT] = {
    "help", "cls", "clear", "dir", "ls", "cd", "pwd", "cmdlocate",
    "cat", "ver", "mem", "fcheck", "df", "fsck", "time", "date",
    "uptime", "cpuinfo", "echo", "copy", "touch", "mkdir", "rmdir",
    "rm", "countdown", "banner", "restart", "shutdown", "syscalls", "ps", "run"
};

static void shell_clear_input(int *pos) {
    while (*pos > 0) {
        vga_putchar('\b');
        (*pos)--;
    }
}

static void shell_save_history(const char *buf) {
    if (!buf[0]) return;
    if (shell_history_count < SHELL_HISTORY_SIZE) {
        strncpy(shell_history[shell_history_count++], buf, CMD_BUF - 1);
        shell_history[shell_history_count - 1][CMD_BUF - 1] = 0;
        return;
    }

    for (int index = 1; index < SHELL_HISTORY_SIZE; index++) {
        strncpy(shell_history[index - 1], shell_history[index], CMD_BUF);
    }
    strncpy(shell_history[SHELL_HISTORY_SIZE - 1], buf, CMD_BUF - 1);
    shell_history[SHELL_HISTORY_SIZE - 1][CMD_BUF - 1] = 0;
}

static void shell_load_history(char *buf, int *pos, int history_index) {
    shell_clear_input(pos);
    strncpy(buf, shell_history[history_index], CMD_BUF - 1);
    buf[CMD_BUF - 1] = 0;
    *pos = (int)kstrlen(buf);
    vga_puts(buf);
}

static void shell_autocomplete(char *buf, int *pos) {
    int match_count = 0;
    const char *match = 0;

    for (int index = 0; index < SHELL_COMMAND_COUNT; index++) {
        size_t command_length = kstrlen(shell_commands[index]);
        if (*pos <= (int)command_length &&
            kstrncmp(shell_commands[index], buf, (size_t)*pos) == 0) {
            match_count++;
            match = shell_commands[index];
        }
    }

    if (match_count != 1) return;
    shell_clear_input(pos);
    strncpy(buf, match, CMD_BUF - 1);
    buf[CMD_BUF - 1] = 0;
    *pos = (int)kstrlen(buf);
    vga_puts(buf);
}

static void shell_prompt(void) {
    const char *cwd = cmd_get_current_dir();
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts("AngelOS");
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts(":");
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts(cwd);
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts(" # ");
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
}

static void shell_header(void) {
    vga_clear();
    vga_set_color(COLOR_BLACK, COLOR_LGRAY);
    vga_puts("====================================================================\n");
    vga_puts("                 AngelOS AG-0.01  |  Terminal Console\n");
    vga_puts("====================================================================\n");
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
    vga_puts("Welcome to AngelOS. Type 'help' for available commands.\n");
    vga_puts("Use 'clear' or 'cls' to refresh the terminal.\n\n");
    vga_set_color(COLOR_BLACK, COLOR_WHITE);
}

static void shell_help(void) {
    vga_set_color(COLOR_YELLOW, COLOR_BLACK);
    vga_puts("Available commands:\n");
    vga_puts("  help            - show this help menu\n");
    vga_puts("  cls / clear     - clear the screen\n");
    vga_puts("  dir / ls        - list available entries\n");
    vga_puts("  dir d:<path>     - list CD files\n");
    vga_puts("  cd <dir>        - change directory\n");
    vga_puts("  pwd             - show current directory\n");
    vga_puts("  cat <file>      - show file contents\n");
    vga_puts("  cat d:/<file>   - show a CD file\n");
    vga_puts("  ver             - show OS version\n");
    vga_puts("  mem             - show memory information\n");
    vga_puts("  fcheck          - check C: HDD and D: CD formats\n");
    vga_puts("  df              - show free C: HDD space\n");
    vga_puts("  fsck            - check C: AngelFS integrity\n");
    vga_puts("  ps              - list scheduler tasks\n");
    vga_puts("  run <file>      - load an ELF from C: and run it\n");
    vga_puts("  time / date     - show current RTC time\n");
    vga_puts("  cpuinfo         - show CPU vendor information\n");
    vga_puts("  echo <text>     - print text\n");
    vga_puts("  copy <text>     - print the given text\n");
    vga_puts("  touch <file>    - create a dummy file\n");
    vga_puts("  mkdir <dir>     - create a directory\n");
    vga_puts("  rmdir <dir>     - remove a directory\n");
    vga_puts("  rm <file>       - remove a file\n");
    vga_puts("  uptime          - show system uptime\n");
    vga_puts("  countdown <n>   - print countdown from n\n");
    vga_puts("  banner <text>   - print big banner text\n");
    vga_puts("  restart         - reboot the system\n");
    vga_puts("  shutdown        - halt the system\n");
    vga_puts("  syscalls        - show the syscall interface\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

static void shell_syscalls(void) {
    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    vga_puts("AngelOS syscall interface (int 0x80)\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
    vga_puts("  SYS_WRITE       0  write bounded text output\n");
    vga_puts("  SYS_UPTIME      1  read uptime seconds\n");
    vga_puts("  SYS_FS_CHECK    2  check AngelFS integrity\n");
    vga_puts("  SYS_FS_SPACE    3  read filesystem space\n");
    vga_puts("  SYS_FS_EXISTS   4  test a filesystem path\n");
    vga_puts("  SYS_FS_READ     5  read a filesystem file\n");
}

static void shell_print_text(const char *text, int width) {
    int length = (int)kstrlen(text);
    vga_puts(text);
    for (int index = length; index < width; index++) vga_putchar(' ');
}

static void shell_print_number(uint32_t value, int width) {
    char digits[12];
    int count = 0;
    if (value == 0) digits[count++] = '0';
    while (value > 0) {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    }
    for (int index = count; index < width; index++) vga_putchar(' ');
    while (count > 0) vga_putchar(digits[--count]);
}

static void shell_ps(void) {
    vga_set_color(COLOR_LCYAN, COLOR_BLACK);
    vga_puts("  ID  NAME              STATE      TICKS  SWITCHES\n");
    vga_puts("  --------------------------------------------------\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);

    const task_t *running = task_current();
    for (int index = 0; index < task_slot_count(); index++) {
        const task_t *task = task_at(index);
        if (!task) continue;

        vga_putchar(' ');
        shell_print_number(task->id, 3);
        vga_puts("  ");
        shell_print_text(task->name, 18);
        shell_print_text(task_state_name(task->state), 11);
        shell_print_number(task->ticks, 7);
        shell_print_number(task->switches, 10);
        if (task == running) {
            vga_set_color(COLOR_LGREEN, COLOR_BLACK);
            vga_puts("  <- current");
            vga_set_color(COLOR_WHITE, COLOR_BLACK);
        }
        vga_putchar('\n');
    }

    vga_set_color(COLOR_DGRAY, COLOR_BLACK);
    vga_puts("  Preemptive round-robin on the 100 Hz timer\n");
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

static void shell_run_program(const char *arguments) {
    static char command_line[64];
    char *tokens[4];
    int count = 0;

    if (!arguments || !arguments[0]) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Usage: run <file> [args]\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    strncpy(command_line, arguments, sizeof(command_line) - 1);
    command_line[sizeof(command_line) - 1] = 0;

    char *cursor = command_line;
    while (*cursor && count < 4) {
        while (*cursor == ' ') cursor++;
        if (!*cursor) break;
        tokens[count++] = cursor;
        while (*cursor && *cursor != ' ') cursor++;
        if (*cursor) *cursor++ = 0;
    }

    if (count == 0) return;

    int slot = usermode_exec(tokens[0], count, tokens);
    if (slot < 0) {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        if (slot == -2) vga_puts("run: file not found or empty\n");
        else if (slot == -3) vga_puts("run: AngelFS is not available\n");
        else if (slot == -4) vga_puts("run: not a loadable i386 ELF\n");
        else vga_puts("run: out of page directories, frames or task slots\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
        return;
    }

    vga_set_color(COLOR_LGREEN, COLOR_BLACK);
    vga_puts("started ");
    vga_puts(tokens[0]);
    vga_putchar('\n');
    vga_set_color(COLOR_WHITE, COLOR_BLACK);
}

static void run_command(char *buf) {
    int len = (int)kstrlen(buf);
    while (len > 0 && buf[len-1] == ' ') buf[--len] = 0;
    if (len == 0) return;

    if (kstrcmp(buf, "help") == 0)        shell_help();
    else if (kstrcmp(buf, "cls") == 0 || kstrcmp(buf, "clear") == 0) shell_header();
    else if (kstrcmp(buf, "mem") == 0)    cmd_mem();
    else if (kstrcmp(buf, "fcheck") == 0) cmd_fcheck();
    else if (kstrcmp(buf, "df") == 0) cmd_df();
    else if (kstrcmp(buf, "fsck") == 0) cmd_fsck();
    else if (kstrcmp(buf, "time") == 0 || kstrcmp(buf, "date") == 0) cmd_time();
    else if (kstrcmp(buf, "uptime") == 0) cmd_uptime();
    else if (kstrcmp(buf, "cpuinfo") == 0) cmd_cpuinfo();
    else if (kstrcmp(buf, "shutdown") == 0) cmd_shutdown();
    else if (kstrncmp(buf, "dir d:", 6) == 0) cmd_cdrom_dir(buf + 6);
    else if (kstrncmp(buf, "ls d:", 5) == 0) cmd_cdrom_dir(buf + 5);
    else if (kstrcmp(buf, "dir") == 0 || kstrcmp(buf, "ls") == 0) cmd_dir();
    else if (kstrncmp(buf, "cd ", 3) == 0) cmd_cd(buf + 3);
    else if (kstrcmp(buf, "pwd") == 0 || kstrcmp(buf, "cmdlocate") == 0) cmd_locate();
    else if (kstrncmp(buf, "cat d:/", 7) == 0) cmd_cdrom_cat(buf + 7);
    else if (kstrncmp(buf, "cat ", 4) == 0) cmd_cat(buf + 4);
    else if (kstrncmp(buf, "echo ", 5) == 0) cmd_echo(buf + 5);
    else if (kstrncmp(buf, "touch ", 6) == 0) cmd_touch(buf + 6);
    else if (kstrncmp(buf, "mkdir ", 6) == 0) cmd_mkdir(buf + 6);
    else if (kstrncmp(buf, "rmdir ", 6) == 0) cmd_rmdir(buf + 6);
    else if (kstrncmp(buf, "rm ", 3) == 0) cmd_rm(buf + 3);
    else if (kstrncmp(buf, "countdown ", 10) == 0) cmd_countdown(buf + 10);
    else if (kstrncmp(buf, "banner ", 7) == 0) cmd_banner(buf + 7);
    else if (kstrcmp(buf, "restart") == 0) cmd_restart();
    else if (kstrcmp(buf, "syscalls") == 0) shell_syscalls();
    else if (kstrcmp(buf, "ps") == 0) shell_ps();
    else if (kstrncmp(buf, "run ", 4) == 0) shell_run_program(buf + 4);
    else if (kstrcmp(buf, "ver") == 0) {
        vga_set_color(COLOR_LCYAN, COLOR_BLACK);
        vga_puts("AngelOS Build: AG-0.01 | Powered by Metro-OS Kernel\n");
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
    }
    else if (kstrncmp(buf, "copy ", 5) == 0) cmd_copy(buf + 5);
    else {
        vga_set_color(COLOR_LRED, COLOR_BLACK);
        vga_puts("Unknown command: ");
        vga_puts(buf);
        vga_putchar('\n');
        vga_set_color(COLOR_WHITE, COLOR_BLACK);
    }
}

void shell_run(void) {
    char buf[CMD_BUF];
    int pos = 0;
    int history_index = shell_history_count;

    shell_header();
    shell_prompt();

    while (1) {
        char c = keyboard_getchar();
        if (!c) continue;

        if (c == '\033') {
            return;
        } else if (c == KEY_UP) {
            if (shell_history_count > 0 && history_index > 0) {
                history_index--;
                shell_load_history(buf, &pos, history_index);
            }
        } else if (c == KEY_DOWN) {
            if (history_index < shell_history_count - 1) {
                history_index++;
                shell_load_history(buf, &pos, history_index);
            } else if (history_index == shell_history_count - 1) {
                shell_clear_input(&pos);
                buf[0] = 0;
                history_index = shell_history_count;
            }
        } else if (c == 0x15) {
            shell_clear_input(&pos);
            buf[0] = 0;
            history_index = shell_history_count;
        } else if (c == '\t') {
            shell_autocomplete(buf, &pos);
            history_index = shell_history_count;
        } else if (c == '\n') {
            vga_putchar('\n');
            buf[pos] = 0;
            shell_save_history(buf);
            run_command(buf);
            pos = 0;
            history_index = shell_history_count;
            shell_prompt();
        } else if (c == '\b') {
            if (pos > 0) {
                pos--;
                vga_putchar('\b');
                history_index = shell_history_count;
            }
        } else if (pos < CMD_BUF - 1 &&
                   (unsigned char)c >= 0x20 && (unsigned char)c != 0x7f) {
            buf[pos++] = c;
            vga_putchar(c);
            history_index = shell_history_count;
        }
    }
}

static void task_log(const char *label, uint32_t value) {
    __asm__ volatile ("cli");
    serial_puts("[task] ");
    serial_puts(label);
    serial_puts(" ");
    serial_putdec(value);
    serial_puts("\n");
    __asm__ volatile ("sti");
}

static void worker_sleeper(void *argument) {
    (void)argument;
    uint32_t round = 0;
    for (;;) {
        round++;
        task_log("worker-a round", round);
        task_sleep(50);
    }
}

static void worker_spinner(void *argument) {
    (void)argument;
    uint32_t next_log = timer_ticks() + 300u;
    uint32_t rounds = 0;

    while (rounds < 10u) {
        for (volatile uint32_t spin = 0; spin < 512u; spin++) {
        }
        uint32_t now = timer_ticks();
        if ((int32_t)(now - next_log) >= 0) {
            next_log = now + 300u;
            rounds++;
            task_log("worker-b (never yields) round", rounds);
        }
    }
    task_log("worker-b finished after rounds", rounds);
    task_exit();
}

/* ── boot progress on screen ───────────────────────────────────────
 * Every [boot] line is mirrored to the top VGA row.  Machines without a
 * serial log (PCem, real hardware) can then show the last stage that ran
 * before a reset - the row survives until the next stage overwrites it. */
static void boot_puts(const char *text) {
    serial_puts(text);
    volatile uint16_t *row = (volatile uint16_t *)0xB8000;
    for (int i = 0; i < 80; i++) {
        row[i] = (uint16_t)(' ' | (0x1F << 8));      /* white on blue */
    }
    for (int i = 0; i < 79 && text[i] != 0 && text[i] != '\n'; i++) {
        row[i] = (uint16_t)((uint8_t)text[i] | (0x1F << 8));
    }
}

/* ── entry ───────────────────────────────────────────── */
void kernel_main(uint32_t magic, void *mboot) {
    serial_init();
    boot_puts("[boot] kernel_main start\n");
    vga_init();
    boot_puts("[boot] VGA init done\n");

    if (magic != MULTIBOOT_BOOTLOADER_MAGIC) {
        boot_puts("[boot] invalid multiboot magic\n");
        bsod_fatal_code(BSOD_BOOT, "Invalid boot signature", magic);
    }
    if (mboot == NULL) {
        boot_puts("[boot] missing multiboot info\n");
        bsod_fatal(BSOD_BOOT, "Missing Multiboot information");
    }
    boot_puts("[boot] cpu_detect\n");
    cpu_detect();
    if (!cpu_has_cpuid()) {
        boot_puts("[boot] CPUID unavailable (needs Pentium or newer)\n");
        bsod_fatal(BSOD_CPU, "Unsupported CPU: CPUID unavailable");
    }
    if (!cpu_vendor_supported()) {
        boot_puts("[boot] unsupported cpu vendor\n");
        bsod_fatal_code(BSOD_CPU, "Unsupported CPU vendor", 0xC001);
    }
    serial_puts("  cpu family=");
    serial_putdec((uint32_t)cpu_family());
    serial_puts(" model=");
    serial_putdec((uint32_t)cpu_model());
    serial_puts("\n");
    boot_puts("[boot] memory check\n");
    check_memory_limit(mboot);

    boot_puts("[boot] cpu_init\n");
    cpu_init();
    /* IDT and PIC as early as possible: from here on a CPU exception
       shows the BSOD with its vector/EIP instead of triple-faulting into
       a hard reset.  On QEMU the old late placement never faulted, but on
       PCem/real hardware an exception before idt_init was a silent reset. */
    boot_puts("[boot] idt_init\n");
    idt_init();
    boot_puts("[boot] irq_init\n");
    irq_init();
    boot_puts("[boot] fpu_init\n");
    fpu_init();
    serial_puts(fpu_present() ? "  x87 FPU enabled\n" : "  no x87 FPU\n");
    boot_puts("[boot] rdtsc_init\n");
    rdtsc_init();
    if (rdtsc_available()) {
        serial_puts("  tsc MHz=");
        serial_putdec((uint32_t)(rdtsc_hz() / 1000000u));
        serial_puts("\n");
    } else {
        serial_puts("  tsc unavailable\n");
    }
    boot_puts("[boot] mm_init\n");
    mm_init();
    boot_puts("[boot] paging_init\n");
    paging_init((const multiboot_info_t *)mboot);
    boot_puts("[boot] paging mapped MB=");
    serial_putdec(paging_mapped_mb());
    serial_puts("\n");

    uint32_t paging_probe = 0;
    if (paging_selftest(&paging_probe)) {
        boot_puts("[boot] paging probe at 16MB ok\n");
    } else {
        boot_puts("[boot] paging probe at 16MB FAILED\n");
    }
    boot_puts("[boot] timer_init\n");
    timer_init();
    boot_puts("[boot] keyboard_init\n");
    keyboard_init();
    boot_puts("[boot] irq_enable\n");
    irq_enable();
    boot_puts("[boot] fs_init\n");
    int filesystem_status = fs_init();
    boot_puts("[boot] cdrom_init\n");
    cdrom_init();
    boot_puts("[boot] iso9660_init\n");
    iso9660_init();
    int format_result = -1;
    if (filesystem_status == FS_INIT_BLANK ||
        filesystem_status == FS_INIT_NEEDS_FORMAT) {
        /* An unformatted disk always asks first: the classic window message
           with the Y/N choice. A confirmed format is immediately followed by
           the CD payload install below; declining leaves the disk empty. */
        boot_puts("[boot] format prompt\n");
        boot_trace_delay = 300;
        if (filesystem_status == FS_INIT_BLANK) {
            serial_puts("  blank HDD: waiting for format confirmation\n");
        } else {
            serial_puts("  volume damaged: waiting for format confirmation\n");
        }
        format_result = ui_confirm_filesystem_format();
        if (format_result == 0) {
            serial_puts("  format FAILED: ata status=");
            serial_putdec((uint32_t)fs_disk_last_status());
            serial_puts(" stage=");
            serial_putdec((uint32_t)fs_disk_last_stage());
            serial_puts("\n");
        }
    } else if (filesystem_status == FS_INIT_MIGRATED) {
        serial_puts("  legacy AngelFS volume upgraded to the full disk\n");
    }

    /* The boot CD carries the OS payload: registry files, programs and
       default data. Install it on the HDD before anything reads it. */
    boot_puts("[boot] install_seed\n");
    serial_puts("  files copied from CD: ");
    int installed = install_seed_from_cd();
    serial_putdec((uint32_t)installed);
    serial_puts("\n");
    ktrace_count(17, "install: ", (uint32_t)installed);

    // ★★★ بخش جدید: لود کردن تنظیمات و اعمال تم ★★★
    boot_puts("[boot] settings_load\n");
    ktrace(18, "boot: settings_load");
    settings_load();
    uint8_t theme_fg, theme_bg;
    settings_theme_colors(settings_get()->theme, &theme_fg, &theme_bg);
    vga_set_default_colors((vga_color_t)theme_fg, (vga_color_t)theme_bg);
    // ★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★★

    boot_puts("[boot] task_init\n");
    ktrace(19, "boot: tasks + vfs");
    task_init();
    boot_puts("[boot] vfs_init\n");
    vfs_init();
    task_create("worker-a", worker_sleeper, (void *)0);
    task_create("worker-b", worker_spinner, (void *)0);

    boot_puts("[boot] usermode\n");
    ktrace(20, "boot: usermode hello");
    if (fs_check() && fs_exists("/hello.elf")) {
        static char *boot_argv[1] = {"/hello.elf"};
        if (usermode_exec("/hello.elf", 1, boot_argv) < 0) {
            boot_puts("[boot] auto-run failed\n");
        }
    } else {
        boot_puts("[boot] no /hello.elf on the volume\n");
    }

    boot_puts("[boot] task_start\n");
    ktrace(21, "boot: task_start");
    task_start();

    boot_puts("[boot] splash\n");
    draw_splash();

    /* A partial install must not disappear with the boot trace: PCem has no
       serial log, so list the failed steps on screen before the desktop. */
    const char *failed = install_failure_report();
    if (failed) {
        serial_puts("  install incomplete: ");
        serial_puts(failed);
        serial_puts("\n");
        ui_show_install_report(failed);
    }

    boot_puts("[boot] ui_run\n");
    ui_run();
}