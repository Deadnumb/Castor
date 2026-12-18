# Contributing to Castor

Thank you for contributing. Castor follows a lightweight, mechanical-first workflow designed for both human contributors and AI-assisted development.

## Issues

- Use the provided **Bug Report** or **Feature Request** forms and describe behavior objectively (context, observable behavior, and scope).
- Open an issue labeled `rfc` to align on design before starting large architectural changes.
- Both English and Chinese are welcome in issues and discussions.

## Pull Requests

1. Branch from `main` using a descriptive name (`feat/...`, `fix/...`, `refactor/...`). Keep each pull request focused on a single issue.
2. Title pull requests with [Conventional Commits](https://www.conventionalcommits.org/), for example:
   - `feat(terminal): add in-buffer search`
   - `fix(git): handle filenames with spaces`
   - `refactor(markdown): split table helper`
3. Link the target issue in the description (`Closes #<number>`).
4. All pull requests are **squash-merged** using the pull request title and description as the commit message on `main`, and source branches are deleted automatically. Messy intermediate commits on your branch do not pollute `main`.

## AI-Assisted Development

AI coding agents are welcome. You can iterate freely on an isolated branch or `git worktree` and still land a clean submission by following three rules:

1. **Read `AGENTS.md` and `schema/glossary.json` first**: They define Castor's stack boundaries, UI token discipline, and canonical domain terms.
2. **Let mechanical checks catch drift**: Run the local checks below before opening a pull request; CI runs the same guardrails and validates pull request titles automatically.
3. **Review the full diff yourself**: Keep edits scoped to the issue, exclude scratch or temporary files, and verify runtime behavior locally before requesting review.

## Local Checks

```bash
xmake build
xmake lint
python -m unittest discover -s tests -p "test_*.py"
```

## Releases

Releases follow Semantic Versioning (`vMAJOR.MINOR.PATCH`). Release notes are generated automatically from squash-merged pull request titles via GitHub Releases.
