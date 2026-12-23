# mbedTLS 3.6 LTS (Apache-2.0): TLS for ports (curl). A library, no program.
MBEDTLS_VER    := 3.6.8
MBEDTLS_URL    := https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$(MBEDTLS_VER)/mbedtls-$(MBEDTLS_VER).tar.bz2
MBEDTLS_HASH   := sha256:bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b
MBEDTLS_DIR    := $(PORTS_OUT)/mbedtls
MBEDTLS_SRC    := $(MBEDTLS_DIR)/mbedtls-$(MBEDTLS_VER)
MBEDTLS_PREFIX := $(MBEDTLS_DIR)/prefix
# every user of the headers must see the same configuration
MBEDTLS_DEFS   := -I$(CURDIR)/ports/mbedtls -include $(CURDIR)/ports/mbedtls/use_kestrel_config.h

$(MBEDTLS_SRC)/.fetched:
	tools/ports/fetch.sh $(MBEDTLS_URL) $(MBEDTLS_HASH) $(MBEDTLS_DIR)
	touch $@

# all of library/*.c (known only after the download) plus ports/mbedtls/platform.c,
# compiled in parallel; one archive under the three names linkers look for
$(MBEDTLS_PREFIX)/lib/libmbedcrypto.a: $(MBEDTLS_SRC)/.fetched ports/mbedtls/kestrel_config.h ports/mbedtls/use_kestrel_config.h ports/mbedtls/platform.c | $(WASI_READY)
	rm -rf $(MBEDTLS_DIR)/obj $(MBEDTLS_PREFIX) && mkdir -p $(MBEDTLS_DIR)/obj $(MBEDTLS_PREFIX)/lib
	ln -s $(CURDIR)/$(MBEDTLS_SRC)/include $(MBEDTLS_PREFIX)/include
	cp ports/mbedtls/platform.c $(MBEDTLS_DIR)/obj/kestrel_platform.c
	ls $(MBEDTLS_SRC)/library/*.c $(MBEDTLS_DIR)/obj/kestrel_platform.c | xargs -P 8 -I{} sh -c \
	    '$(WASI_CC) -O2 -g0 -w -I$(MBEDTLS_SRC)/include -I$(MBEDTLS_SRC)/library $(MBEDTLS_DEFS) -c {} -o $(MBEDTLS_DIR)/obj/$$(basename {} .c).o'
	$(WASM_AR) rcs $@.tmp $(MBEDTLS_DIR)/obj/*.o
	cp $@.tmp $(MBEDTLS_PREFIX)/lib/libmbedtls.a && cp $@.tmp $(MBEDTLS_PREFIX)/lib/libmbedx509.a && mv $@.tmp $@
