# Portable user applications and Photo Viewer

System modules still reside in C:\OS and retain their privileged/registered
identity checks. User programs are a separate OSM1 Program class (ID 0x100,
32-bit x86, ABI 33, relocatable, at most 64 KiB flat image). The same
bounds/checksum/relocation validation is applied before creating a new Ring 3
process. The executable must be outside C:\OS, but can be opened from any
mounted volume by Files in graphics mode. It does not have to be registered
in modules.def. The packer command is mkiso user-app INPUT.exe OUTPUT.app.

The initial capability profile grants Basic, ReadFiles, Shared, Windows and
Surfaces; it does not grant system UI, file writes, device control, or task
management. Files invokes DocExecutePath (0x0a11); the kernel copies the optional
document pathname into the application's argument record. Existing privileged
modules cannot be launched by renaming or copying them as user apps.

The original demo app is D:\Apps\Photo.app. D:\Photos contains BMP, PNG and JPEG
samples generated for this project (two original generated scenes, one in two
formats). Double-clicking a supported image opens the default viewer at that
path; after relocating it, direct launch from its new path remains supported,
but the default file association currently remains D:\Apps\Photo.app.
Open uses the common [GUI.LIB file dialog](file-dialog.md) with an image filter; Previous/Next walk the current directory;
Fit/100% switch image scale, arrows pan at 100%; resizing keeps aspect ratio.
The window owns a shared XRGB8888 surface; image decoding is user-mode only.

Decoder scope: BMP uncompressed 24/32-bpp; PNG 8-bit noninterlaced grayscale,
RGB, indexed, grayscale-alpha and RGBA (palette transparency); JPEG baseline
8-bit sequential grayscale or interleaved YCbCr. Progressive JPEG, PNG
interlace/16-bit, EXIF rotation, color management and other formats are not
implemented. Maximum 4096 pixels per side, 4,194,304 total pixels and 16 MiB
input; memory allocation failure or malformed data is reported in the viewer.

Build: tools/build.ps1. Test: set OS_QEMU_PHOTO=1 and run.cmd -Test -NoBuild
with a private test root. Standard QEMU regression seeds remain unchanged;
the release disk and portable photo scenario include the new D: sample folders.

## Optional application metadata (Stage 6)

Use `mkiso user-app INPUT.exe OUTPUT.app "Display title" 11` to attach optional
APPM v1 metadata (ASCII display title, standard icon index; -1 for generic).
The record travels with the executable when copied or renamed. Legacy images
without the record still load, showing a generic icon. The full validated
OSM1 executable loader and capability checks remain unchanged. See
[Stage 6](stabilization-stage6.md) for the wire layout and limitations.
