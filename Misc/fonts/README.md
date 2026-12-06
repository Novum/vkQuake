# Interface font sources

`ChakraPetch-Medium.ttf` is the source of the editor's interface font atlas,
`Misc/vq_pak/fonts/quiver_ui.png` and `.json`, which the build packs into the
embedded `vkquake.pak`. Chakra Petch is licensed under the SIL Open Font
License 1.1; see `ChakraPetch-OFL.txt`. The font file is unmodified.

Regenerate the atlas with `Misc/make_ui_font.py`:

```sh
python3 Misc/make_ui_font.py Misc/fonts/ChakraPetch-Medium.ttf Misc/vq_pak/fonts/quiver_ui \
    --msdf-atlas-gen /path/to/msdf-atlas-gen
```

The checked-in atlas was made this way, with msdf-atlas-gen built from commit
`6148900` using `-DMSDF_ATLAS_USE_VCPKG=OFF -DMSDF_ATLAS_USE_SKIA=OFF
-DMSDFGEN_DISABLE_SVG=ON`. Chakra Petch has no glyphs for the micro sign, the
small triangles, the check mark or the replacement character, so those are
absent from the atlas.

Without `--msdf-atlas-gen` the script uses its built-in generator, which needs
only Pillow and NumPy but writes a single-channel distance field; see
`docs/ui-controls.md`.

A mod directory (`-game`) can replace the font by providing its own
`fonts/quiver_ui.png` and `fonts/quiver_ui.json` in the layout msdf-atlas-gen
writes, with either `yOrigin`.
