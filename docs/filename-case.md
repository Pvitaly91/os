# File and directory name conventions

The filesystem is case-preserving and case-insensitive (FatFs FAT12/16/32 and exFAT).
Names retain their stored spelling, including Unicode long names. Applications use
the same file API; the file manager does not manufacture a display-only name.
A save or overwrite retains the existing basename even if the caller used an
alternate spelling or a FAT 8.3 alias. An explicit rename can change only the case.

New system images contain:
- C:\OS\Apps\files.app, editor.app, settings.app
- C:\OS\Drivers, System, Tools, Libs, Configs
- C:\OS\Configs\settings.cfg
- C:\OS\kernel.bin, version.txt
- C:\Desktop\Files.lnk, Editor.lnk, Settings.lnk

OS stays uppercase as a product/system directory name. The module IDs, on-host
build artifacts and FAT 8.3 BIOS boot entries remain compatible with old names.
Existing disk images are not modified or migrated automatically. Existing user
files retain their original case (including all-uppercase names). FatFs case
comparison follows its Unicode implementation, not the full NTFS naming rules.

Regression tests exercise both FAT32 and exFAT, case-insensitive Unicode lookup,
duplicate prevention, case-only rename, stored names after remount, and FAT 8.3
alias lookup and save. System tests verify installed names and payloads.
