# ADR-0011: Verify once, then trust a tamper-proof record

- Status: accepted
- Date: 2026-12-15

## Context
The verifier checks every image before it runs. Repeating a full check at each launch is unnecessary.

## Decision
1. An image is verified in full once, when it is installed or first run on a device.
2. The result is stored as a record `sha-256(image) → verified, ABI version` in a
   **tamper-proof store**: owned by the OS, on the read-only/signed system
   partition (security layer 5), write-protected for all apps.
3. At launch the loader hashes the image and looks the hash up. On a hit it
   skips verification; on a miss, a mismatch or a changed verifier it verifies again.
   Hashing is proportional to file size and far cheaper than verification.
4. The verifier stays in the OS and remains the source of truth. A record is only
   a cache of its decision.

## Sending a program to another laptop
The receiving laptop verifies the image itself on first run (no trust in the
sender needed). A signature by the sender's OS could mark "verified there",
but would make the receiver depend on the sender's machine being honest.

## Not adopted: STARK proofs
A proof that "this image passed the verifier" is possible in principle, but
needs the verifier as an arithmetic circuit, large proving work at install
time, and proof verification code in the trusted base. Verification is a fast
linear pass, so there is nothing to save that justifies this. Revisit only if
verification time ever becomes a measured problem.

## Implementation (KST-16 follow-up, verifier/cache.h)
`kv_verify_image()` verifies a `.kxe` in full (container + code) and returns
the record `{sha-256(image), verifier version, ABI version, format minor}`;
`kv_verify_cached()` hashes, looks the digest up in the store
(`kv_cache_open/lookup/put`, append-only file, records chained by SHA-256 so
that tampering or truncation is detected on open) and only verifies on a miss
or a verifier-version change. Where the store lives and how it is protected
(read-only system partition, signed chain root) is the installer's/loader's
part and not built yet.

## Consequences
- A forged cache record would let unsafe code run; the store's integrity is
  therefore part of the security model.
- Verifier updates invalidate the cache (versioned records).
