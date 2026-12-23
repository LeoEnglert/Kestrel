# ADR-0013: The shell is a trusted runtime component, not a domain

- Status: superseded by ADR-0015
- Date: 2026-12-15

## Context
ADR-0010 asks for one shell that composes programs through streams. KST-97
needed to decide whether that shell (`ksh`) is itself an isolated program (a
domain) or part of the trusted runtime.

## Decision
`ksh` is a **trusted runtime component** (`runtime/shell/`) that uses the
loader API directly, in console mode and in the desktop's shell window alike.

## Rationale
1. **It is the thing that grants.** A shell starts programs *with* a grant set
   and hands them their streams. A domain shell would need a `spawn` runtime
   API that carries grants, stdio and a search path across the isolation
   boundary, plus a way to show permission prompts; none of that exists and it
   would be the most security-sensitive call in the API (ADR-0006: the runtime
   decides what is granted). The trusted shell needs no such protocol.
2. **It stays small and auditable.** The shell's own code (parsing, built-ins,
   the line editor) cannot be attacked through a program's output: programs
   only ever see their own streams and memory. The trusted computing base grows
   by a few hundred lines that do no parsing of untrusted data beyond the
   command line the user typed.
3. **There is no program toolchain yet.** The SDK (C to `.kxe`) does not exist;
   a domain shell could only be written in the Wasm test DSL today.
4. **Nothing is lost for programs.** Programs remain untrusted domains with
   capability-by-linking; pipes and redirection are runtime streams attached as
   the domain's handles 0..2 before the start (`kld_domain_set_stdio`), so a
   program can only read and write what the user's command line gave it.

## Consequences
- The shell's built-ins (`cd`, `ls`, `cat`, ...) act on the host file system
  like those of any Unix shell; only *programs* are confined. This is
  documented in docs/spec/shell.md.
- When a `spawn` API with grants, stdio and a consent flow exists, the shell
  can be rebuilt as a domain on top of it without changing its command
  language; until then the trusted component is the honest choice.
- `kestrel.fs.read/write/close` need no capability (handles come only from
  `open`, which needs `fs`, or from the starter); `kestrel.fs.open` keeps the
  per-domain chroot check.
