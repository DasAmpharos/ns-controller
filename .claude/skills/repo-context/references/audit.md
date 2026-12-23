# Audit context

## Run the check

Run the script in this skill's `scripts/` folder from the repo root:

```sh
python3 <this-skill>/scripts/check.py .
```

It reports broken links, documents nothing links to, and file paths that no longer exist. An error needs a fix. A warning needs a look, because the path may be an example or belong to another repo. If Python 3.10 or later is unavailable, check these by hand.

## Review the content

Stay within the area the user asked about. For a full audit, cover every document.

1. Look at commits since each document last changed: `git log -1 --format=%cs -- <document>`, then the log for the code it describes.
2. Compare the claims about behavior, access rules, architecture, and setup with the code.
3. Look for facts repeated across documents and for detail the code already makes obvious. Suggest cutting both.
4. Look for facts in the wrong place, using "Where knowledge goes" in [documents.md](documents.md): files loaded every session that hold detail only some tasks need, documents that repeat docstrings, and comments that contradict the code.
5. Look for areas that need a document. A missing one is a problem only when there is knowledge the code does not show.

## Report

For each finding, give the document, the evidence, and the suggested fix. List open questions separately. Fix findings only if the user asked for fixes, and follow [update.md](update.md) when you do.
