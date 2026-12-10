# Raster source review

Internal source review dated 2026-12-10 at `043f505`.

The typed client normalizes text drawing options, sends requests to the configured
Raster service and validates its acknowledgements and image handles. The Linux
provider uses Pango and Cairo to draw into canvases and encodes their pixels as a
runtime image resource.

Local checks covered identical Linux provider results and encoded pixels, Lua, 13
Linux and Chromium request and reply cases with fixture services, and fixture APK
builds for both Android ARM ABIs.

## Open findings

### RASTER-1 Canvas allocation has no aggregate byte budget

Low severity. `native.c`.

The provider bounds each canvas to 4096 pixels per side and keeps up to 64 live
canvases. A canvas holds RGBA pixels and can also retain a second encoded copy. The
provider has no cumulative allocation threshold.

Set an aggregate budget for pixel and encoded buffers if the service is exposed to
code that does not manage canvas lifetimes.

### RASTER-2 Integer fields are narrowed before range validation

Low severity. `native.c`.

The provider rejects non-finite input but converts finite canvas IDs, dimensions,
positions and weights to int before applying field limits. Out-of-range floating-
point conversion has undefined behavior in C.

Check representability and field bounds before converting to int while preserving
the existing truncation for values in range.

## Scope limits

The review covers the client and Linux provider. Pango, Cairo, system fonts and host
image cache behavior are outside this source review. The Chromium and Android
fixtures exercise client integration without rendering.

[Native service source](https://git.waozi.xyz/ziran/raster/src/commit/043f505c550b0c2ef33be59066fa8b64c04232eb/native.c)
[Typed client source](https://git.waozi.xyz/ziran/raster/src/commit/043f505c550b0c2ef33be59066fa8b64c04232eb/client.c)

The manifest follow-up at `ddc155630de1` verified the description edit.
All other manifest fields and reviewed source fingerprints matched.

The WebAssembly provider follow-up checked live multiline text and fill pixels
in Chromium, with live GTK pixels checked again on Linux. Integer fields now
check representability before conversion, and clipping uses wide coordinates.
The cumulative allocation finding remains open. The original review did not
cover the new browser text adapter.
