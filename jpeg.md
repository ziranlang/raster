# Portable JPEG

`jpeg.h` reads 8-bit sequential T.81 Huffman images in one interleaved scan
(or one grayscale scan). The C99 SDK's `jpeglib.h` owns callbacks, metadata
and scanline state. Decoding retains two MCU rows for chroma interpolation,
so working memory depends on width alone. Destroy the reader after any callback escape.

The existing raster `encode.h` depends on host libjpeg. The Love module's
stb_image 2.34 (public domain or MIT) is a whole-image RGB loader that
converts CMYK before the caller sees it and tolerates incomplete scans.
Neither provides portable raw CMYK and the required warning behavior.
This implementation uses T.81 and an integer transform matrix with the
rounding of libjpeg-turbo 2.1.5 (IJG/BSD/zlib licenses). No upstream source
is embedded. Run `python3 src/compiler/frontends/c99/tests/jpeg.py` from
the SDK for native libjpeg versus saved ZX comparisons. Progressive,
arithmetic, multiscan and sampling factors above two are unsupported.

`jpeg_write.h` encodes 8-bit RGB or RGBA as sequential 4:4:4 YCbCr.
It discards alpha and buffers eight rows. `jpeg_tables.h` contains the T.81
Annex K quantization and canonical Huffman tables, read in wire order from
`cjpeg -quality 50 -sample 1x1`. The C99 destination adapter requires
non-suspending callbacks, explicit 1x1 sampling and complete tables.
