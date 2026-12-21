# AGENTS.md

## Project Overview

This repository is a custom Wine fork focused on improving
compatibility, stability, and performance for VEGAS Pro.

Preserve upstream Wine compatibility whenever possible.
Prefer generic Wine improvements over application-specific hacks.

## Branch Policy

- `master` is reserved for upstream Wine synchronization.
- `wine-vegas` is the stable release branch.
- `development` is the primary development branch.

Before making any changes, check the current Git branch
and working tree status.

Perform all development work on `development`.

Never commit directly to `master` or `wine-vegas`.

If the current branch is not `development`, stop and
inform the user before making changes.

Do not merge, rebase, delete branches, or rewrite Git
history unless explicitly requested.

## Automatic Commit Policy

Automatically create local Git commits after completing
each independent logical change.

Do not ask for confirmation before creating local commits.

Each commit must represent one coherent change.

Split unrelated changes into separate commits.

Avoid creating commits for intermediate, incomplete,
or broken implementations.

Before committing:

1. Inspect the working tree and existing staged changes.
2. Review the complete diff of your changes.
3. Run relevant builds and tests when available.
4. Run `git diff --check`.
5. Stage only changes introduced by the current task.
6. Review the staged diff and run `git diff --cached --check`.
7. Create a descriptive Git commit.

Never include unrelated user modifications.

Never use `git add .` or `git add -A` indiscriminately.

If unrelated changes are already staged, preserve them
and ensure they are excluded from your commit.
If safe separation is impossible, stop and report the issue.

Do not commit changes that fail relevant validation.
If validation is unavailable, explain the limitation.

Do not create empty commits.

## Commit Message Convention

Use Conventional Commits.

Format:

<type>(<scope>): <description>

Allowed types:

- fix
- feat
- perf
- refactor
- test
- build
- ci
- docs
- chore
- revert

Use the affected Wine module or subsystem as the scope.

Examples:

- fix(mfplat): prevent null pointer dereference
- fix(wined3d): correct texture format conversion
- perf(ntdll): reduce synchronization overhead
- test(quartz): add regression coverage for filter creation
- build(wine): update build configuration

Commit message requirements:

- Write all commit messages in English.
- Use the imperative mood.
- Start the description with a lowercase letter.
- Keep the subject line within 72 characters.
- Do not end the subject line with a period.
- Describe the actual technical change.
- Avoid vague descriptions such as "fix bug" or "update code".
- Do not include AI-generated signatures or attribution.

For non-trivial changes, include a commit body explaining:

- The observed problem.
- The root cause, when confirmed.
- The implemented solution.
- Relevant compatibility considerations.

Separate the subject and body with a blank line.
Wrap body lines at approximately 72 characters.

## Wine Development Guidelines

Follow existing Wine coding conventions.

Minimize divergence from upstream Wine.

Keep patches independent and easy to rebase.

Avoid unnecessary formatting changes.

Avoid hardcoded application-specific workarounds
unless explicitly approved.

Prefer implementing correct Windows API behavior.

Add regression tests whenever practical.

Do not modify unrelated Wine components.

## Git Safety

Never automatically execute:

- git push
- git push --force
- git reset --hard
- git clean -fd
- git commit --amend

These operations require an explicit user request.

Never discard existing user changes.

Do not modify global Git configuration.

## Completion Report

After completing a task, report:

- Current branch.
- Summary of implemented changes.
- Created commit hashes and messages.
- Build and test results.
- Remaining uncommitted changes.
- Known limitations or unresolved issues.

Communicate with the user in Russian.
Write code comments and Git commit messages in English.
