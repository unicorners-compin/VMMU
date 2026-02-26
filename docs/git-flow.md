# Git Flow Rules

## Branch Model
- `main`: production-ready, release tags only.
- `develop`: integration branch for next release.
- `feature/*`: scoped implementation work from `develop`.
- `release/*`: release hardening from `develop`.
- `hotfix/*`: emergency fixes from `main`.

## Naming Convention
- `feature/<issue-id>-<short-topic>`
- `release/<version>`
- `hotfix/<version>-<topic>`

## Commit Convention
- Conventional commits required.
- Format: `<type>(<scope>): <summary>`
- Types: `feat`, `fix`, `perf`, `refactor`, `test`, `docs`, `chore`.

## PR Policy
- Feature PR target: `develop`.
- Release PR target: `main` and back-merge to `develop`.
- Hotfix PR target: `main` and cherry-pick/back-merge to `develop`.
- Minimum 1 reviewer.
- CI must pass before merge.

## Merge Strategy
- Use squash merge for `feature/*`.
- Use merge commit for `release/*` and `hotfix/*` to preserve history.

## Branch Protection
- Protect `main` and `develop`.
- Require status checks, signed commits (if enabled), and PR review.
- Disallow direct push.

## Release Process
1. Cut `release/<version>` from `develop`.
2. Run regression/perf/security checks.
3. Bump version and changelog.
4. Merge to `main`, tag `v<version>`.
5. Back-merge release branch into `develop`.

## Hotfix Process
1. Cut `hotfix/<version>-<topic>` from `main`.
2. Implement and validate fix.
3. Merge to `main`, tag patch release.
4. Back-merge/cherry-pick into `develop`.
