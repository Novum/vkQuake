#!/bin/sh
git ls-files -co --exclude-standard -z -- 'Quake/*.[chm]' ':!Quake/third_party/**' \
    'Shaders/*.frag' 'Shaders/*.vert' 'Shaders/*.comp' 'Shaders/*.inc' 'Shaders/*.[ch]' ':!Shaders/Compiled/**' |
    xargs -0 docker run --user "$(id -u):$(id -g)" -v "$PWD:$PWD" -w "$PWD" --rm ghcr.io/jidicula/clang-format:18 -i
