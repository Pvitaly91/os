# Editor Clipboard integration (Stage 6)

EDITOR.APP remains one Ring 3 program with graphical and native text interfaces.
It uses CLIPBRD.LIB to exchange UTF-8 text through the existing CLIPBRD.APP
service. No Editor-specific clipboard service, new syscall, or additional
executable is needed. Clipboard library loading is deferred until a clipboard
command or opening the Editor context menu. The session clipboard remains
available when the originating Editor closes or graphics mode changes.

## Input and editing

- Ctrl+C copies the selected byte range; Ctrl+X publishes it and only then
  deletes the selection; Ctrl+V inserts text or replaces the selection;
  Ctrl+A selects the whole editable document.
- Shift+arrows / Home / End extend a selection, while unmodified horizontal
  arrows collapse the range in the corresponding direction. Mouse left-drag
  selects text in native graphics. Typing, Backspace and Delete replace or
  remove the selected range. Selection is highlighted in both interfaces.
- PS/2 translated Set 1 decoding tracks left/right Ctrl and Shift separately,
  including extended scancodes and modifier reset after queue loss. Existing
  event codes are unchanged; new generic clipboard/selection codes are
  appended. Unsupported Ctrl chords cannot insert printable characters.
- Right-click the graphical document to use GUI.LIB's Copy, Cut, Paste and
  Select all menu; unavailable commands are disabled. A menu Paste uses the
  snapshot captured at opening. Escape/outside press dismisses the popup.

## Data integrity and limits

TextBuffer stores selection boundaries as byte offsets; UTF-8 code-point
and CRLF navigation avoids splitting multibyte characters or CRLF. Pasted
text is read into temporary caller-owned storage, checked for valid editable
UTF-8, then the actual resulting document size is reserved before replacing
any bytes. A failed copy, rejected format, stale snapshot, or memory shortage
keeps the document and selection intact. Original line endings are preserved.
Clipboard payload limit remains the existing service-wide 1 MiB per snapshot;
this is not a document-size limit. Unsupported control characters and file
path lists are not inserted as document text. Version-checked Save/Save As and
unsaved-change prompts are unchanged. The read-only paged stream viewer does
not yet expose selection/clipboard editing. The selection unit is a UTF-8
code point (CRLF grouped), not a Unicode grapheme cluster. Text mode supports
keyboard selection, not mouse selection or context menus. Other applications
can use the new input codes but are not automatically changed in this stage.

## Validation - 2026-12-28

Release `build/clipboard-stage6/system-1d28faf6a59c`, 58 artifact hashes.
Complete x64 + Win32 host tests: 30/30 + 30/30, including modifier state,
reset, reverse UTF-8 selections, CRLF splice, replacement and failure atomicity.
Independent system disk verification passed. EDITOR.APP image is 49152 bytes.

QEMU group `editor-clipboard` uses actual Ctrl chords, left/right Ctrl,
Shift+Left, mouse drag and GUI context Copy; checks rejection of file-path
clipboard data; exchanges Ukrainian text between concurrently open Editor
processes; and pastes into the text-mode program. Independent FAT32 readback
compares four saved files exactly, including copied/restored CRLF and a single
Cyrillic code point. 64 MiB fixture, peak managed RAM 11820 KiB, no leaked
managed blocks, tasks, mappings, shared-memory objects or address spaces.

`editor-clipboard-large` copies a 159744-byte Unicode document from a GUI
Editor into a fresh text-mode Editor, dynamically grows its edit buffer,
appends one byte, then checks the entire saved 159745-byte document with the
host filesystem verifier. 64 MiB fixture, peak managed RAM 5416 KiB, zero
live managed blocks on clean shutdown.

Eight additional stock QEMU groups passed: `editor`, `clipboard-library`,
`clipboard`, `files-context`, `context-menu`, `double-click`, `low-ram`,
`storage`. Low-RAM 2/3 MiB direct-rendering regression passed. These are
scenario measurements, not a comprehensive benchmark. All tests use isolated
C:/D: images. Evidence: `build/clipboard-stage6/build.log`,
`qemu-editor-clipboard*.log`, `regression-*.log`, and corresponding test
screenshots and COM1/QMP logs. The two Editor clipboard test disk pairs remain
available for readback; redundant regression image copies may be discarded.

Reproduce either explicit group by setting `OS_QEMU_STOCK_GROUP` to
`editor-clipboard` or `editor-clipboard-large` and executing
`tools/vm.ps1 -Test -NoBuild -BuildRoot build/clipboard-stage6`.