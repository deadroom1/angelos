#include "registry.h"
#include "iso9660.h"
#include "inode.h"
#include "install.h"
#include "../utils/string.h"

/* A .rgs file is small plain text; one ISO sector plus change covers it. */
#define REGISTRY_SEED_SIZE 2048

static char registry_seed_buffer[REGISTRY_SEED_SIZE];

static int registry_seed_one(const char *cd_name, const char *volume_path,
                             int refresh) {
    size_t size = 0;

    install_trace_at(16, "read", cd_name);
    if (!iso9660_read_file(cd_name, registry_seed_buffer,
                           sizeof(registry_seed_buffer), &size)) {
        install_record_failure("FAIL read", cd_name, (const char *)0);
        return 0;
    }
    if (size == 0) {
        install_record_failure("FAIL empty", cd_name, (const char *)0);
        return 0;
    }

    /* Keep whatever the user already has unless this file is refreshed. */
    if (!refresh && fs_exists(volume_path)) return 0;

    install_trace_at(16, "write", volume_path);
    if (fs_exists(volume_path)) {
        if (!fs_write_file(volume_path, registry_seed_buffer, size)) {
            install_record_failure("FAIL write", volume_path, (const char *)0);
            return 0;
        }
    } else if (!fs_create_file(volume_path, registry_seed_buffer)) {
        install_record_failure("FAIL write", volume_path, (const char *)0);
        return 0;
    }
    /* Same read-back check as for the programs: a .rgs that did not land
       would otherwise only show up much later as a broken registry. */
    return install_verify_file(volume_path, registry_seed_buffer, size);
}

int registry_seed_from_cd(void) {
    /* iso9660_read_file matches names case-insensitively, so the CD names do
       not have to match the volume names exactly. */
    if (!iso9660_available() || !fs_exists("/")) return 0;

    int written = 0;
    if (registry_seed_one(REGISTRY_SYSTEM_PATH, REGISTRY_SYSTEM_PATH, 1)) {
        written++;
    }
    if (registry_seed_one(REGISTRY_USER_PATH, REGISTRY_USER_PATH, 0)) {
        written++;
    }
    return written;
}
