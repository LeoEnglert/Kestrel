# Kestrel isolated image format (`.kxe`) — format version 1.0

Status: **draft for review** (KST-14). Companion of
[isolation-abi.md](isolation-abi.md) (ABI v1). Capabilities: ADR-0006.

The kxe parser runs in the trusted runtime on attacker-controlled bytes. It
MUST be written defensively, unit-tested and fuzzed like the verifier.

## 1. Conventions
- All integers are **little-endian**, unsigned unless stated otherwise.
- `u8/u16/u32/u64` = 1/2/4/8 bytes. Offsets are **file offsets** unless named
  `*_off` in a window context ("window offset", isolation-abi §2).
- Every structure is packed exactly as listed (no implicit padding); sizes
  are given and MUST be checked.
- "str" = `u32` offset into the STRINGS section designating a NUL-terminated
  UTF-8 string that lies completely inside that section. `0xFFFFFFFF` = absent.
  Offset 0 MUST hold the empty string.
- Reserved fields and flag bits MUST be written as 0 and MUST be rejected if
  non-zero (keeps future meaning unambiguous).

## 2. File layout

```
+-------------------+  offset 0
| header (128 B)    |
+-------------------+  header.section_table_off (8-aligned)
| section table     |  section_count x 32 B
+-------------------+
| section data ...  |  each 8-aligned, non-overlapping
+-------------------+
| SIGNATURE section |  optional, MUST be the last bytes of the file
+-------------------+  file_size
```

## 3. Header (128 bytes)

| Off | Type | Field | Rule |
|---|---|---|---|
| 0 | u8[8] | `magic` | `4B 58 45 00 0D 0A 1A 0A` ("KXE\0\r\n\x1a\n", catches text-mode mangling) |
| 8 | u16 | `format_major` | 1; a different major MUST be rejected |
| 10 | u16 | `format_minor` | 0; higher minors are accepted (see §8) |
| 12 | u16 | `abi_version` | Isolation ABI version of the code, 1 |
| 14 | u16 | `header_size` | 128 |
| 16 | u32 | `flags` | bit 0 `SIGNED` (a SIGNATURE section is present); others reserved |
| 20 | u32 | `section_count` | 1 ..= 1024 |
| 24 | u64 | `section_table_off` | 8-aligned, ≥ 128 |
| 32 | u64 | `file_size` | MUST equal the actual file size |
| 40 | u32 | `entry_export` | index into EXPORTS of the program entry, or `0xFFFFFFFF` (library / no entry) |
| 44 | u32 | reserved | 0 |
| 48 | u8[16] | `image_id` | random 128-bit id chosen by the producer (cache key, logs); not trusted |
| 64 | u8[64] | reserved | 0 |

## 4. Section table entry (32 bytes)

| Off | Type | Field | Rule |
|---|---|---|---|
| 0 | u32 | `type` | §5 |
| 4 | u32 | `flags` | loadable sections: bit 0 `R`, bit 1 `W`; others reserved. Never an X bit: only CODE is executable |
| 8 | u64 | `offset` | file offset of the data, 8-aligned |
| 16 | u64 | `size` | bytes in the file; `offset + size ≤ file_size` without overflow |
| 24 | u32 | `win_off` | loadable sections: window offset, 4096-aligned; otherwise 0 |
| 28 | u32 | `mem_size` | loadable sections: bytes in the window (≥ `size`, tail zero-filled); otherwise 0 |

Section data ranges MUST NOT overlap each other, the header or the section
table.

## 5. Section types

| Type | Name | Count | Loadable |
|---|---|---|---|
| 1 | CODE | exactly 1 | yes, R+X |
| 2 | RODATA | 0..64 | yes, R |
| 3 | DATA | 0..64 | yes, RW (bss = `mem_size − size`) |
| 4 | STRINGS | 0..1 (required if any str is used) | no |
| 5 | IMPORTS | 0..1 | no |
| 6 | EXPORTS | 0..1 | no |
| 7 | MANIFEST | 0..1 | no |
| 8 | MEMORY | exactly 1 | no (describes regions) |
| 9 | FUNCTABLE | 0..256 | yes (R or RW) |
| 10 | DEBUG | 0..64 | no, ignored by the loader |
| 11 | SIGNATURE | 0..1 | no |
| 0x40000000.. | optional/vendor | any | no, ignored |
| other | — | — | reject |

