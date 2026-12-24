CC = gcc
export TMPDIR ?= /tmp
CFLAGS = -Os -nostdinc -nostdlib -nostartfiles -ffreestanding -fno-builtin -fno-stack-protector \
         -fno-pie -no-pie -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-ident \
         -ffunction-sections -fdata-sections -Wall -Wno-unused-function
LDFLAGS = -static -no-pie -Wl,--gc-sections -Wl,-z,noseparate-code -s
OBJS = src/start.o src/main.o src/sys.o src/util.o src/config.o src/format.o src/git.o src/modules.o
all: bin/starship-fast
bin/starship-fast: $(OBJS)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS)
%.o: %.c src/minic.h src/defaults.inc src/assets.inc
	$(CC) $(CFLAGS) -c -o $@ $<
src/start.o: src/start.s
	$(CC) -c -o $@ $<
clean:
	rm -f $(OBJS) src/assets_data.o bin/starship-fast
.PHONY: all clean
