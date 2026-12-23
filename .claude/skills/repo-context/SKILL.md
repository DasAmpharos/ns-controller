---
name: repo-context
description: Create, update, audit, or upgrade the project documentation in this repo's context/ folder. Use when setting up context/, when a change makes one of its documents wrong or incomplete, when the user asks to add something to context, when checking the documents for stale or missing information, or after the skill was updated to a new version. Not needed just to read them.
---

# Repo context

Maintain `context/`, a small set of documents that help an agent understand this repo without searching all of it.

## Choose the task

Read only the reference for the task at hand:

- **Set up:** `context/` does not exist, or the user asks for setup. Follow [setup.md](references/setup.md).
- **Update:** something changed, or the user wants knowledge added. Follow [update.md](references/update.md).
- **Audit:** the user wants the documents checked. Follow [audit.md](references/audit.md).
- **Upgrade:** the skill was updated to a new version and the documents have to catch up. Follow [upgrade.md](references/upgrade.md).

Before writing any document, also read [documents.md](references/documents.md). It defines the layout and what belongs in each file.

## Rules for every task

- Record what is hard to learn from the code: purpose, boundaries, reasons, workflows, and where to start looking. Leave out what one quick file read would show.
- Write only what the code, existing docs, or the user confirms. Ask about gaps that matter. Never invent purpose, requirements, or reasons.
- Keep each fact in one place and link to it from others. [documents.md](references/documents.md) says which facts belong in `context/`, `AGENTS.md`, code comments, READMEs, or a decision log.
- Keep docstrings and comments. `context/` adds what they cannot show; it does not replace them.
- Keep wording the user wrote unless confirmed evidence shows it is wrong.
- Never put secrets, tokens, or personal data in `context/`.
- Do not edit the installed skill folders. An update replaces them, so skill changes belong in the repo-context source.
- Work from the root of the repo being changed, including when it is a linked worktree.
