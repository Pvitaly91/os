# Stage 8 — Unified Icon System & UI Resources

## Runtime contract

- Source of truth: `assets/icons/*.svg`, with stable IDs in `src/core/ui_icons.def`.
- Installed, editable resources: `C:\OS\Icons\*.svg` (31 files). File contents are checked when building/verifying the system image; the live disk can be edited.
- Enhanced: GDI asks UIFX for an ID and a square size 16–64 px. UIFX asks the kernel for the registered SVG on first use, parses it and renders a 4×4 subpixel anti-aliased alpha mask at the requested size. GDI applies the theme/client color when blending. No pre-generated 22/44 px icon bitmap tables.
- Basic: no UIFX mapping, resource reading, SVG rendering or cache; existing icon primitives remain available.
- A cache miss uses an 8 KiB process-local, bounded FIFO coverage cache (up to 32 entries). Key: ID + pixel size; theme/color is not part of the key. The cache is not shared writable memory. A returned mask must be consumed before the next icon request.
- If a file is missing, oversized, corrupt or outside the supported SVG profile, the built-in vector source is used. There is no global switch to Basic for one invalid icon.
- Restart the affected rendering application or reboot to reliably see changes to an SVG already in cache. There is no live file watcher in this version.
- `UiFx2` extends the existing `UiFx` ABI without changing GDI/GUI or old callback layouts. The original v1 API retains the five IDs and 22/44 px sizes. The kernel read call accepts only fixed icon IDs, validates the destination, capacity and mapped UIFX client capability, and returns no arbitrary filesystem access. No SVG code is executed by the kernel.

## Supported SVG icon profile

The guest parser is deliberately narrower than general-purpose PlutoSVG. It accepts a single closed even-odd path inside an SVG with a 24×24 viewBox, optional standard xmlns, uppercase M/L/H/V/Z commands with explicit coordinates (0–24, up to three decimal places), up to 96 non-degenerate edges, at most 2048 file bytes. Multiple closed subpaths are supported. Whitespace between accepted tokens is allowed; attribute order is fixed. No comments, XML declaration, entities, scripts, external resources, strokes, curves, gradients, filters, transforms or multicolor layers. Example:

```svg
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
  <path fill-rule="evenodd" d="M2 2 H22 V22 H2 Z M6 6 H18 V18 H6 Z"/>
</svg>
```

The restricted renderer allows freestanding x86 with a 60 KiB image limit. PlutoSVG/PlutoVG still validate the source assets in the host baking tool (PlutoVG creates corner coverage); FreeType glyph coverage and AHEasing lookup are still static. For arbitrary SVG features a separate larger guest library and memory budget will be needed.

## Resource maintenance

Edit the SVG in the source catalog, then run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\uifx\icon-sources.ps1 -Update
```

The generated header holds SVG **text** as a recovery copy, not raster icons. The normal builder checks source consistency and packages all resources; the FAT32 verifier compares size, attributes and SHA-256. In an already installed OS replace the matching file directly; no rebuilding needed for that installation.

## Test commands

```powershell
$env:OS_QEMU_STOCK_GROUP='uifx'
$env:OS_UIFX_CASE='icons'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\icons -RamMiB 64 -Cores 4 -Ahci
```

Use a build made with `-UiMetrics` for diagnostics. The case uses private disk copies with original, replaced, malformed and missing drive SVG; compare the actual rendered drive-list pixels. Host test `uifx_assets_and_abi` tests each resource at five sizes, cache hits/evictions, custom input, fallback, legacy ABI and bounds.
