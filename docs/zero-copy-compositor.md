# Zero-Copy Surface Compositor (v32)

Module/driver ABI 32. User syscall ABI 16 and GDI ABI 2 are unchanged.

> v33: [System Surface API](system-surfaces.md) adds Shell and Taskbar direct-screen surfaces while retaining the v32 window-client path.

## Pixel path

v31: Ring 3 GDI -> Shared Memory -> uploadStride -> retained window plane -> blit -> framebuffer.
v32: Ring 3 GDI -> Shared Memory -> visible client fragments -> framebuffer.

DISPLAY.APP still calculates the validated composition plan. WINMGR.APP still
determines window geometry, stacking, focus and visibility. The kernel broker
validates the owner, token, mapping permissions, geometry and damage rectangle,
then obtains a **supervisor identity-mapped physical backing** from the private
Shared Memory object. The driver records a read-only source pointer and client
bounds per retained window plane. No physical address or VRAM mapping is
exported to Ring 3, and the driver never retains a user virtual pointer.

For each already validated blit, the rasterizer splits source rows into chrome
and client fragments. Chrome (title, border and other non-client pixels) comes
from the retained plane; the client portion is copied straight from the compact
shared surface into the framebuffer. Only visible fragments of the composed
damage are read. Movement, overlap and restore use the same source even when
the owning process has another CR3.

## Lifetime and fallback

Clear a registered client source before changing size, destroying a window,
switching to the legacy path or freeing shared backing. Driver drop/reset also
clears the registration, including the first window slot. If an explicit
release or legacy overlay needs to preserve contents, materialize the client
once into its retained plane before clearing. The legacy upload path remains
available for drivers without direct-source support. Low-memory direct mode
still does not allocate a Shared Memory surface for documents.

The compositor does not perform an extra client-to-cache copy on normal
SurfaceSubmit. The final framebuffer write remains necessary with software
composition. Retained planes remain allocated for trusted chrome and fallback;
v32 deliberately does not introduce extra buffers or claim that their memory is
eliminated. The surface uses single-buffer live contents: an unrelated repaint
during an application's in-progress write can show partially updated client
pixels. Damage publication is not an atomic page flip; immutable double
buffering would require extra memory or a separate transaction mechanism.
Isolation, clipping and backing lifetime are independent of that presentation
limitation.

## Verification

Host tests: compact source offsets, mixed chrome/client fragments, XRGB alpha
masking, out-of-range binding rejection, source mutation without intermediate
upload, preserve-on-clear, drop invalidation, and existing graphics checks.

Guest: ZERO COPY EXIT counters report direct submissions, avoided intermediate
upload pixels, upload pixels and exceptional materialization pixels. QEMU
checks every successful SurfaceSubmit uses the direct path in the normal
scenarios and that no intermediate upload/materialization occurs. Shared
memory, virtual memory and physical allocation exit checks remain enabled.
