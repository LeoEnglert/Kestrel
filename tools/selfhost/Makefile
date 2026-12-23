# Kestrel's programs, built inside Kestrel (KST-172): /system/src/GNUmakefile
# (GNU make reads it before Makefile, the build machine's, in the full source).
#
#     cd /system/src
#     make -j4                  every program into ~/build/programs
#     make notes                one program
#     make OUT=DIR              somewhere else
#     make kestrel              the runtime: ~/build/runtime/kestrel
#     make image                both, and a bootable disk image of them:
#                               ~/build/kestrel.img (IMG_SIZE=3G)
#
# The same sources and the same compiler flags as the build machine's
# Makefile (programs/NAME/native: the GPU library kgl; "k3d" in it: the 3D
# library too). Each recipe line is one program run directly by make
# (posix_spawn); cc is kestrel-cc: GCC, the rewriter, as, ld, kxepack,
# kverify, and your signature.
SHELL  = /system/programs/shell.kxe
OUT   ?= $(HOME)/build/programs
CFLAGS = -O2 -Isdk/gl/include -Isdk/gl -idirafter sdk/include

PROGRAMS := $(notdir $(patsubst %/,%,$(wildcard programs/*/)))
NATIVE   := $(notdir $(patsubst %/native,%,$(wildcard programs/*/native)))

.PHONY: all clean list kestrel image $(PROGRAMS)
all: $(PROGRAMS:%=$(OUT)/%.kxe)
$(PROGRAMS): %: $(OUT)/%.kxe

$(OUT)/.dir:
	mkdir -p $(OUT)
	touch $@

# a program: its C files; the native ones with kgl (and k3d when named)
.SECONDEXPANSION:
$(OUT)/%.kxe: $$(wildcard programs/%/*.c) $$(wildcard programs/%/*.h) | $(OUT)/.dir
	cc $(CFLAGS) -o $@ $(wildcard programs/$*/*.c) $(if $(filter $*,$(NATIVE)),sdk/gl/kgl.c) $(if $(findstring k3d,$(if $(filter $*,$(NATIVE)),$(file < programs/$*/native))),-Isdk/k3d sdk/k3d/k3d.c)

# The runtime (KST-173): a static Linux program like the build machine's
# build/vm/kestrel -- cc --linux compiles it with GCC against glibc
# (/system/sdk/linux); every .c/.S of runtime, verifier and isolator but the
# main.c files is library code, as in the build machine's Makefile.
RT      := $(HOME)/build/runtime
RT_SRCS := $(filter-out %/main.c,$(foreach d,runtime verifier isolator,$(wildcard $(d)/*.c $(d)/*/*.c $(d)/*/*/*.c $(d)/*.S $(d)/*/*.S)))
RT_OBJS := $(RT_SRCS:%=$(RT)/%.o) $(RT)/runtime/main.c.o
RT_FLAGS = -std=gnu17 -O2 -Wall -Wno-unused-parameter -D_GNU_SOURCE -Iruntime -I.

kestrel: $(RT)/kestrel
$(RT)/kestrel: $(RT_OBJS)
	cc --linux -o $@ $(RT_OBJS) -lm
$(RT)/%.o: % $$(wildcard runtime/*.h runtime/*/*.h verifier/*.h isolator/*.h)
	mkdir -p $(dir $@)
	cc --linux $(RT_FLAGS) -c -o $@ $<

# Your distribution (KST-175): a Kestrel disk (ext4) like the build machine's
# tools/vm/build-image.sh makes -- your runtime and your programs, the rest of
# this system (the browser, the compilers, the SDK, the sources, languages)
# as it is here; no users' files, permissions or passwords. mke2fs makes the
# file system, mkimage fills it (the first source of a path wins). Boot it
# in a VM (the build machine: KESTREL_IMAGE=... tools/vm/run.sh) or write it
# to a disk's partition.
IMG      ?= $(HOME)/build/kestrel.img
IMG_SIZE ?= 3G
SYS       = /system
image: all $(RT)/kestrel
	-rm $(IMG)
	mke2fs -q -F -t ext4 -L kestrel $(IMG) $(IMG_SIZE)
	mkimage $(IMG) $(SYS)/kestrel=$(RT)/kestrel $(SYS)/programs=$(OUT) $(SYS)/programs=$(SYS)/programs $(SYS)/sdk=$(SYS)/sdk $(SYS)/data=$(SYS)/data $(SYS)/lang=$(SYS)/lang $(SYS)/share=$(SYS)/share $(SYS)/lib=$(SYS)/lib $(SYS)/src=$(SYS)/src $(SYS)/config/startmenu=$(SYS)/config/startmenu $(SYS)/config/startup=$(SYS)/config/startup $(SYS)/config/ca-certificates.crt=$(SYS)/config/ca-certificates.crt $(SYS)/config/localtime=$(SYS)/config/localtime $(SYS)/config/timezone=$(SYS)/config/timezone $(SYS)/config/zoneinfo=$(SYS)/config/zoneinfo $(SYS)/config/permissions=- $(SYS)/logs=- /programs=- /users/user/appdata=- /proc=- /sys=- /dev=- /tmp=- /run=-
	@echo Your Kestrel: $(IMG)

list:
	@echo $(PROGRAMS)

clean:
	rm -r $(OUT)
