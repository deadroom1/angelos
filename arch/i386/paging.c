#include "paging.h"
#include "../lib/multiboot.h"
#include "../utils/string.h"
#include "../drivers/serial.h"

#define PAGE_SIZE        4096u
#define PAGES_PER_TABLE  1024u

#define TABLE_BYTES      (PAGE_SIZE)
#define SPAN_PER_TABLE   (PAGE_SIZE * PAGES_PER_TABLE)

#define PAGE_PRESENT     0x1u
#define PAGE_WRITE       0x2u
#define PAGE_USER        0x4u
#define PAGE_FRAME_MASK  0xFFFFF000u

#define PAGE_TABLE_COUNT 64u

static uint32_t page_directory[PAGES_PER_TABLE] __attribute__((aligned(PAGE_SIZE)));
static uint32_t page_tables[PAGE_TABLE_COUNT][PAGES_PER_TABLE] __attribute__((aligned(PAGE_SIZE)));

#define USER_DIRECTORY_COUNT 4
#define USER_FRAME_COUNT     32
#define USER_DIRECTORY_INDEX (PAGING_USER_BASE / SPAN_PER_TABLE)

static uint32_t user_directories[USER_DIRECTORY_COUNT][PAGES_PER_TABLE] __attribute__((aligned(PAGE_SIZE)));
static uint32_t user_page_tables[USER_DIRECTORY_COUNT][PAGES_PER_TABLE] __attribute__((aligned(PAGE_SIZE)));
static uint8_t user_frame_pool[USER_FRAME_COUNT * PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));

static int user_directories_used = 0;
static int user_frames_used = 0;

static uint32_t tables_used = 0;
static uint32_t mapped_bytes = 0;
static int paging_enabled = 0;

static uint32_t frame_of(const void *address) {
    return (uint32_t)address & PAGE_FRAME_MASK;
}

static void flush_tlb_entry(uint32_t address) {
    __asm__ volatile ("invlpg (%0)" :: "r"(address) : "memory");
}

static uint32_t *page_table_for(uint32_t virtual_address) {
    uint32_t directory_index = virtual_address / SPAN_PER_TABLE;
    if (directory_index >= PAGES_PER_TABLE) return (uint32_t *)0;
    if (!(page_directory[directory_index] & PAGE_PRESENT)) return (uint32_t *)0;
    return (uint32_t *)(page_directory[directory_index] & PAGE_FRAME_MASK);
}

int paging_map_page(uint32_t virtual_address, uint32_t physical_address) {
    uint32_t directory_index = virtual_address / SPAN_PER_TABLE;
    uint32_t table_index = (virtual_address / PAGE_SIZE) % PAGES_PER_TABLE;
    if (directory_index >= PAGES_PER_TABLE) return 0;

    if (!(page_directory[directory_index] & PAGE_PRESENT)) {
        if (tables_used >= PAGE_TABLE_COUNT) return 0;
        uint32_t *table = page_tables[tables_used++];
        memset(table, 0, TABLE_BYTES);
        page_directory[directory_index] = frame_of(table) | PAGE_PRESENT | PAGE_WRITE;
    }

    uint32_t *table = (uint32_t *)(page_directory[directory_index] & PAGE_FRAME_MASK);
    table[table_index] = (physical_address & PAGE_FRAME_MASK) | PAGE_PRESENT | PAGE_WRITE;
    if (paging_enabled) flush_tlb_entry(virtual_address);
    return 1;
}

int paging_unmap_page(uint32_t virtual_address) {
    uint32_t *table = page_table_for(virtual_address);
    if (!table) return 0;

    uint32_t table_index = (virtual_address / PAGE_SIZE) % PAGES_PER_TABLE;
    table[table_index] = 0;
    if (paging_enabled) flush_tlb_entry(virtual_address);
    return 1;
}

int paging_is_mapped(uint32_t virtual_address) {
    uint32_t directory_index = virtual_address / SPAN_PER_TABLE;
    uint32_t table_index = (virtual_address / PAGE_SIZE) % PAGES_PER_TABLE;
    if (directory_index >= PAGES_PER_TABLE) return 0;
    if (!(page_directory[directory_index] & PAGE_PRESENT)) return 0;

    uint32_t *table = (uint32_t *)(page_directory[directory_index] & PAGE_FRAME_MASK);
    return (table[table_index] & PAGE_PRESENT) != 0;
}

static uint32_t highest_usable_address(const multiboot_info_t *info) {
    uint32_t highest = 0;

    if (info && (info->flags & MULTIBOOT_INFO_MMAP)) {
        uint8_t *cursor = (uint8_t *)(unsigned long)info->mmap_addr;
        uint8_t *end = cursor + info->mmap_length;

        while (cursor < end) {
            const multiboot_mmap_entry_t *entry = (const multiboot_mmap_entry_t *)cursor;
            uint32_t entry_size = entry->size + sizeof(entry->size);
            if (entry->size < 20u || cursor + entry_size > end) break;

            if (entry->type == MULTIBOOT_MEMORY_AVAILABLE) {
                uint64_t top = entry->addr + entry->len;
                if (top > 0xFFFFFFFFULL) top = 0xFFFFFFFFULL;
                if ((uint32_t)top > highest) highest = (uint32_t)top;
            }
            cursor += entry_size;
        }
    }

    if (highest == 0 && info && (info->flags & MULTIBOOT_INFO_MEMORY)) {
        highest = (info->mem_upper + 1024u) * 1024u;
    }
    return highest;
}

