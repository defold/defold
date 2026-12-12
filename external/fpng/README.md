# fpng

The screenshot library uses the in-memory encoder and helpers from fpng 1.0.6 as distributed with the Defold Automation Bridge. The private `dmScreenshotFpng` namespace lets an extension link its own copy. The original Unlicense and attribution are in `fpng.cpp`. [Automation Bridge source](https://github.com/defold/extension-automation-bridge/tree/941fc93f8b9eb6fa81ca9d70df892ed0ad689d0c/automation_bridge/src/fpng) · [Upstream fpng revision](https://github.com/richgel999/fpng/tree/925796543b9d26b8edfcdcecd94c1dac280f29fc)

Defold keeps the one-pass RGBA8 encoder and the uncompressed fallback. The caller supplies a buffer sized by `fpng_get_buffer_size()`. The encoder filters one row at a time and writes stored Deflate blocks directly from the original pixels if compression would exceed the buffer. This removes dynamic allocations from the encoder.
