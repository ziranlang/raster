# Portable JPEG

`jpeg.h` reads 8-bit sequential T.81 Huffman images in one interleaved scan
(or one grayscale scan). The C99 SDK's `jpeglib.h` owns callbacks, metadata
and scanline state. The first row request allocates padded component planes
for the full image. Destroy the reader after any callback escape.

The existing raster `encode.h` depends on host libjpeg. The Love module's
stb_image 2.34 (public domain or MIT) is a whole-image RGB loader that
converts CMYK before the caller sees it and tolerates incomplete scans.
Neither provides portable raw CMYK and the required warning behavior.
This implementation uses T.81 and an integer transform matrix with the
rounding of libjpeg-turbo 2.1.5 (IJG/BSD/zlib licenses). No upstream source
is embedded. Run `python3 src/compiler/frontends/c99/tests/jpeg.py` from
the SDK for native libjpeg versus saved ZX comparisons. Progressive,
arithmetic, multiscan and sampling factors above two are unsupported.
