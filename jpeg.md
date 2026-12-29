# Portable JPEG

`jpeg.h` reads 8-bit T.81 Huffman images: sequential files with one or more
scans, and progressive files with spectral selection and successive
approximation. The C99 SDK's `jpeglib.h` owns callbacks, metadata and
scanline state. Destroy the reader after any callback escape.

- `jpeg_segments.h`: source bytes, markers, tables and restart recovery.
- `jpeg_entropy.h`: Huffman codes and the coefficients of each kind of scan.
- `jpeg_samples.h`: inverse transform, smoothing, enlarging and colors.

A file with one scan needs one MCU of coefficients and two rows of MCUs of
samples, so its memory depends on width alone. Files with several scans also
store every coefficient (two bytes each) and are read to their end before the
first line, as in libjpeg.

Damaged files give the pixels, warnings and errors of libjpeg-turbo 2.1.5
with its x86-64 vector code: missing data becomes zeros, restart markers are
searched for, incomplete progressive files are smoothed over 5x5 blocks and
the transform wraps and clips at 16 bits. `msg_code` holds libjpeg's message
number. Trace messages (levels zero and up) are not sent.

The existing raster `encode.h` depends on host libjpeg. The Love module's
stb_image 2.34 (public domain or MIT) is a whole-image RGB loader that
converts CMYK before the caller sees it and gives no warnings.
This implementation follows T.81 and the behavior of libjpeg-turbo
(IJG/BSD/zlib licenses). No upstream source is embedded, only the smoothing
weights. Run `python3 src/compiler/frontends/c99/tests/jpeg.py` from the SDK
for native libjpeg versus saved ZX comparisons. Arithmetic coding, scaled
output and sampling factors that do not divide the largest are unsupported.

`jpeg_write.h` encodes 8-bit RGB or RGBA as sequential 4:4:4 YCbCr.
It discards alpha and buffers eight rows. `jpeg_tables.h` contains the T.81
Annex K quantization and canonical Huffman tables, read in wire order from
`cjpeg -quality 50 -sample 1x1`. The C99 destination adapter requires
non-suspending callbacks, explicit 1x1 sampling and complete tables.
