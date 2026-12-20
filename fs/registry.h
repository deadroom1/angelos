#ifndef FS_REGISTRY_H
#define FS_REGISTRY_H

/* The registry is stored as plain .rgs text files. The boot CD carries the
 * canonical copies and they are seeded onto the HDD volume at start-up. */

#ifdef __cplusplus
extern "C" {
#endif

#define REGISTRY_SYSTEM_PATH "/SYSTEM.RGS"
#define REGISTRY_USER_PATH   "/USER.RGS"

/* Copies the .rgs files from the boot CD onto the HDD volume.
 *
 * SYSTEM.RGS is refreshed on every boot: the registry editor treats it as
 * read-only, so the CD stays the single source of truth for it.
 * USER.RGS is only written when it is missing, so edits made with the
 * registry editor survive a reboot.
 *
 * Returns the number of files written. */
int registry_seed_from_cd(void);

#ifdef __cplusplus
}
#endif

#endif