void paging_init(const multiboot_info_t *info) {
    uint32_t limit = highest_usable_address(info);
    const uint32_t ceiling = PAGE_TABLE_COUNT * SPAN_PER_TABLE;

    if (limit == 0) limit = SPAN_PER_TABLE;
    if (limit > ceiling) limit = ceiling;
    limit &= PAGE_FRAME_MASK;

    if (limit < SPAN_PER_TABLE) limit = SPAN_PER_TABLE;

    memset(page_directory, 0, sizeof(page_directory));
    tables_used = 0;
    mapped_bytes = 0;

    for (uint32_t address = 0; address < limit; address += PAGE_SIZE) {
        if (!paging_map_page(address, address)) break;
        mapped_bytes += PAGE_SIZE;
    }

    serial_puts("[pg] mapped MB=");
    serial_putdec(mapped_bytes / (1024u * 1024u));
    serial_puts(" tables=");
    serial_putdec(tables_used);
    serial_puts("\n");

    __asm__ volatile ("mov %0, %%cr3" :: "r"(frame_of(page_directory)) : "memory");

    uint32_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x80000000u;
    __asm__ volatile ("mov %0, %%cr0" :: "r"(cr0) : "memory");
    paging_enabled = 1;

    serial_puts("[pg] paging on\n");
}

uint32_t paging_mapped_mb(void) {
    return mapped_bytes / (1024u * 1024u);
}

int paging_selftest(uint32_t *probed_address) {
    const uint32_t probe = 16u * 1024u * 1024u;

    if (probed_address) *probed_address = 0;
    if (!paging_is_mapped(probe)) return 0;

    volatile uint32_t *cell = (volatile uint32_t *)probe;
    uint32_t original = *cell;
    *cell = 0xA5C3E1F0u;
    uint32_t read_back = *cell;
    *cell = original;

    if (probed_address) *probed_address = probe;
    return read_back == 0xA5C3E1F0u;
}

/* ── user address spaces ─────────────────────────────── */

uint32_t paging_create_user_directory(void) {
    if (user_directories_used >= USER_DIRECTORY_COUNT) return 0;

    int slot = user_directories_used++;
    uint32_t *directory = user_directories[slot];
    uint32_t *table = user_page_tables[slot];

    memcpy(directory, page_directory, sizeof(page_directory));

    memset(table, 0, TABLE_BYTES);
    directory[USER_DIRECTORY_INDEX] =
        frame_of(table) | PAGE_PRESENT | PAGE_WRITE | PAGE_USER;

    return frame_of(directory);
}

int paging_map_user_page(uint32_t directory_physical, uint32_t virtual_address,
                         uint32_t physical_address, int writable) {
    uint32_t directory_index = virtual_address / SPAN_PER_TABLE;
    if (!directory_physical || directory_index == 0) return 0;
    if (directory_index >= PAGES_PER_TABLE) return 0;

    uint32_t *directory = (uint32_t *)directory_physical;
    if (!(directory[directory_index] & PAGE_PRESENT)) return 0;

    uint32_t *table = (uint32_t *)(directory[directory_index] & PAGE_FRAME_MASK);
    uint32_t table_index = (virtual_address / PAGE_SIZE) % PAGES_PER_TABLE;
    uint32_t flags = PAGE_PRESENT | PAGE_USER | (writable ? PAGE_WRITE : 0u);
    table[table_index] = (physical_address & PAGE_FRAME_MASK) | flags;
    return 1;
}

void paging_switch_directory(uint32_t directory_physical) {
    __asm__ volatile ("mov %0, %%cr3" :: "r"(directory_physical) : "memory");
}

uint32_t paging_kernel_directory(void) {
    return frame_of(page_directory);
}

void *paging_alloc_user_frame(void) {
    if (user_frames_used >= USER_FRAME_COUNT) return (void *)0;
    uint8_t *frame = user_frame_pool + ((size_t)user_frames_used * PAGE_SIZE);
    user_frames_used++;
    memset(frame, 0, PAGE_SIZE);
    return frame;
}

void paging_free_user_frame(void *frame) {
    if (!frame) return;
    uint32_t addr = (uint32_t)frame;
    uint32_t pool_start = (uint32_t)user_frame_pool;
    uint32_t pool_end = pool_start + (USER_FRAME_COUNT * PAGE_SIZE);
    
    if (addr >= pool_start && addr < pool_end) {
        /* پاک کردن حافظه هنگام آزادسازی */
        memset((void*)addr, 0, PAGE_SIZE);
        if (user_frames_used > 0) {
            user_frames_used--;
        }
    }
}

void paging_free_user_directory(uint32_t directory_physical) {
    if (!directory_physical) return;
    
    uint32_t dir_start = (uint32_t)user_directories;
    uint32_t dir_end = dir_start + (USER_DIRECTORY_COUNT * PAGES_PER_TABLE * 4);
    
    if (directory_physical >= dir_start && directory_physical < dir_end) {
        /* پاک کردن دایرکتوری هنگام آزادسازی */
        uint32_t *dir = (uint32_t *)directory_physical;
        memset(dir, 0, PAGES_PER_TABLE * 4);
        if (user_directories_used > 0) {
            user_directories_used--;
        }
    }
}