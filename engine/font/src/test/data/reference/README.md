# Font rendering references

These references cover 641 native font rendering cases with 605 configuration-specific captures and nine pivot references shared by four configurations. Every case requires at least **98% foreground likeness**, measured over the union of actual and reference foreground pixels using RGB RMSE. Effect visibility, native assertions and independent edge-quality checks must also pass.

The 48 H cases cover scales 0.5, 1 and 2, interior opacity and fractional
outline widths. They compare edge coverage, stroke area and placement against
independent pixel-area coverage in `../../font_coverage.py`.
Original 1.13.1 captures in `1.13.1/` provide an informational comparison;
`1.13.1/sdf-edge-1.13.1-provenance.json` records their source and fixture origin.
The report shows Actual, Reference and Difference, with H images enlarged 4x.

Single-line tests use `ABCDEFGabcdefg 0123456789`. Full-layout English and Arabic paragraphs retain their frozen Lorem ipsum fixtures.

### Vector edge coverage (#14000)

The 88 Vector references for `face_only`, `effects`, `scaled`, `rich_style`,
`gradient_linear`, `gradient_radial` and `round_edge` were captured on arm64 macOS
with OpenGL from revision `28426265c0` and the new test fixture. For these
captures only, the test generator extended each face quad by one screen pixel
on all sides before uploading the vertices. It extrapolated the glyph UVs
and gradient coordinates by the same fraction of each axis, keeping the
outline and gradient fixed. The outline and shadow layers were unchanged.
Repeating the captures with half-pixel and two-pixel margins gave at least
99.94% likeness. The half-pixel margin covers the shader's antialiasing ramp
for these axis-aligned, single-sample captures.
The normal test run uses the production vertices directly.

For the four `vector_bank_multi_gradient_radial` captures, the reference
generator also applied the font size ratio (80 / 40) when measuring the
glyph bank's unpadded line bounds in `GetGlyphUnpaddedBounds`. This keeps
the radial gradient centered on the same three I glyphs as in the runtime
font. The resulting images match the corresponding runtime references
byte for byte. Without that scale, the gradient center is about 13 pixels
too low even when the glyph edges are fully visible.

The `round_edge` cases draw a single O at 24 px with a 1.5× transform and
a half-pixel downward offset. The independent check samples the bottom-center
pixel of the white glyph on black. To reproduce the expected coverage, use
the Java2D glyph outline at 16384 px/em with fractional metrics, scale it by
`36 / 16384`, and place its baseline at `(20, 10.5 + scaled ascent)` in
the 64 × 64 `vector_round_edge` capture.
Count the centers of a 256 × 256 grid inside the outline within each pixel.
Work Sans covers 33.73% of pixel (33, 44) and Source Code Pro covers 34.65%
of pixel (30, 46), measured from the top left. The check allows five percentage
points for differences between area sampling and the analytical shader.

Another 70 references previously captured the clipped edges in decorations,
curved text, Arabic, atlas growth and depth overlap. These were checked
independently using the unmodified vertex generator from `7b5f0ceb90`.
In a separate capture build, a copy of each projected face quad was extended
by one pixel perpendicular to each edge, using the quad area divided by the
opposite edge length to convert that distance to UV units. Repeating with
two pixels gave at least 99.32% likeness. The 16 depth captures had passed
the 98% threshold even with missing coverage at individual edge pixels.

### Other references

The five `ttf_vector_multi_color*.png` references cover 😀 🍎 🚀 in full plain/rich
layout, unsupported-flag fallback, and rich-text tint/underline behavior at 40 px.
They use the same 98% foreground likeness threshold. Capture inputs and hashes
are recorded in `color-emoji-provenance.json`.

The `ttf_sdf_single_radial_block_ellipse` references cover a four-stop radial
gradient over `Lorem ipsum\ndolor sit amet`, fitted to the block with a 45-degree
angle and radii 0.5 and 0.25. Legacy and full rich-text layouts each have a
reviewed reference. `radial-block-ellipse-provenance.json` records their inputs,
fixed capture geometry, and PNG hashes.

The `alignment/` references cover all nine pivots for issue #13339 using black
`Example` text over a 200×100 white box. They use the editor's native TTF preview
metrics for an offline font (legacy layout), while actual captures use Bob's
compiled glyph bank with its monospaced padding settings. The references were
visually reviewed together; no pixels were shifted or registered to the runtime
output. Comparison uses the fixed white-box region and white background so the
box and outer border do not dilute text-position errors. `alignment/provenance.json`
records generation inputs and PNG hashes. Generate a review candidate from
`engine/font` with:

```sh
./build/arm64-macos/src/test/test_font_bitmap_gen \
  --case compiled_sdf_single_pivot_center --alignment-preview --output build/pivot-preview
```

Replace `center` with `nw`, `n`, `ne`, `w`, `e`, `sw`, `s` or `se` for the other
pivots. This command writes candidates only; ordinary test runs compare compiled
fonts to the frozen references.

`provenance.json` records the checkout revision, dirty-worktree input hashes, executable identities, capture geometry, PNG hashes and the source of retained references. Generated reports include the case options and reproduction command; capture diagnostics are written to the build output. Captures use fixed off-screen targets without resampling or foreground cropping. The current generators use OpenGL; the adapter's driver identity is not recorded by this generator.

The previous patched-1.13.1 reference provenance is retained in `history/pre-current-reset-provenance.json`. Files under `patches/` document that historical generation process; they are not required to generate the current baseline.

From `engine/font`, run:

```sh
cmake --build ../build/arm64-macos --target generate_font_test_images
```

The standalone report is written to `build/font-render-report/index.html`, and captures to `build/font-test-images/`. Ordinary runs never replace accepted references or adjust thresholds. Reference updates require explicit review and acceptance, followed by a fresh capture run.
