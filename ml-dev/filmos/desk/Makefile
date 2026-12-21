# mfdark: M-Film's darkroom on a computer (Linux, any POSIX system with a C99 compiler; Windows: make windows)
#   make && ./out/mfdark -l /media/$USER/EOS_DIGITAL
# The camera's own darkroom code, built for a PC with FOS_FULL (the Full size, demosaiced) and
# big prints in pieces of 64 MB; the camera's build is not changed by either.
SRC = mfdark.c ../fos_dev.c ../fos_print.c ../fos_looks.c ../fos_film.c ../fos_gfx.c ../fos_jpeg.c ../fos_crx.c
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu99 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-format-truncation
CFLAGS += -DFOS_FULL '-DFOS_BIG_PIECE=(64 << 20)'
CFLAGS += -DMFILM_VERSION='"$(shell tr -d " \r\n" < ../../../VERSION)"'

out/mfdark: $(SRC) ../*.h
	mkdir -p out
	$(CC) $(CFLAGS) -o $@ $(SRC) -lm

# the same with AddressSanitizer and UndefinedBehaviorSanitizer
out/mfdark-san: $(SRC) ../*.h
	mkdir -p out
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all -fno-sanitize=signed-integer-overflow \
		-fno-omit-frame-pointer -o $@ $(SRC) -lm

# Windows (x86_64), cross-built with llvm-mingw (github.com/mstorsjo/llvm-mingw, its bin/ on PATH):
#   make windows  ->  out/win/mfdark.exe, static (Windows 10 1903 or later: the UTF-8 code page)
# No fork there: a frame's process is mfdark.exe again (MFDARK_FRAME); --worker stops on a line
# "cancel" on stdin instead of SIGTERM (WORKER.md).
WINCC ?= x86_64-w64-mingw32-clang
WINDRES ?= x86_64-w64-mingw32-windres
out/win/mfdark.exe: $(SRC) ../*.h mfdark.rc mfdark.exe.manifest
	mkdir -p out/win
	$(WINDRES) -O coff -o out/win/mfdark-res.o mfdark.rc
	$(WINCC) $(CFLAGS) -g0 -static -s -o $@ $(SRC) out/win/mfdark-res.o -lm
windows: out/win/mfdark.exe

clean:
	rm -rf out

PREFIX ?= $(HOME)/.local
install: out/mfdark
	mkdir -p $(PREFIX)/bin
	cp out/mfdark $(PREFIX)/bin/mfdark
