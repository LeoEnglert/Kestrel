# Build of the isolator's command line tool `kestrel-iso` (KST-23).
#   make -C isolator        -> build/kestrel-iso
#   make -C isolator test   -> run the isolator tests (same as `make test` at the top)
# The library parts of isolator/ are also built into build/libkestrel.a by the
# top-level Makefile; this file only adds the tool's main (tool/main.c, named
# main.c so the top-level discovery skips it).
CC      ?= gcc
BUILD   ?= ../build
CFLAGS  := -std=gnu17 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes -Wno-unused-parameter -O2 -g -I..

ISO_SRCS := iso_emit.c iso_kxe.c iso_wasm.c wasm.c wasm_validate.c
ISO_OBJS := $(addprefix $(BUILD)/iso/,$(ISO_SRCS:.c=.o))

all: $(BUILD)/kestrel-iso

$(BUILD)/iso/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kestrel-iso: $(ISO_OBJS) tool/main.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tool/main.c $(ISO_OBJS) -o $@

test:
	$(MAKE) -C .. test

clean:
	rm -rf $(BUILD)/iso $(BUILD)/kestrel-iso

.PHONY: all test clean
