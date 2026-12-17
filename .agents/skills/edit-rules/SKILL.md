---
name: edit-rules
description: Strict code-editing, bug-reporting, regression-testing, and documentation-sync rules for EzPacker. Use whenever modifying source code, fixing bugs, or reviewing changes.
---

# EzPacker Edit Rules

## 1. Only Edit Code When Really Needed
- Do not make speculative, cosmetic, or unrelated code changes outside the requested task.
- Prefer the smallest, cleanest fix at the root cause rather than workarounds or broad rewrites.
- Respect architectural boundaries: `EzMir` must never include or depend on `EzTriple` or `EzTargets` (verify with `cmake -P CMake/CheckTargetAbstractionLint.cmake`).

## 2. Bug Reporting & Mandatory Regression Tests
- **Bug found (unfixed or out of scope):** Explicitly report it in the commit message (and PR description) with reproduction details so it is never silently buried. Open an issue in GitHub.
- **Bug fixed:** You **must** implement a targeted regression test (in the corresponding `tests/<SubProject>TestSuite/` or `tests/EzCompilerEndToEndTests/`) that fails without the fix and passes with it.
- Document the bug and its regression test in the commit message and in the relevant subproject's `README.md` / `tests/README.md` if it adds a new test target or behavior.

## 3. Mandatory Documentation Sync
Whenever you change code behavior, public APIs, CLI flags, passes, targets, or tests:
- **Internal documentation:** Update header docstrings, inline comments explaining non-obvious invariants, and DSL comments.
- **External documentation:** Update the affected subproject's `README.md`, `docs/index.md` (and `docs/assets/*.svg` if pipeline stages, DSL generators, or architecture layers changed), and root `README.md` / `tests/README.md` if architecture, CLI, version, benchmarks, or test counts changed.
- **Project resume skill (auto-update):** Update `.agents/skills/project-overview/SKILL.md` whenever you change architecture, subprojects, target backends, CLI flags, version, invariants, CI triggers, or CTest/benchmark counts so future agents always have an accurate at-a-glance summary.
- **Knowledge graph:** Run `graphify update .` after modifying code files so `graphify-out/` stays current.

## 4. Pre-Commit Checklist
1. Code change is minimal and strictly necessary.
2. Any fixed bug has a passing regression test; any remaining bug is noted in the commit.
3. Internal comments, subproject/root `README.md` docs, and `.agents/skills/project-overview/SKILL.md` (if scope changed) are up to date.
4. Full build + `ctest --test-dir build --output-on-failure --timeout 180 -j 8` passes 100%.
5. `cmake -P CMake/CheckTargetAbstractionLint.cmake` reports 0 violations.
