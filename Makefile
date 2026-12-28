# PS5Tv - Build entry points (Linux or WSL).
# SPDX-License-Identifier: GPL-3.0-or-later

SHELL := /bin/bash
.DEFAULT_GOAL := app
-include .env

OPENGL_SDK := .deps/ps5-opengl/current
export APP_DEFINITIONS := GL_GLEXT_PROTOTYPES=1
export APP_INCLUDE_PATHS := src $(OPENGL_SDK)/include
export APP_STATIC_ARCHIVES := .deps/ps5-opengl/libps5opengl-group.a
export APP_IMPORT_STUBS := $(OPENGL_SDK)/lib/libSceAgc.so $(OPENGL_SDK)/lib/libSceAgcDriver.so
export PACBREW_PACKAGES := libavformat libavcodec libswresample libswscale libavutil libcurl zlib
# console_curl.c answers socket calls; threads.c fixes stacks and thread names.
export APP_WRAP_SYMBOLS := fcntl pthread_create pthread_set_name_np
export BUILD_JOBS ?= $(shell nproc 2>/dev/null || echo 2)
PS5_HOST ?=
FTP_PORT ?= 2120

.PHONY: app host test catalog fonts icon deploy clean help release

app:
	@bash tools/prepare-opengl.sh
	@bash tools/build.sh Folder

host:
	@bash tools/build-host.sh

test: host
	@build/host-app/tests

catalog: host
	@build/host-app/fetch_catalog assets/catalog.json

fonts:
	@bash tools/bake-fonts.sh

# Files for a GitHub release: make app, then make release VERSION=1.1.0
release:
	@bash tools/release.sh "$(VERSION)"

deploy:
	@test -n "$(PS5_HOST)" || { echo "usage: make deploy PS5_HOST=<console address>"; exit 2; }
	@bash tools/deploy-curl.sh "$(PS5_HOST)" "$(FTP_PORT)"

clean:
	@rm -rf -- build dist

help:
	@printf '%s\n' \
	  'make                              Build the app folder, dist/PPSA97810' \
	  'make deploy PS5_HOST=192.168.x.x  Copy it to the console over FTP (FTP_PORT=2120)' \
	  'make test                         Build the PC tools and run the unit tests' \
	  'make catalog                      Refresh the channel list built into the app' \
	  'make fonts                        Bake the fonts again (after a new list, for Asian names)' \
	  'make clean                        Remove build/ and dist/'
