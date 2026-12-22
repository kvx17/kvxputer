# Calculator UI Audit & Tailoring Plan (kvxputer zero)

Planning document — **no code yet**. Scope agreed with user:
- **All** calculators: the basic **Calculator** + all **41 engineering calcs** (8 groups).
  The 3 "Others" entries are life-counter *games*, not calculators — excluded.
- **Depth:** tune each calc's schema in the shared form, and build **bespoke**
  layouts only where the generic form is genuinely awkward.
- **Keyboard:** unify — today "each calculator handles the keyboard differently";
  the goal is **one shared input model** for every calculator.

Screenshots captured from the desktop emulator via `page engcalc_<N>` /
`page calculator` (one fresh run per screen). All 42 screens reviewed.

---

## 1. Architecture (what exists today)

Two independent calculator UIs, each with its **own** key handling:

| System | Screen | Input model | Symbol entry |
|---|---|---|---|
| Basic **Calculator** | `calculator_screen.cpp` | own `handle_key`/`type_key`; symbol strip **above** the field; example line; no field-to-field nav | `CalcKeyBar` glyphs `./-+*()` **+** physical Sym layer |
| **Engineering calcs** (41) | `eng_calc_screen.cpp` (one shared screen) | own `handle_key`/`type_key`; **F/X** = prev/next field; **Z/C** (Left/Right) = cycle mode; `+`/`-`/`=` = list add/remove; per-field auto-format | per-**Op** `CalcKeyBar` glyphs **+** physical Sym layer |

Each engineering calc is driven by an `OpSchema` (`eng_calc_form.cpp`): a
`FormKind` (`Labeled` / `Paste` / `List`), an optional set of `ModeDef`s, a list
of `FieldDef`s (label + `AutoFormat`), and a **per-Op `glyphs` string** that fills
the on-screen symbol bar.

### Keyboard delivery (physical)
`linux_input.cpp::resolve_printed_key` already supports a global layer system:
- **Sym + key** → the blue punctuation on the keycap (e.g. `B`→`.`, `N`→`/`), and
  this works regardless of screen — so `:` `/` `,` `.` are *physically typeable
  everywhere* via Sym.
- **Fn + key** → orange legends / arrows. Bare **F/X/Z/C** act as arrows **unless
  `text_entry_mode` is on**.
- **Neither calculator screen calls `set_text_entry(true)`** — so both keep F/X/Z/C
  as navigation, and rely on Sym (or the on-screen bar) for punctuation.

---

## 2. Keyboard: why it feels different per calculator (the priority)

The physical Sym layer is uniform, but the **experienced** behaviour diverges for
four concrete reasons:

1. **Per-Op symbol bars are inconsistent — some are empty.**
   Glyph sets range from `./-+*()` to a single char to **nothing**:
   - Empty bar (no on-screen punctuation at all): **Baud, Battery, OUI**.
   - The bar mixes *punctuation* with *unit-prefix letters*: `.kMu`, `.kMun`,
     `.CFk`, `.kMGT`, `.W`, `x`, `%`… So the "symbol" row means different things
     on different calcs, and a symbol a calc needs (e.g. `/`) is simply absent if
     it's not in that Op's string.

2. **Symbol keys are hijacked by context — same key, different action.**
   In the engineering screen:
   - **List calcs** (`Parallel`, `CidrAgg`): `+`/`=` add a row, `-` removes a row
     (when the field is empty). So `-`/`+` can't be typed normally there.
   - **Auto-format swallows separators:** in MAC fields `:`/`.` are ignored, in
     ISO-date fields `-` is ignored, in ISO-time `:` is ignored (the formatter
     re-inserts them). Typing the separator "does nothing," which reads as broken.
   - **Z/C (Left/Right)** cycle the mode only when focus is on the mode chip.

3. **Two different handlers.** The basic Calculator and the engineering screen
   don't share input code, so shortcuts, the symbol-bar position, and nav differ.

4. **The hint bar is identical on every calc** (`Tab help | Enter run | F/X fields
   | Esc`) and never mentions the calc's *real* special keys (list `+`/`-`, mode
   `Z/C`, unit keys), so users can't discover them.

### Proposed unified input model
- **One shared input component** used by *every* calculator (extract the
  engineering screen's field/keybar/format logic into a reusable unit; make the
  basic Calculator use it, or align it field-for-field).
