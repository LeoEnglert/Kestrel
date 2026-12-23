# kestrel-cc inside Kestrel (KST-173): cc compiles C and C++ into verified
# native programs with GCC's cc1/cc1plus and GNU as/ld (built natively by
# tools/debian/ndeb.py build binutils gcc-14), the rewriter, kxepack and
# kverify (tools/kcc). /system/sdk/kcc holds the headers, the libraries
# (wasi-libc, libc++, the SDK's), the linker script and the import table.
# Until cc1 and as are built, cc is still xcc's (ports/wcc); then wcc is
# retired (not built, not installed).
comma      := ,
KCC_NOUT   := build/debian-native/out
# GCC 15 (the build machine's version) when built, else 14
KCC_GCC    := $(if $(wildcard $(KCC_NOUT)/gcc-15/cc1.kxe),gcc-15,gcc-14)
KCC_NATIVE := $(and $(wildcard $(KCC_NOUT)/$(KCC_GCC)/cc1.kxe),$(wildcard $(KCC_NOUT)/binutils/as.kxe))
KCC_SDK    := $(PROGS_OUT)/sdk/kcc
KCC_SYS    := build/kcc/sysroot
KCC_GCCINC := $(KCC_NOUT)/$(KCC_GCC)/include

ifneq ($(KCC_NATIVE),)
$(PROGS_OUT)/cc.kxe: tools/kcc/cc.c tools/kcc/kelf.h tools/kcc/kcc.py tools/kcc/krewrite.py tools/kcc/start.c
	tools/kcc/kcc -O2 -Itools/kcc tools/kcc/cc.c -o $@
$(PROGS_OUT)/krewrite.kxe: tools/kcc/krewrite.c tools/kcc/kcc.py tools/kcc/start.c
	tools/kcc/kcc -O2 tools/kcc/krewrite.c -o $@
$(PROGS_OUT)/kxepack.kxe: tools/kcc/kxepack.c tools/kcc/kelf.h isolator/iso_kxe.c tools/kcc/kcc.py tools/kcc/start.c
	tools/kcc/kcc -O2 -I. tools/kcc/kxepack.c isolator/iso_kxe.c -o $@
