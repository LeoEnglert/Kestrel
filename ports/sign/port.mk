# sign: signs programs with the user's RSA-3072 key (KST-46), with mbedTLS.
$(PROGS_OUT)/sign.wasm: ports/sign/sign.c $(MBEDTLS_PREFIX)/lib/libmbedcrypto.a $(WASI_DEPS) | $(WASI_READY)
	$(WASI_CC) $(WASI_CFLAGS) $(MBEDTLS_DEFS) -I$(MBEDTLS_PREFIX)/include ports/sign/sign.c \
	    $(MBEDTLS_PREFIX)/lib/libmbedcrypto.a $(WASI_LIBS) -o $@

PORT_KXES += $(PROGS_OUT)/sign.kxe
