#!/usr/bin/env python3
"""Build a game package from a QuiverScript and the files that go with it.

    build_script_package.py COMPILER QCC SCRIPT QC_SOURCES GAME_DIR STAMP [DATA_DIR [CHARACTER_TOOL]]

The script is compiled into GAME_DIR/progs.dat. Everything under DATA_DIR,
its maps and dialogue files and whatever else, is copied into GAME_DIR as it
lies. With CHARACTER_TOOL (quivercharacter), each characters/*.chr among
them is then built into its model. A user's own game directory is never
touched: GAME_DIR is in the build.
"""
import pathlib
import shutil
import subprocess
import sys

compiler, qcc, script, qc_sources, game, stamp = map(pathlib.Path, sys.argv[1:7])
data = pathlib.Path(sys.argv[7]) if len(sys.argv) > 7 else None
game.mkdir(parents=True, exist_ok=True)
command = [str(compiler.resolve()), 'build', '--script', str(script.resolve()),
           '--game-dir', str(game.resolve()), '--qcc', str(qcc.resolve()),
           '--qc-source', str(qc_sources.resolve())]
result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
if result.returncode:
    print(result.stdout, file=sys.stderr)
    sys.exit(result.returncode)
copied = 0
if data:
    for source in sorted(data.rglob('*')):
        if source.is_file():
            target = game / source.relative_to(data)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, target)
            copied += 1
characters = sorted(f'characters/{path.stem}' for path in (game / 'characters').glob('*.chr')) if len(sys.argv) > 8 else []
if characters:
    result = subprocess.run([str(pathlib.Path(sys.argv[8]).resolve()), str(game.resolve()), *characters], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if result.returncode:
        print(result.stdout, file=sys.stderr)
        sys.exit(result.returncode)
stamp.write_text(f'QuiverScript package built from {script.name}, with {copied} files beside it and {len(characters)} characters built\n')