$(PROGS_OUT)/kverify.kxe: tools/kcc/kverify.c $(wildcard verifier/*.c verifier/*.h) tools/kcc/kcc.py tools/kcc/start.c
	tools/kcc/kcc -O2 -D_GNU_SOURCE -I. tools/kcc/kverify.c verifier/kxe.c verifier/verify.c verifier/x86_decode.c verifier/sha256.c verifier/rsa.c -o $@
$(PROGS_OUT)/cc1.kxe: $(KCC_NOUT)/$(KCC_GCC)/cc1.kxe
	cp $< $@
$(PROGS_OUT)/cc1plus.kxe: $(KCC_NOUT)/$(KCC_GCC)/cc1plus.kxe
	cp $< $@
$(PROGS_OUT)/as.kxe: $(KCC_NOUT)/binutils/as.kxe
	cp $< $@
$(PROGS_OUT)/ld.kxe: $(KCC_NOUT)/binutils/ld.kxe
	cp $< $@
# GNU make (KST-172), when built (ndeb.py build make-dfsg)
ifneq ($(wildcard $(KCC_NOUT)/make-dfsg/make.kxe),)
$(PROGS_OUT)/make.kxe: $(KCC_NOUT)/make-dfsg/make.kxe
	cp $< $@
PORT_KXES += $(PROGS_OUT)/make.kxe
endif
# mke2fs (KST-175), when built (ndeb.py build e2fsprogs): make image builds
# a Kestrel disk image inside Kestrel
ifneq ($(wildcard $(KCC_NOUT)/e2fsprogs/mke2fs.kxe),)
$(PROGS_OUT)/mke2fs.kxe $(PROGS_OUT)/mkimage.kxe: $(PROGS_OUT)/%.kxe: $(KCC_NOUT)/e2fsprogs/%.kxe
	cp $< $@
PORT_KXES += $(PROGS_OUT)/mke2fs.kxe $(PROGS_OUT)/mkimage.kxe
endif

# the SDK tree: wasi-libc's headers (and libc++'s in include/c++/v1), the SDK's
# overlays, GCC's own headers, Kestrel's; the libraries; crt0 and the start
# code (the same for every program) built once here; the linker script for GNU ld
KCC_PY = python3 -c "import sys; sys.path.insert(0, 'tools/kcc'); import kcc; $(1)"
$(KCC_SDK)/.done: tools/kcc/crt0.s tools/kcc/start.c tools/kcc/rt/posix.c $(wildcard tools/kcc/include/*.h) $(KCC_NOUT)/$(KCC_GCC)/cc1.kxe tools/kcc/kestrel.ld tools/kcc/kcompat.h tools/kcc/kcc.py \
		tools/kcc/imports.py $(wildcard sdk/include/*.h sdk/wasi/include/*.h sdk/wasi/include/*/*.h) $(wildcard runtime/*/*.c)
	rm -rf $(KCC_SDK) && mkdir -p $(KCC_SDK)/lib $(KCC_SDK)/include $(KCC_SDK)/.w
	cp -r $(KCC_SYS)/include/wasm32-wasip1-threads/. $(KCC_SDK)/include/
	cp -r sdk/wasi/include $(KCC_SDK)/include/sdk
	cp -r tools/kcc/include $(KCC_SDK)/include/kcc
	cp -rL $(KCC_GCCINC) $(KCC_SDK)/include/gcc
	cp -r sdk/include $(KCC_SDK)/include/kestrel
	cp $(KCC_SYS)/lib/wasm32-wasip1-threads/*.a $(KCC_SYS)/lib/wasm32-wasip1-threads/kestrel_crt.o $(KCC_SDK)/lib/
	cp tools/kcc/kcompat.h $(KCC_SDK)/
	python3 tools/kcc/imports.py > $(KCC_SDK)/imports.tsv
	$(call KCC_PY,kcc.gnu_script('$(KCC_SDK)/.w'))
	mv $(KCC_SDK)/.w/kestrel-gnu.ld $(KCC_SDK)/kestrel.ld
	$(call KCC_PY,kcc.assemble('tools/kcc/crt0.s'$(comma) '$(KCC_SDK)/lib/crt0.o'); kcc.compile_one('tools/kcc/start.c'$(comma) '$(KCC_SDK)/lib/start.o'$(comma) []$(comma) '$(KCC_SDK)/.w'); kcc.compile_one('tools/kcc/rt/posix.c'$(comma) '$(KCC_SDK)/lib/posix.o'$(comma) []$(comma) '$(KCC_SDK)/.w'))
	rm -rf $(KCC_SDK)/.w
	touch $@

# /system/src (KST-172): the programs' sources and what they include, and the
# Makefile that builds them all inside Kestrel (tools/selfhost/Makefile)
SRC_TREE := $(PROGS_OUT)/src
# and the runtime's (make kestrel: cc --linux, KST-173)
$(SRC_TREE)/.done: tools/selfhost/Makefile $(wildcard programs/*/* sdk/include/* sdk/gl/* sdk/gl/*/* sdk/k3d/*) $(wildcard ports/stb/*.h) $(LIB_SRCS) $(shell find runtime verifier isolator -name '*.h')
	rm -rf $(SRC_TREE) && mkdir -p $(SRC_TREE)/sdk $(SRC_TREE)/ports/stb
	cp -r programs runtime verifier isolator $(SRC_TREE)/
	cp -r sdk/include sdk/gl sdk/k3d $(SRC_TREE)/sdk/
	cp ports/stb/*.h $(SRC_TREE)/ports/stb/
	cp tools/selfhost/Makefile $(SRC_TREE)/GNUmakefile
	touch $@
PORT_FILES += $(SRC_TREE)/.done

# /system/sdk/linux: glibc and the kernel's headers for cc --linux (the
# runtime is a static Linux program), from Debian's signed packages
build/selfhost/linux/.done: tools/selfhost/linux-sysroot.py
	python3 tools/selfhost/linux-sysroot.py
$(PROGS_OUT)/sdk/linux/.done: build/selfhost/linux/.done
	rm -rf $(PROGS_OUT)/sdk/linux && mkdir -p $(PROGS_OUT)/sdk && cp -r build/selfhost/linux $(PROGS_OUT)/sdk/linux
PORT_FILES += $(PROGS_OUT)/sdk/linux/.done

PORT_KXES  += $(foreach p,krewrite kxepack kverify cc1 cc1plus as ld,$(PROGS_OUT)/$(p).kxe)
PORT_FILES += $(KCC_SDK)/.done
endif
