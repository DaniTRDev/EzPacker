---
name: git-flow
description: Standard Git workflow for EzPacker: local branch creation, commit conventions, and pull request creation. Use before starting feature/fix work, making commits, or opening a PR.
---

# EzPacker Git Flow

## 1. Local Branch Creation
Never commit directly to `main`. Always branch from the latest `main` (or active integration branch):

```bash
git fetch origin
git checkout -b <type>/<short-kebab-name> origin/main
```

Branch prefixes:
- `feat/<topic>` — new feature or compiler capability
- `fix/<topic>` — bug fix or test stabilization
- `perf/<topic>` — compile-time or runtime optimization
- `docs/<topic>` — documentation or skill updates
- `refactor/<topic>` — structural cleanup without behavior change

## 2. Commits
Use Conventional Commits with a concise subject (`<= 72` chars) and a bulleted body explaining **what changed**, **why**, **any bugs found/fixed**, and **verification results**:

```text
<type>(<scope>): <concise summary>

- <key change 1>
- <key change 2>
- Bug found/fixed: <root cause + regression test name> (if applicable)
- Verified: ctest 169/169 PASS, CheckTargetAbstractionLint 0 violations
```

Rules:
- Stage only intentional files (`git add <paths>`); never commit build artifacts (`build/`, in-source `CMakeFiles/`, temporary `.obj`/`.exe` files).
- Run `graphify update .` after code changes before finalizing.
- Keep unrelated changes in separate commits.

## 3. Pushing & Pull Requests
1. Re-verify tests before pushing:
   ```bash
   ctest --test-dir build --output-on-failure --timeout 180 -j 8
   cmake -P CMake/CheckTargetAbstractionLint.cmake
   ```
2. Push your branch:
   ```bash
   git push -u origin <branch-name>
   ```
3. Open a PR targeting `master` (full CI runs on pushes to `master` or manual `workflow_dispatch`) with:
   - **Summary**: what changed and why.
   - **Bugs Found & Regression Tests**: list every bug encountered and the regression test added.
   - **Documentation Updated**: list updated subproject/root `README.md` files, internal comments, and `.agents/skills/project-overview/SKILL.md` (when applicable).
   - **Verification**: exact `ctest` pass count and benchmark delta (if perf-relevant).
