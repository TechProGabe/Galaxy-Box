# Running the swarm

One Claude Code session is the **lead**. It hands cards to subagents, merges their work into `dev`, and keeps the plan current. Run only one
lead at a time: two would pick the same cards.

## Branches

| branch | who writes | what it is |
|---|---|---|
| `main` | Gabe, or the lead when Gabe says so | the plan now, tested milestones later. Releases are tagged here |
| `dev` | the lead only | all finished cards. Should always build |
| `task/<ID>` | one subagent, in its own worktree | one card. Local; deleted after merging |

No pull requests. CI runs in batches: see step 5. When a milestone passes its gate, the lead asks Gabe, then fast-forwards `main` to `dev`.

## The lead's loop

1. **Start.** Check out `dev`; if it doesn't exist, create it from `main` and push it. In a cloud session, Gabe has to allow pushing to `dev` when starting it.
2. **Pick.** Cards that are unticked, have every **need** ticked on `dev`, and share no **owns** path with a card in progress. Critical path first, then the
   card that unblocks the most.
3. **Hand out.** One subagent per card, in an isolated worktree, in the background. Start with 4 at once; add more only if builds aren't fighting over the CPU.
4. **Check.** When one reports back, read its diff against the card's **done when** and the hard rules. Run the checks yourself. A subagent's word that it works isn't proof.
5. **Merge.** One card at a time: merge into `dev`, build, test, tick the card in `docs/tasks.md`, push. Don't hammer
   GitHub Actions: put `[skip ci]` in the last commit of an ordinary push, run the same checks locally instead, and let CI run about once per four or five
   merged cards, or at the end of a session. CI compares with its last green run, so nothing skipped is missed. Send problems back to the same subagent, which still has
   its context. If `dev` breaks, revert that merge and carry on.
6. **Repeat.** Hand out the next card as soon as one lands; don't wait for a whole wave. Push after every merge, because cloud machines are temporary.

The lead writes no card code itself while subagents are running. It alone edits `docs/tasks.md`, `docs/PLAN.md` and `docs/decisions.md`, so those never conflict.

Before M09 lands, no card may add a memory pool without telling the lead its size.

**Stop and ask Gabe** for: OWNER steps, a failed milestone gate, a card that turns out impossible, anything that changes a decision, moving `main`.
While waiting, keep going on cards that don't depend on the answer.

## What each subagent is told

A subagent starts with no memory of the lead's conversation, so the prompt has to carry everything:

```text
You are building card <ID> of Galaxy-Box: <card text>.
Owns: <paths>. Needs, already on dev: <IDs>. Done when: <text>.

First: git fetch origin && git checkout -B task/<ID> origin/dev
Read AGENTS.md and the docs it lists for your card, then <any file worth naming>.
Change only the paths you own. Don't edit docs/tasks.md, docs/PLAN.md or docs/decisions.md.
Commit on task/<ID>. Don't push, don't merge, don't open a pull request, don't start other agents.

Report back: branch and commit, what you built, each check you ran with its result,
what you could not check, new memory use in bytes, and any change you need outside your paths.
```

The checkout line matters: a new worktree may start from `main` instead of `dev`.

## Sharing one computer

- The toolchain is about 1 GB. `tools/setup.py` keeps it, and a clean Petari clone, in one shared cache folder outside the worktrees (`GXB_CACHE`), so each
  worktree doesn't download its own (F01, D01).
- Build output stays inside each worktree.
- Two cards needing the same shared header: the one that owns it goes first.
- Gate reports and OWNER steps come from Gabe, never from a subagent.