### 5.1 Window placement rules (all loadable sections + MEMORY regions)
- CODE: `win_off = 0x10000`, `size = mem_size`, `size % 32 == 0`,
  `size > 0`, `0x10000 + size ≤ 0x40000000`. Flags `R` (X implied).
- No loadable section or MEMORY region may overlap `[0, 0x10000)` (slot table),
  `[0x10000, page_up(code_end))`, the dynamic-code region, or each other.
- Every range lies within `[0, 2^32)` without overflow; `win_off` 4096-aligned;
  `mem_size` rounded up to 4096 for mapping (the extra bytes are zero).
- RODATA flags = `R`; DATA flags = `R|W`.

### 5.2 CODE
Raw machine code following isolation-abi §7 (bundle 0 = return landing pad).
The verifier checks it in full before anything is mapped executable.

### 5.3 STRINGS
Concatenated NUL-terminated UTF-8 strings. Byte 0 is NUL. Max 16 MiB.

### 5.4 IMPORTS
```
u32 count            ; ≤ 8176 (slots 16..8191)
u32 entry_size       ; 16
entry[count]:
  u32 module  (str)  ; e.g. "kestrel.fs"
  u32 name    (str)  ; e.g. "open"
  u32 sig     (str)  ; type signature, e.g. "i:pii" (ret:args; i=i32 l=i64 p=ptr f=f32 d=f64 v=void)
  u32 flags          ; bit 0 OPTIONAL: unknown -> ENOSYS stub instead of load failure
                     ; bits 8..15: index+1 into the manifest capability list (0 = none) (advisory)
```
Import *i* is bound to slot `16 + i`. The runtime's own API table is
authoritative for each import's signature and required capability: a `sig`
mismatch is a load error; the advisory capability index is only used to
explain prompts. Binding (ADR-0006): the slot gets the trampoline iff the
required capability is in `requested ∩ granted`, else the `EACCES` stub.

### 5.5 MANIFEST
```
u32 count
u32 entry_size       ; 16
entry[count]:
  u16 kind           ; 1 = CAPABILITY, 2 = METADATA
  u16 flags          ; CAPABILITY: bit 0 REQUIRED (refuse to start without it)
  u32 a (str)        ; CAPABILITY: capability string (ADR-0006 syntax, e.g. "net:connect:*:443")
                     ; METADATA:   key ("name", "version", "publisher", "description", "icon", "license")
  u32 b (str)        ; CAPABILITY: human-readable reason shown in the consent dialog
                     ; METADATA:   value
  u32 reserved
```
Requested capabilities are never granted automatically; policy decides
(ADR-0006).

### 5.6 EXPORTS
```
u32 count            ; ≤ 65536
u32 entry_size       ; 16
entry[count]:
  u32 name (str)     ; unique
  u32 code_off       ; offset from the start of CODE, multiple of 32, < code size
  u32 sig  (str)     ; signature as in IMPORTS
  u32 flags          ; bit 0 ENTRY (program entry), bit 1 CALLBACK (may be called by the runtime as event handler), bit 2 THREAD_START
```

### 5.7 FUNCTABLE
Loadable (RODATA- or DATA-like by flags). Content = array of 8-byte entries
`{u32 code_off; u32 type_id}` mapped at `win_off`. The loader SHOULD check
that each `code_off` is bundle-aligned and inside CODE (or `0xFFFFFFFF` =
null entry) to catch Isolator bugs early; isolation does not depend on it
(isolation-abi §7.7). Tables may extend into `mem_size` for growth.

