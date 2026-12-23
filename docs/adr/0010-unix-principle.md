# ADR-0010: Unix design principle as a foundation

- Status: accepted
- Date: 2026-12-15

## Decision
Kestrel follows the Unix principles under the GUI: the runtime provides a
small set of core services (tasks, files, network, windows, time) behind one
API; programs do one thing well; programs are composed through a uniform
inter-process model (streams/pipes, a text-based manifest format, one shell).
The shell and console work without the GUI; the GUI is a component built on
the same API as every other program (ADR-0001).

## Consequences
- Core and shell are built before more UI.
- Every GUI feature must also be reachable from the shell/scripts where that makes sense.
- The runtime API stays small and orthogonal; features go into programs.
