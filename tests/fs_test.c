#include "../fs/inode.h"
#include "../fs/disk.h"
#include "../utils/string.h"

/* The mock holds the largest volume the tests use; the size reported to
 * the filesystem is switched per phase through mock_blocks. */
#define MOCK_MAX_BLOCKS 8192u

static uint8_t disk[FS_DISK_BLOCK_SIZE * MOCK_MAX_BLOCKS];
static uint32_t mock_blocks = FS_DISK_BLOCK_COUNT;

void fs_disk_init(void) {
}

int fs_disk_available(void) {
    return 1;
}

uint32_t fs_disk_block_count(void) {
    return mock_blocks;
}

int fs_disk_read(uint32_t block, void *buffer, size_t size) {
    if (block >= mock_blocks || !buffer || size > FS_DISK_BLOCK_SIZE) return 0;
    memcpy(buffer, disk + block * FS_DISK_BLOCK_SIZE, size);
    return 1;
}

int fs_disk_write(uint32_t block, const void *buffer, size_t size) {
    if (block >= mock_blocks || !buffer || size > FS_DISK_BLOCK_SIZE) return 0;
    /* The real driver zero-fills the rest of the sector, so the mock does
     * too: the bitmap tail depends on it. */
    uint8_t *target = disk + block * FS_DISK_BLOCK_SIZE;
    memset(target, 0, FS_DISK_BLOCK_SIZE);
    memcpy(target, buffer, size);
    return 1;
}

/* ── helpers that edit the on-disk root directly ───────────────────────
 * fs_root_t is private to fs/inode.c, so the offsets are restated here
 * exactly like tools/mkangelfs.py does. */

static uint32_t root_read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void root_write_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static uint32_t root_fnv1a(const uint8_t *data, uint32_t size) {
    uint32_t hash = 2166136261u;
    for (uint32_t index = 0; index < size; index++) {
        hash ^= data[index];
        hash *= 16777619u;
    }
    return hash;
}

static uint32_t entry_block_offset(uint32_t index) {
    return index * 28u + 20u; /* name[16], type u8, 3 pad, block u32 */
}

static uint32_t read_entry_block(uint32_t index) {
    return root_read_u32(disk + entry_block_offset(index));
}

static void poke_entry_block(uint32_t index, uint32_t block) {
    root_write_u32(disk + entry_block_offset(index), block);
}

/* Recomputes the primary root checksum after a poke; the backup root is
 * left stale on purpose so the primary stays the one that gets mounted. */
static void rewrite_primary_root(void) {
    root_write_u32(disk + 468, 0);
    root_write_u32(disk + 468, root_fnv1a(disk, 468));
}

/* ── phase 1: the legacy 128-block volume ─────────────────────────── */

static int test_legacy_volume(void) {
    char buffer[32];
    char listing[128];
    size_t size = 0;

    mock_blocks = FS_DISK_BLOCK_COUNT;
    memset(disk, 0, sizeof(disk));
    if (fs_init() != FS_INIT_BLANK) return 1;
    if (!fs_format()) return 2;
    if (fs_init() != FS_INIT_READY) return 3;
    if (fs_version() != 6) return 4;
    if (!fs_create_dir("/home")) return 5;
    if (!fs_create_file("/home/a", "hello")) return 6;

    disk[0] ^= 0x01;
    if (fs_init() != FS_INIT_READY) return 7;
    if (fs_list_dir("/home", listing, sizeof(listing)) <= 0) return 8;
    if (strcmp(listing, "a\n") != 0) return 9;
    if (!fs_read_file("/home/a", buffer, sizeof(buffer), &size)) return 10;
    if (strcmp(buffer, "hello") != 0 || size != 5) return 11;
    if (fs_remove("/home")) return 12;
    if (!fs_remove("/home/a")) return 13;
    if (!fs_remove("/home")) return 14;
    if (!fs_check()) return 15;

    disk[FS_DISK_BLOCK_SIZE] ^= 0x80;
    if (fs_init() != FS_INIT_NEEDS_FORMAT) return 16;
    return 0;
}

/* ── phase 2: a volume that spans the whole disk ──────────────────── */

