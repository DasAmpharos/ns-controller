# Context documents

## Where knowledge goes

Put each fact where the person who needs it will already be looking:

| Place | Holds | Loaded |
| --- | --- | --- |
| `AGENTS.md` | Commands, rules every task needs, and where knowledge goes | Every session |
| `CLAUDE.md`, `GEMINI.md` | A pointer to `AGENTS.md`, plus rules for that tool only | Every session, by that tool |
| `context/` | How things work across files, why, and where to start | When a task needs it |
| Docstrings and comments | What someone editing that code must know | With the code |
| README files | How to install, use, and operate the project | When needed |
| Decision log, such as `docs/decisions.md` | Dated decisions, measurements, and incidents, grouped by topic | Searched, not read whole |
| Open items, such as `docs/open-items.md`, or the issue tracker | Unfinished work and ideas | When needed |

- Keep the files loaded every session short. Move anything only some tasks need into a document that loads on demand.
- Create a decision log or open items file only when the repo has that kind of content. If it already keeps them somewhere, link to that place.
- A lasting choice goes in the overview or feature document in one or two lines. Its date, evidence, and history go in the decision log.

### Feature document or code comment

Ask when the reader needs the fact. If they need it to decide which file to open, it belongs in the feature document. If they need it while editing one file, it belongs in that file.

| Feature document | Docstring or comment |
| --- | --- |
| A flow that crosses several files | What one module or function does, its inputs, and its limits |
| Requirements that must survive a rewrite | Why a constant, workaround, or odd-looking line is what it is |
| Terms used across the feature | Units, formats, and exact formulas |
| Which file to start in | Rules for editing the data or code in that file |

- Do not replace docstrings with context documents. Comments sit beside the code, so they are more likely to stay right.
- When both cover a subject, keep the exact details in the code and a short summary in the document. If they repeat each other, trim the document.
- Do not copy constants into a document. Name the file that holds them. Measured reference values that a person compares across cases may go in a table.
- Fix or report a comment that is wrong. Do not rewrite correct comments only to shorten them.

For example, "a run is one macro, so no timed press depends on the network" belongs in the feature document. "500 ms, because a shorter gap was ignored by the menu" belongs beside the constant.

## Layout

```text
context/
├── overview.md            # Always
├── routes.md              # Once there is a second document
├── VERSION                # The skill version the documents follow; set by setup and upgrade
├── features/
│   └── <feature>.md
└── code-standards/
    └── <subject>.md
```

- Create folders and files only when there is something to put in them. Use kebab-case names.
- Aim for under 150 lines per document. Split a feature into `<feature>.md` and `<feature>-technical.md` only when one file gets too long to read for most tasks.
- If the repo already uses another layout, such as a separate `overview-technical.md` or paired feature files, keep it.

## Overview

Use the sections that apply:

- **Purpose:** what the project does, for whom, and the problem it solves.
- **Architecture:** the main parts, how they fit together, and the external systems they rely on.
- **Main features:** a short list of names or phrases.
- **Setup:** required tools, versions, and configuration that are easy to miss. Keep everyday commands in `AGENTS.md`.
- **Where to look:** app-wide entry points and configuration files.
- **Decisions:** lasting choices and the reasons for them, when confirmed.

## Feature

Use the sections that apply:

- **What it does:** the behavior, in plain language.
- **Requirements:** what must stay true for users. Do not turn implementation choices into requirements.
- **Access:** roles, permissions, flags, or limits.
- **How it works:** main components, data flow, and lifecycle facts that are hard to see in the code.
- **Where to look:** the main files, each with a short hint.
- **Not covered:** what a reader could confuse with this feature, with a link when there is one.

## Code standard

State which code the standard covers, then give rules that can be followed. Separate requirements from recommendations, and add a short example where it helps. Record what the user asked for, not patterns you inferred from existing code.

## Routes

`context/routes.md` lists every document except the overview, with a hint about when to read it. Group entries under headings and sort them by path:

```markdown
# Context routes

## Features

- `context/features/import.md`: Importing and matching transactions.

## Code standards

- `context/code-standards/errors.md`: Adding or changing error handling.
```

Keep it to pointers, with no facts about behavior.

## Writing

- Write file paths from the repo root, in backticks, with a short hint: `src/import/parser.js`: reads bank files.
- Make ordinary Markdown links relative to the file they are in.
- Describe how things are. Avoid "new", "recently", and "currently".
- Do not list every endpoint, field, or method.