### 5.8 MEMORY (exactly 1, size 64)
| Off | Type | Field |
|---|---|---|
| 0 | u32 | `heap_off` — window offset of the heap / Wasm linear memory (Wasm: `W`) |
| 4 | u32 | `heap_initial` — bytes mapped RW at start |
| 8 | u32 | `heap_max` — reserved bytes; growth via runtime import up to this |
| 12 | u32 | `stack_area_off` |
| 16 | u32 | `stack_area_size` |
| 20 | u32 | `stack_size` — default per-task stack (≥ 64 KiB) |
| 24 | u32 | `stack_guard` — PROT_NONE bytes below each stack (≥ 64 KiB) |
| 28 | u32 | `max_tasks` — 0 = runtime default |
| 32 | u32 | `dyncode_off` — dynamic-code region (isolation-abi §12), 0 = none |
| 36 | u32 | `dyncode_size` |
| 40 | u8[24] | reserved |
All values page-aligned (4096) where they denote offsets or sizes; regions
obey §5.1; `heap_initial ≤ heap_max`; `stack_size + stack_guard ≤ stack_area_size`;
`dyncode_off + dyncode_size ≤ 0x40000000`.

### 5.9 DEBUG
```
u32 kind     ; 1 = SYMBOLS, 2 = LINES (reserved), 3 = DWARF (opaque .debug_* blob), 4 = SOURCE_MAP (Wasm func index -> code)
u32 reserved
payload
SYMBOLS payload: u32 count; entries {u32 code_off; u32 size; u32 name (str); u32 flags}
```
Ignored by the loader and verifier; used by the IDE debugger and crash reports.

### 5.10 SIGNATURE (optional, last in file)
| Off | Type | Field |
|---|---|---|
| 0 | u32 | `algorithm` — 2 = RSA-3072, PKCS#1 v1.5, SHA-256 |
| 4 | u32 | reserved, 0 |
| 8 | u8[384] | publisher's modulus n, big-endian (3072 bits, top bit set) |
| 392 | u32 | public exponent, MUST be 65537 |
| 396 | u32 | reserved, 0 |
| 400 | u8[384] | signature over SHA-256 of file bytes `[0, offset_of_this_section)` |

Total 784 bytes. Header flag `SIGNED` MUST be set iff present. The signed
bytes include the header (flag, `file_size`) and the section table with this
section's entry, so nothing outside the signature itself can change. The
publisher's key id is the first 8 bytes of SHA-256(n) in hex (16 digits).
The signature identifies the publisher for policy ("programs of publisher K
may use ui"); it **never** replaces or skips verification (ADR-0002,
ADR-0006). An image whose signature does not match is refused (KST-46).
(Format 1.0 drafts named Ed25519 here; no producer ever wrote it.)

## 6. Loader checks (normative order)
1. Size ≥ 128; magic; `format_major == 1`; `header_size == 128`;
   `file_size` matches; reserved fields zero; `abi_version` supported.
2. Section table inside the file, 8-aligned, `section_count` in range; every
   entry: known type or ≥ 0x40000000; flags valid; data range inside file,
   8-aligned, non-overlapping; counts per type (§5).
3. STRINGS: last byte NUL, byte 0 NUL. Every str reference validated on use.
4. CODE, loadable sections and MEMORY regions: §5.1 placement.
5. IMPORTS / EXPORTS / MANIFEST: `entry_size` exact, `count * entry_size`
   equals data size minus 8, strings valid, export names unique,
   `entry_export` valid.
6. SIGNATURE: last, size 104, flag consistent; verify if policy wants it.
7. **Verifier** on CODE (isolation-abi §11). Only then map the window.

Every check failure rejects the image with a precise message; nothing is
mapped before step 7 succeeds. A verification result MAY be cached keyed by
SHA-256 of the whole file.

## 7. Example (informative)
A minimal "hello" image: header; section table with CODE (`win_off 0x10000`,
64 bytes: bundle 0 landing pad + one bundle with `main`), STRINGS, IMPORTS (1:
`kestrel.ui`/`message_box`), EXPORTS (`main`, code_off 32, ENTRY), MANIFEST
(`ui:windows`), MEMORY (heap at 0x100000, 1 MiB; stack area at 0x01000000,
16 MiB, 256 KiB stacks with 64 KiB guards).

## 8. Versioning
- `format_major` changes on incompatible layout changes; readers reject other
  majors.
- `format_minor` adds optional section types (≥ 0x40000000) or fields in
  reserved space whose zero value keeps the old meaning; readers accept higher
  minors.
- `abi_version` is independent: it describes the code (isolation-abi §14).
