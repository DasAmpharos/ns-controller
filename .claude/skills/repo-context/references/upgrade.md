# Upgrade context

Bring `context/` up to date after the skill itself was updated. The `repo-context update` command replaces the skill but never touches the documents, because changing them takes judgment.

1. If `context/` does not exist, switch to [setup.md](setup.md).
2. Read the version the documents were written for in `context/VERSION`. A missing file means before 1.0.0.
3. Read the skill's version from `installed.json` in this skill's folder. If that file is missing, ask the user to update the skill with the `repo-context` command first. If the skill is older than the documents, stop and say so.
4. In [upgrade-notes.md](upgrade-notes.md), read the sections for versions after the documents' version, up to the skill's version. Follow them from oldest to newest.
5. Do the **Required** steps. Describe the **Optional** ones and do only those the user wants. Move the user's text instead of rewriting it, and change nothing the notes do not ask for.
6. Run the check described in [audit.md](audit.md) and fix what your changes caused.
7. When every required step is done, write the skill's version to `context/VERSION`, as the only line. If a step is unfinished, leave the file as it was.
8. Tell the user what changed and what was left, so they can review the diff before committing.
