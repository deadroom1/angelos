#include "mm.h"

typedef struct mem_block {
    size_t size;
    unsigned int free;
    uint32_t magic;
    struct mem_block *next;
} mem_block_t;

#define MEM_BLOCK_MAGIC 0x4D454D42u

static uint8_t heap[METRO_HEAP_SIZE];
static mem_block_t *first_block = (void *)0;

/* Aligns a size to a 4-byte boundary. */
static size_t align_size(size_t size) {
    if (size % 4u) {
        size += 4u - (size % 4u);
    }
    return size;
}

void mm_init(void) {
    first_block = (mem_block_t *)heap;
    first_block->size = METRO_HEAP_SIZE - sizeof(mem_block_t);
    first_block->free = 1;
    first_block->magic = MEM_BLOCK_MAGIC;
    first_block->next = (void *)0;
}

void *mm_alloc(size_t size) {
    if (size == 0) return (void *)0;

    /* محاسبه اندازه داده (با تراز ۴ بایتی) و اندازه کل بلاک (داده + هدر) */
    size_t aligned_size = align_size(size);
    size_t total_size = aligned_size + sizeof(mem_block_t);

    if (total_size > METRO_HEAP_SIZE) {
        return (void *)0;
    }

    /* غیرفعال کردن وقفه‌ها برای جلوگیری از تداخل تسک‌ها */
    __asm__ volatile ("cli");

    mem_block_t *block = first_block;
    while (block) {
        if (block->magic == MEM_BLOCK_MAGIC && block->free && block->size >= total_size) {
            /* آیا فضای کافی برای تقسیم بلاک وجود دارد؟ (حداقل باید جای یک هدر جدید باشد) */
            if (block->size >= total_size + sizeof(mem_block_t) + 4u) {
                mem_block_t *split = (mem_block_t *)((uint8_t *)block + total_size);
                split->size = block->size - total_size;
                split->free = 1;
                split->magic = MEM_BLOCK_MAGIC;
                split->next = block->next;
                
                block->size = total_size; /* آپدیت سایز بلاک فعلی */
                block->next = split;
            }
            block->free = 0;
            
            __asm__ volatile ("sti"); /* فعال کردن مجدد وقفه‌ها */
            return (void *)((uint8_t *)block + sizeof(mem_block_t));
        }
        block = block->next;
    }

    __asm__ volatile ("sti"); /* فعال کردن مجدد وقفه‌ها در صورت عدم موفقیت */
    return (void *)0;
}

void mm_free(void *ptr) {
    if (!ptr) return;

    /* غیرفعال کردن وقفه‌ها */
    __asm__ volatile ("cli");

    mem_block_t *block = first_block;
    mem_block_t *previous = (void *)0;
    
    /* پیدا کردن بلاک مربوط به آدرس داده شده */
    while (block) {
        if (block->magic != MEM_BLOCK_MAGIC) {
            __asm__ volatile ("sti");
            return;
        }
        if ((uint8_t *)ptr == (uint8_t *)block + sizeof(mem_block_t)) break;
        previous = block;
        block = block->next;
    }
    
    if (!block || block->free) {
        __asm__ volatile ("sti");
        return;
    }

    block->free = 1;

    /* ادغام با بلاک‌های آزاد بعدی */
    mem_block_t *next = block->next;
    while (next && next->free) {
        block->size += next->size;
        block->next = next->next;
        next = block->next;
    }

    /* ادغام با بلاک آزاد قبلی */
    if (previous && previous->free) {
        previous->size += block->size;
        previous->next = block->next;
    }

    __asm__ volatile ("sti"); /* فعال کردن مجدد وقفه‌ها */
}

size_t mm_available(void) {
    size_t available = 0;
    
    __asm__ volatile ("cli");
    
    mem_block_t *block = first_block;
    while (block) {
        if (block->magic != MEM_BLOCK_MAGIC) break;
        if (block->free) {
            available += block->size;
        }
        block = block->next;
    }
    
    __asm__ volatile ("sti");
    return available;
}