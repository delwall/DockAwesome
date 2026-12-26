You are implementing "an analog clock as a pin in the dock" in DockAwesome
(/Users/reinedelwall/GitRepos/DockAwesome). This is PR 1 of 1 (the FINAL PR) of the plan
tasks/plan-dock-clock.md. Quality bar: the plan's numbered decisions are implemented exactly, the
dial's expected values are written into the tests before the code, and nothing is claimed that was
not built, tested on the host and run on the Vampire; hover and zoom are measured against 1.0, not
assumed. You work autonomously through to one push and an open PR. Merging is NOT authorized:
never merge.

READ FIRST, IN THIS ORDER (binding)
1. /Users/reinedelwall/.claude/CLAUDE.md and /Users/reinedelwall/AGENTS.md - workflow, CI cost
   discipline (push once), verification before done, keep existing UI, performance work rules,
   reply to the owner in Swedish.
2. tasks/plan-dock-clock.md - the implementation lock. Its top (the owner's request, Q1-Q6), §2
   facts F1-F23 (do not re-derive), §3 decisions D1-D16 (frozen), §4 obligations, §5 review, §6
   delivery, §7 constraints, §8 assumptions, §9 handover.
3. tasks/lessons.md and every file in
   /Users/reinedelwall/.claude/projects/-Users-reinedelwall-GitRepos-DockAwesome/memory/ - binding
   for all work on the Amiga (transfers, installing, stopping the dock, cleanup, agent gestures).
4. docs/architecture.md, docs/verification.md, DESIGN.md, PRODUCT.md - module roles and UI rules.
5. Source whose patterns you join:
   - src/amiga_app.h: Item and the PIN_ kinds, App (prefs followed by pip_dump; the notes on
     keeping App's size), the cross-module declarations (the new amiga_clock.c block goes there).
   - src/amiga_main.c: append_item, erase_item, remove_pin, pin_label_text, stack_button_build and
     stack_morph (the precedent for pixels the dock draws itself), draw, update_drag_preview,
     apply_gesture's launch branch, draft_fits, ui_fit, current_ui_prefs, apply_preferences,
     save_config, the event loop (live_due, the DOCK_UI_SAVE branch, save and recreate), the
     startup pin loop, profile_report.
   - src/amiga_status.c: program_poll_schedule and program_poll_result (how a stack goes to the
     worker without a kind).
   - src/dock_core.c + include/dock_core.h: level_size, cache_build's artwork extent,
     dock_cache_restamp, dock_cache_free, dock_image_runs.
   - src/dock_prefs.c + include/dock_prefs.h: the key table, read_object, dock_prefs_read,
     dock_prefs_write, write_map.
   - src/amiga_ui.c + include/amiga_ui.h: DockUIPrefs, the GID_ enum, SettingsView,
     dock_ui_open_settings, dock_ui_set_busy, update_limits, settings_key, dialog_poll.
   - tests/test_prefs.c, tests/test_sort.c (test style), Makefile (HOST_TESTS and their lines).

GIT START
- cd /Users/reinedelwall/GitRepos/DockAwesome; git fetch.
- Confirm local main has no commits that origin/main lacks (it is 27 behind, none ahead);
  fast-forward main to origin/main; create the branch dock-clock from it. Never work on main.
- First commits on dock-clock: git cherry-pick b242f5f (the owner's unpushed tasks/todo.md note
  from after-1.0b6), then tasks/plan-dock-clock.md and tasks/kickoff-dock-clock-pr1.md, which are
  untracked in the working tree: commit them as they are.
- Commit after every review round and hardware batch. Never push between them: one push at the
  end (see DELIVERY).

CONTRACT - frozen
Plan §3, D1-D16, serving Q1-Q6 at the plan's top. Do not re-decide anything numbered. A deviation
is allowed only for a contradiction with the repository proven by concrete evidence; take the
smallest safe correction and record evidence and rationale in the handover and the PR text.

SCOPE
1. D2-D4 the portable dial: include/dock_clock.h, src/dock_clock.c (32-bit integer math only),
   and the two core helpers dock_level_size and dock_art_extent.
2. D1, D5-D7 the clock pin: PIN_CLOCK, src/amiga_clock.c with its file-static state, the hooks in
   draw, update_drag_preview, the event loop, apply_gesture, apply_preferences' resize loop,
   draft_fits, current_ui_prefs, save_config, startup, profile_report, and amiga_status.c.
3. D8-D9 preferences: "clock" and "clock_seconds", the reserved paths entry in memory only,
   DockPrefs.clock_seconds, pip_dump shortened with the _Static_assert.
4. D10-D12 Settings: the Clock and Second hand checkboxes, their keys, Save's add/remove in the
   event loop, Remove by dragging out.
5. D13-D14 Makefile and host tests: tests/test_clock.c (T1-T7 and the contact sheet), test_clock
   in tests/test_prefs.c. Expected values first (plan §4.2).
6. Plan §4.3: the scratch test, outside the repository, that 1.0's reader keeps every pin.
7. D15 documents: docs/architecture.md, DESIGN.md, README.md, docs/verification.md, a draft
   "## 1.1 (draft)" section in RELEASE_NOTES.md (verified claims only), a tasks/todo.md section
   with a checkable plan and the results, tasks/lessons.md for any correction.
8. Hardware checks (plan §4.5) and the matched sweep (plan §4.6) on the Vampire, on the system
   that is booted.
9. tasks/handover-dock-clock-pr1.md (plan §9).

EXPLICITLY OUT OF SCOPE
main; merging; a release, tag or package; the zoom curves and layout; dock_compose.c and
dock_renderer.c; cache_build's existing lines and the render goldens; the PiP and surface
backends; the input handler; new fields in Item, App or ProfileStats; the Folder Stack code; any
click or press animation; everything in plan D16 (numerals, digital readout, date, alarms, a menu
or click action on the clock, time zones, a sweeping second hand); per-OS branches; restyling or
removing any existing UI.

HARD CONSTRAINTS
- "Keep Existing UI: Never remove an existing visual/UX element (styling, rails, presets) without
  asking. When a design sketch exists, match it and show a screenshot before expanding." This PR
  only adds: one Settings row and one kind of pin.
- Design skill: this PR adds user-facing UI, so before the review loop invoke the Skill tool with
  skill "impeccable", first with the command "critique" and then with "polish", on (a) the
  contact sheet from DOCK_CLOCK_SHEET and a --pip-dump of the real dock with the clock, and (b) a
  screenshot of the Settings dialog with the new row. Its craft bar applies WITHIN the project's
  own rules (DESIGN.md, native GadTools controls, exact centring by bounding box and never an
  optical offset, press feedback by dimming only, the Keep Existing UI rule above): where they
  conflict, the project's rules win; reuse what exists rather than build something new. It may
  tune only the numbers in the table of plan D4 and the checkbox row's spacing. Run it without
  asking the owner anything: answer its questions from the plan.
- Keep App's and Item's size and field offsets (tasks/lessons.md, "A field added to a struct
  inside App moved hover by 12%"): the clock's state is file-static in src/amiga_clock.c, and
  plan D9's _Static_assert must hold.
- The alpha invariant (plan D2, R1): redrawing a level never changes which pixels have alpha 0
  and never writes a transient 0 inside the disc; the input.device handler reads those pixels.
- CI cost discipline: push ONCE, only when everything is verified locally. This repo has no CI
  workflows; make host-test, make host-sanitize and make amiga are the whole checklist. The
  Amiga build does not fail on warnings: read its output, it must show none.
- Amiga hygiene: no rollback copies or variants on the Amiga, RAM: cleaned after each batch,
  every test that stops the dock ends with the dock running again, one install step per call,
  one dock at a time. Test docks use --config RAM:DockAwesome-clock.json, never the user's
  ENVARC:DockAwesome.json. The baseline build is made in a worktree outside the repo's build/.
- One heavy job at a time: never run two of {a review agent, Codex, a build, a hardware test
  run} at once. Check that the previous one has ended before starting the next.
- Model names are bare aliases (opus, fable, sonnet, haiku), never versions. A model alias is a
  "model" value, never a "subagent_type". Give bounded mechanical sub-tasks (extracting numbers
  from a profile log, mirroring a doc line) to haiku; keep judgment on your own tier.
- Release notes and PR text state only what has a verification entry in tasks/todo.md.

AUTONOMY
Never ask the owner a design or scope question; decide, and record assumptions and verified
deviations in the handover and PR text. The only interaction allowed is the one the plan names:
at the end, one request to look at the dial on the monitor (screenshots do not show PiP), with
one thing to look at, without waiting for the answer. Drive every gesture yourself (amiga_drag,
amiga_click, relative moves, --profile counters, --pip-dump). If the Amiga or the owner is not
available, do not wait indefinitely and do not guess: finish everything else, record what was not
run and what it needs, and follow the draft-PR rule in DELIVERY. Stop early only for a true
physical blocker (no access, hardware down), and state exactly what blocks.

IMPLEMENTATION + VERIFICATION ORDER
1. Write the checklist into tasks/todo.md; write the expected values of plan D14 into
   tests/test_clock.c and tests/test_prefs.c (plan §4.2); then implement D1-D16 against the
   frozen contract.
2. Run the narrow host tests continuously (make host-test builds and runs all of them).
3. Run ONE self-review of the diff against plan §3 and Q1-Q6; fix every valid correctness
   finding.
4. Full local verification: make host-test, make host-sanitize, make amiga (no warnings), the
   grep of plan §4.1, the scratch test of plan §4.3, the impeccable critique and polish pass, and
   an agent-driven smoke run of plan §4.5 steps 2 and 5 on the booted system.
5. Independent reviews, Heavy tier, in sequence: Opus -> Codex -> (hardware) -> Fable (REVIEW).
6. Hardware checks §4.5 and the sweep §4.6 with the reviewed build. If hardware forces a code
   change: commit, rerun step 4's commands, and run one more Opus round on that delta.
7. Commit each review round's fixes BEFORE the next round starts.
8. This repo has no docker services or integration suite; the equivalent rule here is: before
   any measured run, check with Status that exactly one dock runs and that no other test program
   is running on the Amiga.
9. Before pushing, run git status --short UNFILTERED and account for every modified file: it is
   in a commit on this branch, or left alone for a stated reason. Run it again after the last
   review round and after any Codex run. Only the diff against HEAD proves what ships.
10. Any wait on external state (a spawned reviewer, gh, a transfer) is one foreground Bash call
    that blocks until it resolves, without run_in_background and without the Monitor tool. Never
    end your turn assuming something will wake you: a stopped session sits idle until someone
    resumes it by hand.

REVIEW (Heavy: pixels the input.device handler reads are rewritten in place by the main task,
and the preferences file format changes)
Severity: P0 crash, hang, data loss or lost preferences; P1 merge-blocking correctness defect,
regression or unmet requirement; P2 concrete non-trivial defect, edge-case failure or missing test
that would let a real defect through. Style, naming, optional refactoring and speculation are not
findings. Reviews run one at a time; resolve every valid finding before the next round. Every
reviewer report is capped at about 300 words plus tables: findings with file:line and a concrete
failure scenario, no narrative. Reviewers re-derive only R1-R5 of plan §5.
- Opus: Agent({ subagent_type: "general-purpose", model: "opus", prompt: "Review the diff
  git diff main...dock-clock in /Users/reinedelwall/GitRepos/DockAwesome against
  tasks/plan-dock-clock.md §3 (D1-D16) and its requirements Q1-Q6. Re-derive R1-R5 of §5 from
  the code. Report only P0/P1/P2 findings (definitions in §5) with file:line and a concrete
  failure scenario; no style or refactoring. You may run make host-test. At most 300 words plus
  tables." })
  Fix, commit, run a NEW fresh Opus round; stop after one clean round.
- Codex: codex exec review --base main --dangerously-bypass-approvals-and-sandbox. Fix valid
  P0/P1/P2 findings; rerun only if code changed. If tokens are unavailable, skip it and say so
  in the handover.
- Fable final pass, once, after the hardware work: Agent({ subagent_type: "general-purpose",
  model: "fable", prompt: <in this order> (a) "Requirements:
  /Users/reinedelwall/GitRepos/DockAwesome/tasks/plan-dock-clock.md, the owner's request and
  Q1-Q6 at its top, §3 (D1-D16) and §4"; (b) the complete output of git diff main...dock-clock
  (as a file path with the changed-file list if it is too large to paste); (c) every Opus and
  Codex finding with its resolution; then ONLY this question: "Is this implementation complete
  against the original requirements, and is there anything blocking merge?" })
  A blocker is fixed, its verification rerun, and one new Fable pass run.
Never use subagent_type "fork" for a reviewer (a fork runs on your own model).

DELIVERY
- Commit messages say what was done, without overclaiming. End commit messages and the PR body
  with the attribution lines your own session's instructions give.
- When §5 is clean and §4 is recorded in tasks/todo.md: push dock-clock ONCE, then
  gh pr create --draft --base main with a non-overclaiming title and a body that lists what was
  verified where (host, build, the booted system, the old/new/new/old sweep table), what was not
  run, assumptions (plan §8 plus yours) and deviations. Then run gh run list --branch dock-clock
  (no workflows exist; expect none), and only after that, as a separate command,
  gh pr ready <n>. Never push to see what happens; a problem found after the push is reproduced
  and fixed locally as a whole before any further push.
- If the hardware evidence is missing (plan §4.5 and §4.6 on the booted system), leave the PR a
  DRAFT with a "Blocked on hardware" checklist naming each missing run and what the owner must
  do for it. Do not mark it ready.
- Push and PR creation are pre-authorized. Merging is NOT authorized: never merge, never enable
  auto-merge. The owner merges.
- Re-read the PR state before reporting it: gh pr view <n> --json state,isDraft,mergedAt.
- Write tasks/handover-dock-clock-pr1.md per plan §9, facts only, and state in it
  "FINAL PR - no further kickoff". It is committed before the push, so the PR URL and its final
  state go in the PR itself and in your final report, not in a second push. This is the plan's
  last PR: write no further kickoff file.

EXIT CRITERIA
- D1-D16 implemented; grep -nE "int64|long long|float|double" src/dock_clock.c prints nothing;
  git diff main...dock-clock -- src/dock_compose.c src/dock_renderer.c src/amiga_input_handler.c
  is empty; the render goldens are unchanged.
- make host-test, make host-sanitize and make amiga green, no warnings; plan D9's
  _Static_assert compiles; the §4.3 scratch test passed.
- impeccable critique and polish run; self-review done; Opus clean; Codex clean or skipped with
  the reason; Fable reports nothing blocking merge.
- Hardware checks and the sweep table in tasks/todo.md for the booted system; other boots listed
  as not run. The dock is running on the Amiga, RAM: is clean, no extra binaries are left
  behind.
- Draft "## 1.1 (draft)" section in RELEASE_NOTES.md with verified claims only; lessons added
  for any correction; handover written with "FINAL PR - no further kickoff".
- Unfiltered git status --short reconciled against HEAD.
- Branch pushed once; PR open against main: ready (gh pr view <n> --json isDraft is false) when
  the hardware evidence is complete, otherwise draft with the "Blocked on hardware" checklist.
  Not merged.
