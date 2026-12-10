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
  punctuation the field can accept; **unit prefixes (k/M/µ/n…) become a per-field
  unit affordance** (suffix chip / cycle), not fake punctuation.
- **Complete, consistent symbol bar:** every calc exposes the punctuation its
  fields actually accept (derive from field `AutoFormat`/grammar) — no empty bars,
  no missing `/` or `:`.
- **Stop overloading `+`/`-` for list rows.** Use a dedicated affordance (an
  on-screen "＋ add / − remove" chip, or Fn+Enter) and **show it in the hint bar**.
- **Consistent separator behaviour:** either let the user type the separator and
  the formatter normalizes it, or visibly show it's auto — don't silently drop it.
- **Per-calc hint bar** that lists that calc's real keys (fields, mode, units,
  list add/remove).
- Consider enabling `text_entry_mode` within fields so bare keys type, with an
  explicit nav affordance — **decision needed** (see Open Questions).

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

## 6. Suggested implementation phases (post-approval)
1. **Keyboard unification** (highest priority, user's main ask): shared input
   component; split units from punctuation; complete symbol bars; de-overload
   `+`/`-`; per-calc hint bar. One system for all calculators.
2. **Cross-cutting UI polish:** mode selector widget, solve-blank captions,
   label/placeholder cleanup, empty-state placeholders.
3. **Per-calc schema tuning** group by group (labels, modes, unit chips).
4. **Bespoke layouts** for the 4–5 candidates in §5.

## 7. Open questions for user
- **`text_entry_mode` in fields:** should bare keys type the letter inside a field
  (with nav moved to an explicit affordance), or keep today's F/X nav + Sym-for-
  punctuation model? This is the core "same keyboard logic" decision.
- **Unit entry:** prefer per-field **unit chips you cycle**, a **suffix dropdown**,
  or keep typing `k/M/u` inline (just shown consistently)?
- **Bespoke scope:** OK to do all 5 bespoke candidates in §5, or start with
  Resistor-color + Base-converter only?
- **Mode selector style:** segmented tabs vs a cycling chip for multi-mode calcs?
