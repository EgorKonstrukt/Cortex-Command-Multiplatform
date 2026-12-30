# Plan Board

The plan board tracks work items ("plan cards") through a small lifecycle. All state changes go
through the board tool; this file documents the conventions it enforces.

Board root: `plan/` relative to the repository root (unless `PROJECT-PROFILE.md` or this file
declares an absolute root).

## Columns

| Column | Directory | Meaning |
|---|---|---|
| draft | `draft/` | Plan written and approved; not started. |
| in-progress | `in-progress/` | Implementation underway. |
| qa | `qa/` | Implementation reported complete; awaiting verification/review. |
| complete | `complete/` | Verification accepted by the user. |

A card changes column only by being moved with the board tool. Never move, copy, or rename plan
files by hand.

## Card format

Filename: `<id>-<slug>.md` or `<id>.md` (example: `1-lobby-sync.md`). `<id>` is unique across the
board and is the leading segment of the filename stem. There is exactly one canonical file per
plan.

Frontmatter is a flat YAML block written and refreshed by the board tool. Never hand-edit it.

| Key | Required | Meaning |
|---|---|---|
| `id` | yes | Unique plan id; matches the leading segment of the filename stem. |
| `title` | yes | Short human-readable title. |
| `status` | yes | One of `draft`, `in-progress`, `qa`, `complete`; must match the containing column. Refreshed by the tool on every move. |
| `created` | yes | Creation date, `YYYY-MM-DD`. |
| `updated` | yes | Date of the last board change, `YYYY-MM-DD`; refreshed by the tool on every move. |
| `owner` | yes | Agent or person owning the plan (e.g. `planner`). |
| `executor` | yes | Agent implementing the plan (e.g. `builder`). |
| `tags` | no | Board tags (flat scalar values only). |
| `memory` | no | Session id of the session holding an `in-progress` card (set/released with `claim`). |
| `outcome` | no | One-line lesson recorded when moving `qa` -> `complete`. |

`comprehension` is a verdict argument recorded on the `qa` -> `complete` move, not a frontmatter
key. Allowed verdicts: `none`, `pass`, `skipped`, `needs_review`, `fail`, `disabled`, `n/a`. If no
verdict was announced the move is refused with `comprehension-unrecorded`; never invent one.

Example card:

```markdown
---
id: "1"
title: "Lobby and network sync"
status: in-progress
created: 2026-12-30
updated: 2026-12-30
owner: planner
executor: builder
tags: netcode, lobby
memory: ses_abc123
---
```

## Lifecycle

    draft -> in-progress -> qa -> complete

1. **Create** (`new`): the plan is approved; the card is created from the nine-section body in
   `draft` with `--title`, `--owner`, `--executor`, `--body`.
2. **Start** (`move`, plus `claim`): `draft` -> `in-progress`; set `memory` to the session id when
   the plan is held across sessions.
3. **Implementation done** (`move`): after the implementer and any routed reviewer report,
   `in-progress` -> `qa`; release the `memory` claim.
4. **Accepted** (`move`): only after the user explicitly accepts the verification,
   `qa` -> `complete` with `comprehension` (and optional one-line `outcome`). Never complete a card
   on your own initiative.

Rules:

- `check` is read-only; use it for status and resume questions.
- If `check` reports blocking errors, the board is blocked: do not move anything until the user
  decides.
- The tool validates every move and refuses bad input with a code (status/folder mismatch,
  duplicate or ambiguous ids, missing body sections, `already-in-column`, `target-exists`,
  `comprehension-unrecorded`, ...). Report the code verbatim; never work around the tool.
- `claim` sets or releases `memory` on an `in-progress` card. A `memory-claimed` refusal is
  reported verbatim and never retried with a different holder.
- Legacy files without frontmatter are normalised with `adopt` only; never hand-write frontmatter
  or work around a failing tool by writing files directly.
- `new`, `adopt`, `claim`, and body edits each need their own per-dispatch approved Mutation
  Summary; `check` and moves of already-conforming cards are covered by the standing approval
  `## Approved Mutation Summary — plan-board-standing-v1`.

## Plan body: nine sections

Every card body must contain these nine sections, in this order (`new` refuses a body missing
any):

1. `## Goal`
2. `## Success Criteria`
3. `## Scope`
4. `## Safety`
5. `## Inputs Available`
6. `## Outputs Required`
7. `## Test Plan`
8. `## Verification`
9. `## Notes/Edge Cases`

## Single-writer ownership

Only the **plan-writer** agent creates, moves, claims, or normalises plan cards, and only through
the `plan_board` tool (native `plan_board`, else `python3 scripts/plan-board.py <command> ... --root
"<board root>" --json`). Every other agent (planner, builder, reviewer, ...) hands content to the
orchestrator; nobody else writes under `plan/`, moves cards between columns, or edits frontmatter.
This `plan/README.md` changes only with explicit user approval.

## Commands

| Command | Effect |
|---|---|
| `check` | Read-only audit: `ok`, `errors`, `warnings`, per-column listing. |
| `new` | Create a card: `--id`, `--title`, `--owner`, `--executor`, `--body`, `--column draft`. |
| `move` | Move a card: `--id`, `--to <column>`; `qa` -> `complete` needs `--comprehension`. |
| `claim` | Set `--memory <session-id>` on an `in-progress` card; `--release` clears it. |
| `adopt` | Normalise a legacy card: `--file`, `--owner`, `--executor` (no rename). |
