#!/usr/bin/env python3
"""The playtest build's model-file stamp: the real Editor_ModelFilesStamp
sliced out of editor.c and compiled against a stub document.

The stamp decides whether a playtest of an unchanged document reuses its last
build. It must change when a placed model's file is touched or resized, and
must not change for a model that has no file of its own (one in a pak).
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def function(path, signature):
    source = (ROOT / path).read_text()
    start = source.index(signature)
    brace = source.index('{', start)
    end, depth = brace + 1, 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end] + '\n'


STUBS = r'''
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#define MAX_OSPATH 1024
typedef struct { char model[64]; } editor_map_model_t;
typedef struct { int num_entities; editor_map_model_t entities[4]; } editor_map_t;
static editor_map_t document = {.num_entities = 2};
static const editor_map_t *Editor_PointMap (void) { return &document; }
static int EditorMap_GetModel (const editor_map_t *map, size_t index, editor_map_model_t *model)
{ if ((int)index >= map->num_entities) return 0; *model = map->entities[index]; return 1; }
static const char *file_path = "";
static int COM_FileOSPath (const char *name, char *out, size_t size)
{ (void)name; if (!*file_path) return 0; snprintf (out, size, "%s", file_path); return 1; }
static int q_snprintf (char *out, size_t size, const char *format, ...) { (void)out; (void)size; (void)format; return 0; }
'''

MAIN = r'''
int main (int argc, char **argv)
{
	if (argc < 2) return 2;
	strcpy (document.entities[1].model, "progs/thing.mdx");
	file_path = argv[1];
	uint64_t first = Editor_ModelFilesStamp ();
	struct stat info; stat (argv[1], &info);
	/* Touching the file changes its stamp: a changed model must rebuild. */
	utimensat (AT_FDCWD, argv[1], NULL, 0);
	if (Editor_ModelFilesStamp () == first) { puts ("FAIL: a touch did not change the stamp"); return 1; }
	/* A model with no file of its own (in a pak) only stamps its name. */
	file_path = "";
	uint64_t pak_first = Editor_ModelFilesStamp ();
	if (Editor_ModelFilesStamp () != pak_first) { puts ("FAIL: a fileless model's stamp is not stable"); return 1; }
	puts ("PASS: the model stamp follows the model files");
	return 0;
}
'''


def main():
    sliced = function('Quake/editor.c', 'static uint64_t Editor_ModelFilesStamp (void)')
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        model = work / 'thing.mdx'
        model.write_bytes(b'MDX' * 64)
        source = work / 'stamp_test.c'
        source.write_text(STUBS + sliced + MAIN)
        binary = work / 'stamp_test'
        compile_result = subprocess.run(['cc', '-O1', '-o', str(binary), str(source)],
                                        capture_output=True, text=True)
        if compile_result.returncode:
            print(compile_result.stderr)
            return 1
        run = subprocess.run([str(binary), str(model)], capture_output=True, text=True)
        print(run.stdout.strip())
        return run.returncode


if __name__ == '__main__':
    sys.exit(main())
