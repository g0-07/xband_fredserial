#!/bin/sh
# Driver tests on the PC (needs Docker)
# Copyright (c) 2026 g0-07, MIT License (see LICENSE)
cd "$(dirname "$0")/.." || exit 1
MSYS_NO_PATHCONV=1 docker run --rm -v "$(pwd -W 2>/dev/null || pwd):/s:ro" -w /s/tests gcc:13 \
	sh -c 'gcc -std=gnu11 -g -fsanitize=address,undefined -Wall -Wno-unused -o /tmp/t driver_test.c && ASAN_OPTIONS=detect_leaks=0 /tmp/t'
