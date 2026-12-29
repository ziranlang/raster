# Portable PNG

`png_core.h`, `png_read.h` and `png_write.h` read and write PNG images line by
line in C99 on top of any `zlib.h`. The C99 SDK's `png.h` puts the libpng 1.6
calls over them: callbacks, `setjmp` errors, info structs and kept chunks.

The reader takes every color type and depth, `tRNS`, Adam7, `png_set_expand` and
`png_set_swap`. It holds two lines and one 8 KB block of compressed data, so its
memory depends on the width. The writer chooses filters by libpng's heuristic and
sends IDAT chunks of 8 KB. With the same zlib both write the same bytes.

Existing code was not enough. `encode.h` compresses a whole RGBA image at once.
The compiler's icon reader rejects interlacing and images over 4096 pixels. The
stb_image copies in Love and Cui skip chunk sums and metadata. No upstream source
is embedded; libpng 1.6.48 (libpng license 2.0) is the reference for behavior.

Messages, their order and the kept chunks follow libpng 1.6.48, including its
warning for a `hIST` chunk after the palette. Differences:

- The contents of `iCCP`, `pCAL` and `sCAL` are not checked unless the caller
  keeps the chunk. Their place, length and sum are.
- Metadata is dropped after the checks. There are no `png_get_*` calls for it;
  use `png_set_keep_unknown_chunks`.
- Writing a palette and `png_read_row` with a display row fail with an error.

`python3 src/compiler/frontends/c99/tests/png.py` from the SDK root compares
saved ZX images with the system's libpng.