static int test_big_volume(void) {
    static char payload[3000];
    static char read_back[3004];
    size_t size = 0;
    uint32_t total = 0;
    uint32_t free_blocks = 0;

    mock_blocks = MOCK_MAX_BLOCKS;
    memset(disk, 0, sizeof(disk));
    if (fs_init() != FS_INIT_BLANK) return 20;
    if (!fs_format()) return 21;
    if (fs_init() != FS_INIT_READY) return 22;

    /* The bitmap now spans two blocks and the backup root sits at 3. */
    if (!fs_get_space(&total, &free_blocks)) return 23;
    if (total != MOCK_MAX_BLOCKS - 4 || free_blocks != total) return 24;

    for (uint32_t index = 0; index < sizeof(payload); index++) {
        payload[index] = (char)('A' + (index % 26));
    }
    if (!fs_create_file_data("/BIG.BIN", payload, sizeof(payload))) return 25;
    if (!fs_create_file("/A.TXT", "aaaa")) return 26;
    if (!fs_create_file("/B.TXT", "bbbb")) return 27;
    if (fs_init() != FS_INIT_READY) return 28;
    if (!fs_check()) return 29;

    if (!fs_read_file("/BIG.BIN", read_back, sizeof(read_back), &size)) return 30;
    if (size != sizeof(payload) ||
        memcmp(read_back, payload, sizeof(payload)) != 0) return 31;

    if (!fs_get_space(&total, &free_blocks)) return 32;
    if (free_blocks != total - 8) return 33; /* 6 + 1 + 1 blocks used */

    /* Shrinking a file must give its old blocks back. */
    if (!fs_write_file("/BIG.BIN", "tiny", 4)) return 34;
    if (!fs_check()) return 35;
    if (!fs_get_space(&total, &free_blocks)) return 36;
    if (free_blocks != total - 3) return 37;

    /* An overlapping range keeps every checksum valid but must still be
     * rejected by the consistency check. */
    {
        uint32_t a_block = read_entry_block(2);
        uint32_t b_block = read_entry_block(3);
        poke_entry_block(3, a_block);
        rewrite_primary_root();
        if (fs_init() != FS_INIT_READY) return 38;
        if (fs_check()) return 39;

        poke_entry_block(3, b_block);
        rewrite_primary_root();
        if (fs_init() != FS_INIT_READY) return 40;
        if (!fs_check()) return 41;
    }

    /* One bit marked for a block no file owns: same story. */
    {
        uint8_t *bitmap = disk + FS_DISK_BLOCK_SIZE;
        bitmap[8191 / 8] |= (uint8_t)(1u << (8191 % 8));
        root_write_u32(disk + 464, root_fnv1a(bitmap, MOCK_MAX_BLOCKS / 8));
        rewrite_primary_root();
        if (fs_init() != FS_INIT_READY) return 42;
        if (fs_check()) return 43;
    }
    return 0;
}

/* ── phase 3: a legacy v5 volume on a big disk is upgraded ────────── */

static void craft_legacy_volume(void) {
    uint8_t *root = disk;
    uint8_t *bitmap = disk + FS_DISK_BLOCK_SIZE;
    uint8_t *backup = disk + FS_DISK_BLOCK_SIZE * 2;
    const char *content = "legacy notes";

    memset(disk, 0, sizeof(disk));

    /* entry 0: the root directory */
    root[0] = '/';
    root[16] = 2; /* FS_INODE_DIR */

    /* entry 1: a file whose data sits at block 3 (v5 first data block) */
    memcpy(root + 28, "/MIG.TXT", 8);
    root[28 + 16] = 1; /* FS_INODE_FILE */
    root_write_u32(root + 28 + 20, 3);
    root_write_u32(root + 28 + 24, (uint32_t)strlen(content));

    root_write_u32(root + 448, 2);           /* entry_count */
    root_write_u32(root + 452, 0x414E474Cu); /* magic   */
    root_write_u32(root + 456, 5);           /* version  */
    root_write_u32(root + 460, 3);           /* generation */

    bitmap[0] = 0x0F; /* blocks 0..3 in use */
    root_write_u32(root + 464, root_fnv1a(bitmap, 16));
    root_write_u32(root + 468, root_fnv1a(root, 468));

    memcpy(backup, root, 472);
    memcpy(disk + FS_DISK_BLOCK_SIZE * 3, content, strlen(content));
}

static int test_upgrade(void) {
    char buffer[32];
    size_t size = 0;
    uint32_t total = 0;
    uint32_t free_blocks = 0;

    mock_blocks = MOCK_MAX_BLOCKS;
    craft_legacy_volume();

    if (fs_init() != FS_INIT_MIGRATED) return 50;
    if (fs_version() != 6) return 51;

    if (!fs_read_file("/MIG.TXT", buffer, sizeof(buffer), &size)) return 52;
    if (size != 12 || memcmp(buffer, "legacy notes", 12) != 0) return 53;

    if (!fs_get_space(&total, &free_blocks)) return 54;
    if (total != MOCK_MAX_BLOCKS - 4) return 55;
    if (!fs_check()) return 56;

    /* The next boot sees an ordinary v6 volume. */
    if (fs_init() != FS_INIT_READY) return 57;
    if (!fs_exists("/MIG.TXT")) return 58;
    return 0;
}

int main(void) {
    int result = test_legacy_volume();
    if (result) return result;
    result = test_big_volume();
    if (result) return result;
    return test_upgrade();
}
