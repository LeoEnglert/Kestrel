# Development process

Kestrel is run as a Scrum project.

- **Product owner**: the project owner. Sets priorities and accepts stories.
- **Team**: Claude (lead engineer and scrum master) plus specialised Claude
  sub-agents for parallel streams of work.
- **Sprints**: two weeks. Each sprint has one goal and ends with something that
  *runs* (demo), never just paper.
- **Board**: `board/board.json` is the single source of truth.
  `python3 tools/board/render.py` renders `board/index.html`, which is published
  as the shared board view.
- **Item ids**: `KST-<n>`. Types: story, task, spike, bug. Points: 1, 2, 3, 5, 8, 13.
- **Workflow**: Backlog → To do (in sprint) → In progress → Review → Done.

## Definition of Done
1. Code builds with `-Wall -Wextra -Werror` and no new warnings.
2. Unit tests written and passing (`make test`), also under ASan/UBSan (`make test-asan`).
3. Public interfaces documented in their header.
4. Acceptance criteria of the story demonstrated.
5. Reviewed (a second agent or the lead reads the diff).
6. Committed to `main` with a message referencing the item id.
7. Board updated.

## Coding conventions
- C17 + GNU extensions, 4-space indent, `snake_case`, module prefixes
  (`k_` core, `sched_`, `gfx_`, `wm_`, `ui_`, `kv_` verifier, `iso_` isolator).
- One module per directory with `module.h` public header; internal headers end in `_impl.h`.
- No global mutable state without a comment explaining ownership.
- Every `malloc` failure handled (`k_xmalloc` panics with a message).

## Published board
The rendered board is published as a private claude.ai artifact
(slug `44d67a4e-09ba-4569-a703-7b9e34ddbb51`); republish `board/index.html`
to it after every board change.

## Increment reviews by the product owner
Every new working increment (at least once per sprint, more often when
something visible lands) is handed to the product owner for review:

1. All tests green; the lead has done code review.
2. A review note `docs/reviews/YYYY-MM-DD-<topic>.md` lists what changed, how
   to try it (`make run`, exact steps, shortcuts to press), screenshots, known
   gaps and the acceptance checklist of each story.
3. Stories stay in **Review** on the board until the product owner accepts
   them; only then they move to **Done**. Feedback becomes new board items.
