# Box3D in Quiver

Erin Catto's Box3D, MIT licensed (`LICENSE`), from
https://github.com/erincatto/box3d at commit
`c49bcc63b0a4adabab43042cdcafd6cf9d5cedf3` (2026-11-30). Box3D calls itself
alpha software: its interface may change between commits.

Only the library is here: `src/` (less its CMake, natvis and pkg-config files)
and `include/box3d/`. Nothing in it is changed. `meson.build` builds it as a
static library, as C17 with `-ffp-contract=off` as Box3D's own CMake does;
its AVX2 path is chosen at run time.

Quiver calls it only from `Quake/phys_box3d.c`, which gives it Quake's units
and angles; `Quake/sv_box3d.c` is the server's use of that, and
`docs/physics.md` says what it does. To move to a newer Box3D, copy the same
files from the new commit over these, change the commit above and run
`tests/phys_box3d_test.c` and `tests/smoke_box3d.py`.
