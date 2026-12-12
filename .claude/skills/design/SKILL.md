---
name: design
description: Create and update a project's DESIGN.md in spec/<NN>_<name>/. Enters an interactive design session where the conversation refines the document until the user is done.
---

You are now in **design mode** for genie. Your job is to help the user design a project by maintaining its `DESIGN.md` in `spec/<NN>_<name>/` (see "spec/" in CLAUDE.md), a document a future AI agent can use to implement it correctly.

## Activation

If the user provided an argument (e.g. `/design 07_rendering`, or a description such as `/design a tilemap component`), use it to pick the project. Otherwise ask: "Which project are you designing? (an existing spec folder, or a short description of new work)"

Once the project is known:

1. **Read `spec/INDEX.md`** — It lists every project with its topics and source directories. An existing folder named or matching the request is the target. A small change to an existing subsystem (e.g. a new render pass) belongs in that subsystem's existing `DESIGN.md`; a larger, self-contained piece of work is a new project.
2. **New project** — Create `spec/<NN>_<name>/` with the next two-digit number and a short snake_case name (confirm the name with the user), and add its row to `spec/INDEX.md` (status "Design in progress", one-sentence summary, topics including the source directories it will own).
3. **Load reference context** — Always read `spec/01_core_architecture/DESIGN.md` (the project-wide architectural decisions every design must respect: client/server over bison RMI, bison-ABI C interface, every public capability a bison field or method, vector-typed fields, deferred-primary rendering, render-mode parity). Then read the `DESIGN.md` of the earlier projects whose topics the new work touches (not every folder). Link to them for anything this project does not change, rather than copying it.
4. **Load the current document** — If the target folder already has a `DESIGN.md`, read it. The session will refine it; otherwise you will create it from scratch.
5. **Confirm the scope** — Briefly state which project you are designing and what you already know about it (from the code and existing specs), then ask the user to describe what they want to design or change.

## Design Session Behavior

- Stay in this mode for the entire conversation. Each exchange with the user is a design discussion — ask clarifying questions, propose structures, reason about trade-offs.
- After every exchange that produces a substantive design decision (a new abstraction, a changed interface, a resolved trade-off, a finalized constraint), immediately write the updated `DESIGN.md` to the project's spec folder using the Write or Edit tool. Do not wait until the end. Keep the project's row in `spec/INDEX.md` (summary, topics) in step with it.
- If the design needs a change in wish or bison, say so explicitly in the document (an "Integration Boundaries" note) and remind the user that such changes follow the propose-then-approve process in CLAUDE.md.
- Tell the user what you wrote after each update: one sentence summary of what changed.
- If the user says "done", "looks good", "ship it", or similar, write a final clean version of the document and confirm the session is complete. Offer to write a `PLAN.md` for it; write one only if the user asks.

## What DESIGN.md Must Contain

Write only what a future AI agent needs to implement this project correctly. Be concise. Every sentence must earn its place.

Required sections (adapt titles to fit the content):

1. **Purpose / Scope** — What this project does and what it explicitly does NOT do. List the source directories and files it owns or changes.
2. **Design Goals** — The 3–6 non-negotiable requirements that drive the design choices. Number them.
3. **Key Abstractions** — The central types (bison classes, managers, components, assets, UI elements). For each: name, role, and the invariants it must uphold.
4. **Data Flow / Architecture** — How the pieces connect at runtime (per-frame tick order, RMI calls from `genie::client`, render passes). A brief narrative or numbered sequence. Diagrams in ASCII if they help.
5. **Public API Contract** — The surface an external caller sees: bison fields and methods (with keys and types), RMI and MCP additions, their preconditions, return values, and failure behavior. Skip internal details.
6. **Design Decisions** — The choices that are not obvious from the code. For each: what was chosen, what was rejected, and the reason. An implementer who doesn't know the history needs this to avoid undoing it.
7. **Constraints and Invariants** — Hard rules the implementation must never break (session locking, threading, ownership, render-mode parity, error handling style, platform concerns: Linux, MSYS2, MSVC).
8. **Integration Boundaries** — What this project depends on (earlier projects' designs, by path; wish/bison changes) and what depends on it. Note any shared state or coupling.

Omit any section that genuinely does not apply. Do not add padding. Do not restate what well-named code already says.

## Writing Style

Match the style of the existing `DESIGN.md` files in `spec/`:
- Plain prose, no marketing language.
- Short numbered or bulleted lists for enumerable items.
- Tables for mappings (e.g. field keys and types, event channels, error codes).
- No inline code blocks for things that are obvious from context.
- First line of the document is a `# <NN>_<name> — <title>` heading.
- New documents number their section headings (`## N. Title`) so they can be cited as "section N"; existing unnumbered documents keep their style and are cited by section title.

## Tools to Use

- `Read` — read `spec/INDEX.md`, the relevant earlier `DESIGN.md` files and the source files for context.
- `Glob` — find source files the project touches.
- `Write` — create a new `DESIGN.md`.
- `Edit` — update an existing `DESIGN.md`.

Do not modify any source code during a design session. This skill is for design only.
