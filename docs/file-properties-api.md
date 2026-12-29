# File Properties API (stage 13)

## User interface

Right-click a single file or folder in graphical Files or Desktop and choose
Properties. General shows the stored name, type, containing folder, logical
size, recursive file/folder count (for folders), creation/modification/access
metadata and FAT attributes. File properties are read-only; changing the target
of a shortcut is a separate explicit action. Drive entries are also inspectable
in the Files drive list. Large lists can be scrolled with Up/Down.

F5 refreshes general metadata and restarts a folder scan. The Shortcut and
Module tabs are available for the corresponding file types; Tab switches tabs.
Shortcut: F2 selects the editable path, type an absolute file or folder path
or use Browse (F3) for files. Apply/Enter saves; Close/Esc discards unapplied
changes. Broken links may be repaired if the .lnk itself is writable. Links to
other shortcuts and drive roots are rejected. Protected and read-only links
are not editable. The original writer uses FileSaveVersion, not the dialog
process; a conflicting modification returns an error to the caller. Link
editing is a document write, not an undoable FILEOPS transaction.

Module: reads the OSM1 header for .app, .lib and .drv; reports format, role,
architecture, ABI, identifier, image size, relocation count and declared app
name when available. Header inspection is not a full image-loader validation
or a checksum/signature verification. No executable code is loaded for inspection.

## Public Ring 3 interface

Include `apps/file_properties_api.hpp`. `user::fileDetails(path,out)` calls
additive `FileDetails` (0x0109, ReadFiles) using a StatRequest and fixed 800-byte
FileDetails record. Existing 784-byte FileInfo and FileStat/FileList ABI are
unchanged. The added fields are packed FAT creation, modification and accessed
(date high word, time low word), plus accessTime (0 for FAT date-only, 1 for
exFAT). Timestamp zero means not recorded. These are local on-disk times;
FatFs does not record every read as a new access timestamp. The existing
staged-save mechanism may recreate the file, so creation reflects the stored
metadata rather than a separate immutable original date. Root directories may
have no stored timestamps. FAT timestamps have two-second resolution; exFAT
subsecond/time-zone offsets are not exposed by this API.

`user::showFileProperties(path, changed)` opens `DIALOG.APP` through the
existing ModalRun API (`ModalProperties`). Read-capable graphical apps may
inspect files; the calling process must also have WriteFiles to apply shortcut
edits. The dialog process only has read authority. The direct desktop has no
managed client window; its narrow SystemProperties (0x0c0f, SystemUI) request
validates a direct Desktop child and routes through a temporary centered
managed host. Retained Desktop menus already have a transient managed owner.
The ordinary Files and portable client paths use their own window as owner.
A failed properties dialog returns Unavailable; cancel/close is not a write.
Directory-list pages in document clients use a temporary heap buffer, with a
single-entry stack fallback on allocation failure. The properties call is kept
out of the main file-browser stack frame; task stack limits are unchanged.

## Folder traversal

The dialog is an independent Ring 3 process. The scan advances one bounded
FileList page per iteration, checks the window event queue between steps and
yields to the scheduler. The iterative depth-first stack is heap-allocated and
proportional to depth, not the number of files. It sums logical file lengths,
including hidden/system entries; .lnk files are counted as files and their
referents are not traversed. Changes on the scanned drive invalidate the
result conservatively; partial totals are marked as such and F5 restarts it.
Close/Esc releases the scan state. This is an asynchronous UI scan, not a
separate persistent file-service job, and does not compute allocated cluster
size or a recursive permission summary.

## Scope

Single-object properties, native FAT/exFAT metadata, read-only attributes,
file-list scan, and editable link target. No attribute editing, aggregate
multi-selection dialog, full executable validation, allocated disk size,
or per-user access permissions are implemented in this stage.

## Verification (64 MiB QEMU)

Release build: `build/clipboard-stage13/system-4b4becf6b1e0`.
Host tests: 31/31 passed (including file Properties model and FAT/exFAT
timestamp assertions). QEMU selected groups: file-properties, files-context,
drag-drop all passed on the final guest. Tested the direct and retained Desktop,
shortcut target change followed by launching the new target, regular file,
recursive folder, application and library headers. C:\OS scan: 1,447,745 bytes,
46 files, 7 subfolders. Each run shut down cleanly with no remaining dynamic
memory blocks, shared-memory objects, task records or address spaces.
Evidence: `build/clipboard-stage13/accept-properties-verified/` (logs/screenshots).
Test disk copies were removed after testing; release disk images were retained.
Full resource-exhaustion and large-directory timing tests were not run.
