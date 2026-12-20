# AngelOS Registry Guide

## About the AngelOS Registry

The AngelOS Registry is a component of this system used for configuring the application and drivers of this operating system. It is a simple key-value store that is used to store configuration data for the system.

## How to Use the AngelOS Registry

To open the registry editor, open the system menu and select the **Registry** option.

You can also open a `.rgs` file directly from **Files**. File opening is resolved by file association (`fs/fileassoc.c`): `.rgs` files open in the Registry Editor, `.txt` files open in Notepad, and unknown extensions fall back to Notepad.

## Registry Files

- `/SYSTEM.RGS` — system registry (shown read-only in the editor).
- `/USER.RGS` — user registry (editable).
- `/appcfg.rgs` — file association/configuration registry (seeded from the CD to the HDD by the installer; can be edited).

## Registry Structure

The structure of registry files is similar to the Windows Registry style, but with unique tags and keys.

Example (`/appcfg.rgs`):

```
[RGS:APP_CONFIGURE]
rgsfiles=registry ; The registry files open with RegEDIT.
txtfiles=notepad  ; The text files open with Notepad.
cfgfiles=notepad  ; The Configuration Files open with Notepad.

[RGS:FILEEXTENSION]
registry=*.rgs   ; "*" means any registry file
textdocs=*.txt   ; "*" means any text file
configure=*.cfg  ; "*" means any config file
```

## Registry Tags

Registry tags look like this:

```
[RGS:TAG]
```

Common tags:

- `[RGS:OS_INFO]`: operating system information (name, version, kernel, architecture).
- `[RGS:DRIVERS]`: drivers status (keyboard, mouse, HDD, cd-rom).
- `[RGS:FILESYSTEM]`: filesystem information (type, version).
- `[RGS:UI]`: UI settings (theme, clock, guide).
- `[RGS:USER]`: user information (name, /home path).
- `[RGS:UI_OVERRIDES]`: UI overrides by user.
- `[RGS:APP_CONFIGURE]`: default programs for each file type.
- `[RGS:FILEEXTENSION]`: file extensions and their programs (`.rgs`, `.txt`, `.cfg`).