- **Separate "punctuation" from "units."** The on-screen symbol bar carries only
  punctuation the field can accept; **[Confirmed] unit prefixes (k/M/µ/n, °C/°F…)
  become a per-field unit chip you cycle** (e.g. Ω → kΩ → MΩ), not fake
  punctuation in the symbol row.
- **Complete, consistent symbol bar:** every calc exposes the punctuation its
  fields actually accept (derive from field `AutoFormat`/grammar) — no empty bars,
  no missing `/` or `:`.
- **Stop overloading `+`/`-` for list rows.** Use a dedicated affordance (an
  on-screen "＋ add / − remove" chip, or Fn+Enter) and **show it in the hint bar**.
- **Consistent separator behaviour:** either let the user type the separator and
  the formatter normalizes it, or visibly show it's auto — don't silently drop it.
- **Per-calc hint bar** that lists that calc's real keys (fields, mode, units,
  list add/remove).
- **[Confirmed] Enable `text_entry_mode` inside fields** so bare keys type their
  character; move field-to-field nav onto an explicit modifier affordance
  (Fn+arrows and/or an on-screen control). This is the agreed "normal keyboard"
  behaviour, applied identically to every calculator.

---

## 3. Cross-cutting UI findings (most/all calcs)

| # | Finding | Where | Proposed fix |
|---|---|---|---|
| C1 | Symbol bar conflates punctuation + unit letters | all labeled electronics/data calcs | split units into a per-field unit chip |
| C2 | Empty symbol bar — no on-screen punctuation | Baud, Battery, OUI | populate from field grammar (even if just `.`/`:`) |
| C3 | "mode: X (Z/C)" chip is clunky and easy to miss | all multi-mode calcs | clearer mode selector (tabs/segmented chip), label without the key hint |
| C4 | Free-text fields for enumerated values | BaseConvert (from/to), Units (from/to), Measure (unit) | **bespoke** pickers (see §5) |
| C5 | Hidden modes (not shown in Paste UI) | **CRC** (5 modes, invisible) | surface a mode selector in Paste kind |
| C6 | Cryptic labels/placeholders | Resistor "colors/r", Subnet "extra", Baud "bits/frm" (truncated), BaseConvert "width" | rename to plain words; widen/shorten to avoid truncation |
| C7 | No "leave blank to solve" hint | Ohm's law, LED resistor, dividers, etc. | inline hint / caption on solver calcs |
| C8 | Identical hint bar everywhere | all | per-calc hint (ties to keyboard §2) |
| C9 | Result/output area not visible until run; no empty-state guidance | all | show the example/expected result shape as placeholder |
| C10 | List add/remove undiscoverable | Parallel, CidrAgg | on-screen add/remove chip + hint (ties to §2) |

---

## 4. Per-calculator notes

Legend: **Kind** = form kind; **Bar** = current glyph string; **B?** = bespoke candidate.

### Network
| Calc | Kind | Bar | Fields | Notes / proposed |
|---|---|---|---|---|
| Subnet | Labeled ×5 modes | `.:/` | IP, extra | Rename "extra" per mode (mask/prefix/count). Mode chip clearer. Bar OK. |
| CIDR aggregate | List 2–12 | `./` | CIDR… | List add/remove chip + hint. Bar OK. |

### Electronics
| Calc | Kind | Bar | Fields | Notes / proposed |
|---|---|---|---|---|
| Ohm's law | Labeled | `.-` | V, I, R, W | Add "leave one blank to solve" caption. 2×2 grid good. |
| Resistor color | Labeled | `(space)` | colors/r | **B?** color-band picker; label cryptic; empty-ish bar. |
| LED resistor | Labeled | `.` | Vs, Vf, mA | Clear; unit chip for mA. |
| Voltage divider | Labeled ×3 | `.kMu` | R1, R2, Vin | Units→chips (C1). Solve-blank hint. |
| Parallel R | List 2–8 | `.kMu` | value… | Units→chips; add/remove chip (C10). |
| Voltage drop | Labeled | `.` | 5 fields | Dense; check label fit; unit chips. |
| RC timer | Labeled | `.kMun` | 3 | Units→chips. |
| Reactance | Labeled ×4 | `.kMun` | F, C | Units→chips; mode clearer. |
| 555 timer | Labeled ×2 | `.kMun` | Ra, Rb, C | Units→chips; show astable/monostable clearly. |
| Battery life | Labeled | `(empty)` | 2 | **C2** empty bar → add `.`; unit chips. |
| PWM | Labeled | `.ku` | 2 | Units→chips. |

