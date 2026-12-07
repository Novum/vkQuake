# Full texture names

A BSP file holds a texture's name in 16 bytes, so a compiled texture can be
called `wall14_5` but not `walls/old_town/brick_red`. Quiver maps may use
material names of up to 255 characters, with folders. The compiler is given a
short stand-in for each such name, and the map records which full name every
stand-in is for in a BSPX lump, `Q_TEXTURE_NAMES`. The engine reads the lump
when it loads the map and looks for the texture's files under the full name.

A map without the lump loads exactly as before. An engine that does not know
the lump ignores it and shows the textures stored in the BSP.

## What the engine does with a full name

For a texture the lump names, the full name takes the short one's place when
the engine looks for files:

| File | Looked for, in order |
| --- | --- |
| Replacement image | `textures/<map>/<full name>`, `textures/<full name>` (PNG, TGA or JPEG) |
| Glow | the image's path with `_glow`, then `_luma` |
| [OpenPBR material](openpbr.md) | `textures/<map>/<full name>.openpbr`, `textures/<full name>.openpbr` |

A `*` at the start of the last part of the name, which marks a liquid, is `#`
in a file's name: `liquids/*slime` is `textures/liquids/#slime.png`.

What the texture *is* still comes from its short name, which is what the BSP
holds: a name beginning `*` is a liquid, `sky` a sky, `{` a fence and `+` and
a digit or letter an animation frame. A stand-in keeps those beginnings.

`imagelist` shows such a texture as `<model>:<full name>`, for example
`maps/yard.bsp:walls/brick_red`, whether its picture came from a file or from
the BSP.

The lump comes with the map, so its names are not trusted with the file
system: a name with an empty part, a `.` or `..` part, a backslash, a colon or
a control character is refused with a warning, and that texture keeps its
short name. A lump that is not well formed is ignored as a whole, with a
warning.

## Stand-ins

A name that fits in 15 characters and has no folder is its own compiled name
and needs no entry. Any other gets a stand-in made of the start of the last
part of its path, a tilde and four hexadecimal digits of a hash of the whole
name: `walls/brick_yellow` compiles as `brick_yell~579f`. The choice depends
only on the names in the map, so the same map compiles to the same stand-ins.

A name also gets an entry when the file it stands for is spelled differently:
the editor's material names are lower case, and `textures/walls/Brick_Yellow.png`
is only found under that spelling where file names are case sensitive. The
lump then gives the name as the file has it.

## Layout

All integers are little endian. Names are not terminated.

| Bytes | Field |
| --- | --- |
| 4 | version, 1 |
| 4 | number of entries |
| | then, for each entry: |
| 1 | length of the short name, 1 to 15 |
| *n* | the short name, as in the BSP's texture lump |
| 2 | length of the full name, 1 to 255 |
| *n* | the full name |

`Quake/texture_names.c` reads and writes the lump and has no engine
dependencies; `tests/texture_names_test.c` covers it.

## Faces that give a multiple of their light

A face can give a multiple of its material's own light (its
`emission_luminance`). The compiler keeps faces apart only by their texture,
so such a face is compiled under a stand-in of its own, chosen for the
material's name with `@` and the multiple after it: a lamp panel at four
times its light gets the stand-in for `lamp_panel@4`, as any long name does,
beside the plain `lamp_panel`. `Q_TEXTURE_NAMES` gives that stand-in the material's own full
name, so the same image and material files are found for it, and a second
lump, `Q_TEXTURE_EMISSION`, gives its multiple. A texture that lump does not
name gives its material's light as it is.

| Bytes | Field |
| --- | --- |
| 4 | version, 1 |
| 4 | number of entries |
| | then, for each entry: |
| 1 | length of the short name, 1 to 15 |
| *n* | the short name, as in the BSP's texture lump |
| 4 | the multiple, a 32-bit float, more than 0 and at most 65536 |

The engine draws such a face with a copy of its material whose
`emission_luminance` is multiplied, and Radiance and the lens flares take the
multiple too. A map whose lump is damaged still loads, with every face giving
its material's light as it is.

## From the editor

A playtest from the [map editor](map-editor.md) writes the lump itself. The
bundled compiler reads textures only from WAD files, so the editor also makes
a WAD for the build from the image files the map uses, under their stand-in
names, and removes it once the map is compiled. Each picture is reduced to
the size one tile of it covers in the world, at most 128 units a side, and to
the game's palette without its full-bright colours; that copy is what the BSP
stores, and what is seen if the image file is later missing. The game shows
the image file itself.
