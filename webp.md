# Portable WebP

`webp_read.h`, `webp_write.h`, `webp_demux.h` and `webp_mux.h` read, write and
take apart WebP files in portable C99. The C99 SDK's `webp/decode.h`,
`encode.h`, `demux.h` and `mux.h` put the libwebp 1.5.0 calls over them.

- Decoding covers VP8, VP8 with an alpha plane and VP8L, to 8-bit RGB(A). Loop
  filters and chroma interpolation follow libwebp, so the pixels are equal. YUV
  output, scaling, cropping and incremental decoding are not declared.
- Encoding is lossless and deterministic: a palette, the predictor and
  subtract-green transforms or none, whichever gives the smallest file. Lossy or
  near-lossless settings and YUV pictures fail with
  `VP8_ENC_ERROR_INVALID_CONFIGURATION`; no other mode takes their place. The
  bytes usually differ from those of libwebp, the pixels do not.
- Demuxing lists frames and chunks and accepts partial files. Muxing sets, gets
  and deletes chunks, replaces the image and assembles the file. Adding, taking
  out or timing frames, `WebPAnimEncoder` and `WebPAnimDecoder` are not declared.

The decoder also copies what libwebp's x86-64 code does with damaged data that
it accepts: the end of its bit window, 16-bit overflow in the inverse transform
and streams that no encoder writes. libwebp aborts when a muxed frame lies more
than 2^24 pixels out; here `WebPMuxAssemble` returns an error.

No existing module read WebP, and `encode.h` writes PNG only. No upstream source
is embedded: the formats are RFC 9649 and RFC 6386, whose tables are in
`webp_lossy_tables.h`, and libwebp 1.5.0 (BSD) is the reference for behavior.

`python3 src/compiler/frontends/c99/tests/webp.py` from the SDK root compares
saved ZX images with the system's libwebp.
