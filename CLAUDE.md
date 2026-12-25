# Komvos: project notes for Claude

A circuit simulator in the browser, with its own C++ solver compiled to WebAssembly. A CV project for an ECE student. `SPEC.md` is the source of truth; ask before departing from it.

## Who does what
- **Claude writes everything:** solver, screen, tests, scripts and documentation.
- **Alex guides:** direction, decisions, trying each milestone and approving it.
- Bring real decisions to Alex as two or three options with a recommendation, in plain language. Settle small technical details yourself and mention them.
- Stop after each milestone. Show how to run it, what works and what doesn't, and wait for approval.
- At the end of each milestone, add a short plain-language explanation to `docs/how-it-works.md`: what was built, why it works, and the main trade-offs. Alex will be asked about this in interviews.

## Stack
- Solver: C++20, CMake, Catch2. Emscripten for the browser build.
- Screen: Vite + TypeScript, SVG editor, solver in a Web Worker.
- Validation: ngspice and Python scripts.
- Hosting: static site on GitHub Pages. No server.

## Rules that must not be broken
1. **The solver is our own code.** No simulator or linear-algebra library in the shipped solver. They are allowed in tests only.
2. **Never present an unconverged result as valid.** Every result carries a status.
3. **Do not hide accuracy failures** or loosen a tolerance to make a test pass. Explain the cause and ask.
4. **Choose validation circuits before seeing results.** Publish them all.
5. **Never write ngspice reference values by hand.** Generate them by running ngspice, and record its version.
6. **The solver does not depend on the screen.** The same source builds natively and for the browser.

## Working rules
- Write tests first for solver work. Check against exact formulas where they exist, then ngspice.
- Run native tests with address and undefined-behaviour sanitizers.
- Check current Emscripten, Vite and Catch2 docs before using them.
- State units and sign conventions in the code wherever current direction matters.
- Prefer clear code over clever code. Optimise only after measuring.
- English for code, site, README and report.
- Make small commits. Ask before pushing, publishing or making the repository public.

## Commands (update as the project grows)
- Configure and build: `cmake -S solver -B build && cmake --build build`
- Solver tests: `ctest --test-dir build --output-on-failure`
- Solve a circuit: `./build/komvos validation/circuits/01-divider.cir`
- Accuracy table: `python3 validation/validate.py` (`--write` saves it; `validation/make_reference.py` reruns ngspice)
- Transient table: `python3 validation/validate_transient.py` (`--write` saves it; `validation/make_transient_reference.py` reruns ngspice; `validation/random_circuits.py` compares random circuits, `--junctions` adds diodes and transistors)
- AC table: `python3 validation/validate_ac.py` (`--write` saves it; `validation/make_ac_reference.py` reruns ngspice; `validation/random_ac.py` compares random circuits)
- Sparse solver on every circuit: add `--komvos validation/komvos-sparse` to the three `validate` scripts, or set `KOMVOS` to it for the random ones
- Report: `python3 report/build.py` remakes the PDF from saved data. `report/README.md` lists the measuring scripts
- Site: `cd web && npm run dev` (compiles the WebAssembly first)
- Site tests: `cd web && npm test`, then `npm run build && npm run test:browser` (`node tests/offline.mjs` runs only the offline and update checks)
- Offline: `web/offline/` holds the service worker. It exists only in a build, not in `npm run dev`. `node offline/make-icons.mjs` redraws the app icons
