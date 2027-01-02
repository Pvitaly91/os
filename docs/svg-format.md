# FMTSVG.LIB — SVG image support

Installed at `C:\OS\Libs\FileTypes\FMTSVG.LIB`. Format ID 5, module ID 53, user library slot 12. The existing format ABI 1 layouts are unchanged. All rendering runs in Ring 3 via FORMAT.LIB; the kernel does not parse SVG. The handler is loaded only for an SVG root signature (optional UTF-8 BOM, XML declaration and comments), not for ordinary text or an extension alone.

The default association maps `.SVG` to `D:\Apps\Photo.app`. Files, Settings file types, Photo's image chooser and previous/next navigation use the registered format. SVG previews work in Basic as well as Enhanced; the general image handler does not depend on UIFX.

## Rendering

- A standalone SVG with width/height, pixel units, viewBox and default aspect fit (or preserveAspectRatio="none").
- Paths: absolute/relative M L H V C S Q T A Z; bounded curve and elliptical arc subdivision.
- Rectangle/rounded rectangle, circle, ellipse, line, polygon, polyline, and nested groups.
- Solid RGB/hex colors and common named colors; fill rules, fill/stroke opacity, single-shape opacity, stroke width, butt/round/square caps, approximate round joins; inline style, translate and scale.
- Antialiasing uses four samples per axis. Transparent regions are composited onto white because FORMAT's existing image output is XRGB8888, without an alpha channel.
- The decoder supports an opt-in `DecodeAtSize` capability: set Image.width and Image.height (both nonzero, null pixels) for the requested output resolution. The legacy zero-dimension request still renders at native dimensions. Photo retains the original source bytes for SVG only and re-renders when the window size or Fit/100% mode changes. A failed resize retains the previous image. Clipboard image copy uses the current vector raster.
- The preview renders directly at the requested preview dimensions instead of allocating the native-sized SVG image first.

## Limits and supported profile

This is a static, deliberately bounded SVG profile, not a browser SVG engine or full PlutoSVG. File size up to 256 KiB; input coordinates within ±32768; maximum 4096 pixels on either output axis and 4 Mi pixels total; maximum 384 flattened path edges per shape, 256 shapes, 12 group nesting levels, and a bounded raster work budget. Preview uses the existing 320×240 bound and 4 MiB budget. Unsupported features include external references, embedded images, scripts, XML entities/DTD, text/font rendering, gradients, filters, masks, clipping paths, patterns, CSS stylesheets, animation, arbitrary transform matrices, skew and rotated groups. Arc rotation is approximated by a bounded angle table; stroke joins use rounded approximation. Group opacity requires a compositing layer and is rejected. Unsupported content fails without replacing the previously opened image.

## Tests

Host `shared_format_api` covers content detection, colors, viewBox, groups, paths, curves, arc, preview and sized rendering, malformed and unsupported inputs, allocation failures and missing handler. `module_format_and_utf8` and `stable_api_contract` check installation, associations and slot identity.

```powershell
$env:OS_QEMU_STOCK_GROUP='formats'
$env:OS_FORMAT_CASE='svg'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\svg -RamMiB 64 -Cores 4 -Ahci
```

The private test opens the installed system icons as ordinary SVG files, verifies preview and Photo, checks native/fit re-rendering, and proves the two consumers share the read-only Ring 3 library image with balanced mappings.