### Radio
| Calc | Kind | Bar | Fields | Notes / proposed |
|---|---|---|---|---|
| Frequency ↔ λ | Labeled | `.kMG` | 2 | Units→chips. |
| dBm/watts | Labeled | `.` | 3 | Clear. |
| FSPL | Labeled ×2 | `.kMG` | 2 | Units→chips; mode clearer. |

### Cyber
| Calc | Kind | Bar | Fields | Notes / proposed |
|---|---|---|---|---|
| Entropy | Paste | `(space)` | paste | Fine; bar barely needed. |
| Hash identify | Paste | `$` | paste | Fine. |
| JWT decode | Paste | `.` | paste | Fine; big field good. |
| XOR | Paste | ` :` | paste | Fine. |
| MAC vendor (OUI) | Labeled | `(empty)` | MAC | **C2**: empty bar but MAC auto-`:`. Prefilled sample good. |

### Data
| Calc | Kind | Bar | Fields | Notes / proposed |
|---|---|---|---|---|
| Base converter | Labeled | `x` | value, from, to, width | **B?** base chips (HEX/DEC/BIN/OCT) for from/to; "width" → "bits". |
| Byte units | Labeled | `.kMGT` | 2 | Units→chips. |
| Transfer time | Labeled | `.kMG` | 2 | Units→chips. |
| Bitmask | Labeled ×2 | `x,` | width, bits | Possible bit-grid bespoke (low priority). |
| CRC | Paste ×5 | `(space)` | paste | **C5** modes invisible → add CRC-8/16/32… selector. |
| Hex viewer | Paste | `:` | paste | Fine. |
| Epoch | Labeled ×3 | `-:` | seconds | Date mode needs ISO field; mode clearer. |
| Date difference | Labeled ×2 | `-` | date A, date B | ISO-date auto-format; separator UX (§2). |
| Time difference | Labeled | `-:` | 2 | ISO-time auto-format; separator UX. |
| kWh cost | Labeled | `.W` | 3 | `W` in bar is a unit → chip. |
| Baud bit-time | Labeled | `(empty)` | baud, bits/frm | **C2** empty bar; **C6** "bits/frm" truncated → "bits/frame". |

### GPS
| Calc | Kind | Bar | Fields | Notes / proposed |
|---|---|---|---|---|
| Distance | Labeled | `.-` | 4 | GeoDec format; dense — check label fit. |
| Coordinates | Labeled | `.-` | lat, lon | Clean; maybe format chip (DD/DMS). |

### General
| Calc | Kind | Bar | Fields | Notes / proposed |
|---|---|---|---|---|
| Percentage | Labeled ×3 | `.%` | %, of | Clear; mode chip clearer. |
| Tip split | Labeled | `.` | bill, tip%, people | **Cleanest calc — use as the template.** |
| Units | Labeled | `.` | value, from, to | **B?** unit pickers for from/to. |
| Temp/Length/AWG | Labeled ×3 | `.CFk` | value, unit | **B?** unit picker; C/F/k in bar are units. |
| Motor | Labeled | `.-` | 4 | Unit chips; label fit. |
| Gas | Labeled ×3 | `.-` | 3 | Mode clearer. |
| Flow | Labeled ×4 | `.` | 4 | Mode clearer. |

### Basic Calculator
Own layout: symbol strip `./-+*()` on top, `DEG` mode chip, example line, free
expression field. **Different from the eng calcs** → fold into the shared input
model (§2) while keeping the expression/example affordance.

---

## 5. Bespoke layout candidates (where generic form is awkward)
1. **Resistor color** — color-band selector (pick bands → value), not a text field.
2. **Base converter** — base chips (HEX/DEC/BIN/OCT) for from/to.
3. **Units / Temp-Length-AWG** — unit pickers (from/to lists) instead of free text.
4. **CRC** — visible algorithm selector (the modes exist but are hidden).
5. *(Optional, lower priority)* **Bitmask** — bit grid; **Coordinates** — DD/DMS toggle.

