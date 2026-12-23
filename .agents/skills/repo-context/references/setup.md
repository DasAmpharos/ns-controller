# Set up context

1. If `context/` already exists, do not reset it. Switch to [update.md](update.md).
2. Read the light sources first: `AGENTS.md`, `CLAUDE.md`, `GEMINI.md`, the README, build files, and obvious entry points. Do not read the whole codebase.
3. Create `context/overview.md` as described in [documents.md](documents.md). Ask the user for its purpose if no source states it.
4. Add the build, test, and run commands to `AGENTS.md`, outside the `repo-context` markers, if they are missing. Include only commands you found in the repo or ran successfully. They belong there because most tasks need them.
5. If `AGENTS.md`, `CLAUDE.md`, or `GEMINI.md` holds long material that only some tasks need, such as a decision log, open items, or details of one feature, suggest moving it as described in "Where knowledge goes" in [documents.md](documents.md). Do it only if the user agrees. Move dated entries word for word, then compare the old file with the new ones so nothing is lost.
6. Stop there for a small project. Suggest feature documents only for areas that are large, confusing, or shaped by facts outside the code, and create the ones the user wants.
7. Run the check described in [audit.md](audit.md) and fix what it reports.
8. Copy the version from `installed.json` in this skill's folder to `context/VERSION`, as the only line. It tells a later upgrade what the documents were written for. Skip this if `installed.json` is missing.
9. Tell the user what you created and which questions remain open.
