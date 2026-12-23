# ADR-0008: Temporary compartments for high-risk software (browser first)

- Status: accepted (temporary exception, to be retired)
- Date: 2026-12-15
- Decided by: product owner

## Context
The web browser runs untrusted JavaScript all day, using JIT compilers that
generate machine code at run time, which the verifier cannot check ahead of time.
Running it as a domain in the shared address space would also expose other
apps to Spectre-class leaks from JavaScript.

## Decision
High-risk software, starting with the browser engine (WPE WebKit), runs in a
**compartment**: separate Linux processes under seccomp + namespaces, talking
to the Kestrel runtime over shared memory and IPC with the same capability
checks as domains. To the user it is an ordinary Kestrel window.

This is an explicit, **temporary exception** to ADR-0001. The product owner's
long-term goal is that *all* software runs as verified domains in the single
address space.

## Exit criteria (when to retire compartments)
1. JIT support in the verifier model: JIT engines emit code into a domain
   via a runtime "code install" API that verifies each chunk before mapping it
   executable (verified JIT, NaCl-style), or the browser runs JavaScript JIT-less
   with acceptable speed.
2. Spectre mitigations at domain boundaries (KST-40) judged sufficient for
   running untrusted JavaScript in-process.
3. Browser ported to the isolated toolchain (its dependencies built via the isolator).

Each compartment is tracked on the board with a "retire compartment" item.
