# Common file dialog — User GUI ABI 2

The Open/Save As chooser is implemented once in Ring 3 GUI.LIB. Applications
call the common synchronous API, which starts the system component DIALOG.APP
with its own Ring 3 window and surface. The owner remains blocked until the
dialog returns, while other programs continue running. The window manager
redirects activation of the owner to its dialog. No kernel widget rendering
is involved. Closing the dialog cancels the operation, not the owning app.

## Interface

See `src/core/file_dialog.hpp` and `src/core/user_gui.hpp`.

- `FileDialogRequest`: Open or Save, initial absolute directory, optional
  filename, optional display label and a semicolon-separated extension filter
  (without dots). Filter matching ignores ASCII case; folders are always shown.
- `FileDialogHost`: client-local draw/present/event adapters and filesystem
  callbacks. `src/apps/file_dialog_api.hpp` supplies the filesystem callbacks
  using Ring 3 syscalls. Portable Window API clients use `showFileDialog` for
  the independent dialog (including resize and input handling). The lower-level
  `windowFileDialog` helper draws in a supplied local window; DIALOG.APP uses it
  to implement the common chooser. User pointers are validated and the request
  and result are copied across processes; no pointers are shared.
- `FileDialogResult`: a normalized absolute UTF-8 path (no automatic extension),
  and a replacement flag set only after a second explicit confirmation for an
  existing regular file. The chooser never creates or writes files. The caller
  must use exclusive create or checked replace; filesystem permissions and
  errors still apply.
- Results distinguish accept, cancel, close, shutdown and error. The common
  broker converts closing the chooser to cancellation for the owner.
- `src/core/modal.hpp` defines the fixed-size request/response protocol. The
  additive calls ModalRun (0x1100), ModalRead (0x1101), ModalReply (0x1102)
  carry the request, response and lifecycle; only DIALOG.APP can read/reply.
  The system component is not listed as a launchable application.
  ModalChooseApplication lets ASSOC.APP reuse the application picker without
  launching an app. When the provider is embedded, the visible Settings host
  is the modal window parent, but the response goes to the waiting provider.
- GUI ABI 1 clients can still load GUI.LIB through the original prefix;
  new applications request ABI 2 and use `UserGui::fileDialog`.

Navigation: Up, All drives, Desktop, drive links, double-click folders/files,
Prev/Next pages, arrow keys, PgUp/PgDn, Tab, F5 refresh and F6 toggle filter.
Enter accepts the current selection or typed filename/path; Esc cancels.
Selection supports UTF-8 filenames returned by the filesystem; keyboard entry
uses the OS's existing keyboard layout. Directory lists are paginated and
cached during editing. No preview pane, search index or recursive scan is used.

Editor uses the same dialog for Open (F3), a new document's Save (F2) and
Save As (F4). It validates UTF-8 content regardless of a filename's extension;
ordinary file-manager dispatch still uses the File Association Manager.
The text-mode editor retains its existing path prompt and accepts arbitrary
extensions as well. Photo Viewer uses the same chooser with an image filter.
Portable programs retain their current read-only filesystem capability profile;
Save selection does not grant write access. System paths remain protected.

Test: `$env:OS_QEMU_FILE_DIALOG='1'; .\run.cmd -Test -NoBuild`
