# Agent instructions

<!-- repo-context:start -->
## Repo context

- Before work that needs project knowledge, read `context/overview.md`. Then use `context/routes.md`, if it exists, to pick only the documents the task needs. Skip this for small, self-contained edits.
- Before changing or reviewing code covered by a document in `context/code-standards/`, read that document.
- Treat these documents as a guide and confirm details in the code. If the two disagree, tell the user. Do not change code just to match a document.
- After a change to behavior, requirements, setup, dependencies, or where major code lives, use the `repo-context` skill to update the affected document. Most code changes need no update.
- When reviewing a change, mention any context document it leaves out of date.
<!-- repo-context:end -->

## Commands

Run from the repo root; `make` lists every target.

- `make lint`: ruff check and format check for `nsctl`.
- `make fmt`: format and autofix `nsctl`.
- `make test`: firmware unit tests on the host (needs CMake and a C compiler).
- `make build`: Pico 2 W firmware; use `BOARD=pico_w`, `pico` or `pico2` for other boards.
- `make check`: lint, host tests, firmware build and an `nsctl` smoke test.
- `make flash`: build, then copy the firmware to a Pico in BOOTSEL mode on this machine.
- `make status`, `make monitor`: run `nsctl` on the brain over SSH; they refuse while a hunt is using the port.