Everything else stays on the shared form with schema tuning (labels, modes, unit
chips, symbol bar, hint, solve-blank captions).

---

## 6. Implementation phases
1. **Keyboard unification** (highest priority) — **✅ IMPLEMENTED (device test pending)**:
   - `text_entry_mode` enabled for the lifetime of both calculator screens
     (`EngCalcScreen` + `CalculatorScreen`), reset in their destructors. Now
     **every printable key — letters, digits and Sym punctuation — types** into
     the focused field, identically in all calculators. Fixes "can't type c/f/x/z"
     (e.g. `cos`, `sqrt`) and inconsistent symbol entry.
   - Removed the bare-letter→arrow remap (`map_nav_letter`) and the `f`/`x`
     field-nav interception. **Navigation is now arrow-only** (the device's Fn
     layer on F/X/Z/C): Up/Down = fields, Left/Right = mode on the mode row / text
     cursor in a field.
   - **De-overloaded `+`/`-`** in List calcs: they now type. Row add = **Down past
     the last field**; row remove = **Backspace on an empty trailing row**
     (`add_list_row` / `try_remove_list_row`).
   - **Per-calc hint bar** (`typing_hint`) now reflects each calc's real keys
     (fields/mode vs list +row/-row vs paste), trimmed to fit ~41 chars.
   - *Deferred to a later pass (not blocking):* extracting one physically-shared
     input component — behaviour is already unified across both screens.
   - *Still in this workstream (next):* symbol bar = punctuation only + **unit
     cycle chip** per numeric field (moved to phase 2 widgets since it needs the
     new chip widget).
2. **Shared widgets** — **partially done**:
   - **✅ Segmented-tab mode selector** — multi-mode calcs now show all modes as
     tabs (`SectionTabs`) with a gliding accent underline, replacing the terse
     `mode: X (Z/C)` label. Focus the tab row (Up) → Left/Right switch; the row
     gets a subtle fill when focused. (`mode_tabs_`/`mode_box_` in EngCalcScreen.)
   - **✅ Empty-state placeholder** — the result area shows the calc's dim input
     example until the first run (clears to full ink on run).
   - **⚠ Unit cycle chip** per numeric field — **deferred**: the SI suffix parsing
     is **per-calc and inconsistent** (e.g. in the resistor calc `'m'` means *mega*,
     not milli — `eng_calc_lib.cpp:261`). A single generic unit widget would have to
     match each calc's own parser, so this is folded into phase-3 per-calc tuning
     rather than a blind generic rollout.
   - **☐ Solve-blank captions** — fold into phase-3 per-calc tuning (it's per-calc).
   - **✅ Reusable choice-field** (bonus) — `FieldDef.choices` renders a field as a
     cyclable chip (Left/Right) instead of a text box; guarded by `choices != null`
     so the other 40 calcs are untouched. Used by the Base converter (phase 4).
3. **Per-calc schema tuning** group by group (labels, modes, units, hints,
   label/placeholder cleanup, truncation fixes).
4. **Bespoke layouts — all five:**
   - **✅ Base-converter base chips** — `from`/`to` are now HEX/DEC/BIN/OCT/ALL
     cyclable chips (via the reusable choice-field); `width`→`bits`. Verified:
     `FF` HEX→DEC = 255, and the `ALL` mode (which must lead the line) builds
     correctly via a small `build_line` reorder.
   - **✅ Resistor-color picker** — bands are now **colour-swatch chips** (painted
     the real colour, contrasting text) built on the choice-field; **4/5/6-band**
     via the segmented tabs; the value computes **live** as you cycle a band or
     switch band count (`band_color`, `recolor_swatch`, `preview_result`). Seeds a
     familiar 4.7 kΩ 5% (yellow-violet-red-gold). Verified in the emulator.
   - **☐ Units pickers**, **☐ Temp/Length/AWG picker**, **☐ CRC mode selector** —
     remaining.

## 7. Decisions (confirmed with user)
- **Key model:** *Letters type inside fields* (`text_entry_mode` on), field nav on
  an explicit modifier affordance. One identical model for all calculators.
- **Units:** *Per-field unit chip you cycle* (keeps the symbol bar pure
  punctuation).
- **Bespoke scope:** *All five* candidates in §5.
- **Mode selector:** *Segmented tabs* for multi-mode calcs.
