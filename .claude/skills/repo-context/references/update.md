# Update context

1. If `context/` does not exist, offer to set it up instead.
2. Find the scope from the user's request, the diff, recent commits, or the linked issue.
3. Read `context/routes.md`, if it exists, and then only the documents the change affects.
4. Compare each one with the code. Change only statements that are wrong, incomplete, or missing.
5. Put each fact where [documents.md](documents.md) says it belongs. A detail about one file goes in its docstring or a comment, not in `context/`.
6. Update `context/routes.md` when a document is added, renamed, moved, or removed. Fix links that pointed to it.
7. Run the check described in [audit.md](audit.md) and fix what your change caused.

## When an update is needed

| Document | Update when |
| --- | --- |
| Overview | The project's purpose, scope, main features, architecture, setup needs, external systems, or major code locations change. |
| Feature | Its behavior, requirements, access rules, data flow, dependencies, or main files change, or it is created, renamed, split, or removed. |
| Code standard | The user explicitly asks. Never add or change a standard because of a code change, an audit, or a general request to update context. |

## When it is not

Leave documents alone when their descriptions and pointers are still right. Choosing a different field, fixing a bug, or refactoring inside one file rarely needs an update. Do not add a section to record a single code change. Git already does that.
