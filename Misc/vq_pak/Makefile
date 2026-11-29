HOST_CC = gcc
PAK_DIR := .
QUAKE_DIR := ../../Quake
BINTOC_EXE := ../../Shaders/bintoc
.DEFAULT_GOAL := $(QUAKE_DIR)/embedded_pak.c
include pak.mk

.PHONY: clean
clean:
	rm -f mkpak
	rm -f mkpak.exe
	rm -f ../../Shaders/bintoc
	rm -f ../../Quake/vkquake.pak
	rm -f ../../Quake/embedded_pak.c
