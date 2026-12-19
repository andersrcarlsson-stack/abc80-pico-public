# 3D-printed case

> **Not tested yet:** this case has not been printed so far. Only the rear holes have been checked,
> with a 1:1 paper template on a built board.

A one-piece printed shell in the style of the original ABC80, over a 12 mm plywood base that
carries the board. Files: [`../case/`](../case/).

![case](../case/images/print_outside.png)

| File | What |
|---|---|
| `abc80_case_print_top.stl` / `.step` | **The shell — upload this for a quote.** 368 × 240 × 58 mm, about 340 cm³ |
| `rear_panel_1to1.pdf` | 1:1 paper template of the rear holes, to check against your board before ordering |
| `make_case_print.py` + `board.json` | FreeCAD script that builds the model (and re-exports the STL/STEP) |
| `make_panel_drawing.py` | Rebuilds the paper template from the script's hole table |
| `images/` | Renders: outside, side, rear, bottom, inside |

## Design

- **Shape after the original:** a gentle wedge (deck 38 → 41 mm), a big rounded front edge, a soft
  recessed keyboard tray, a smooth curve up to the raised rear part, a fine pinstripe groove, and
  a shallow recess on top of the rear part (good for pencils). All outer edges rounded (R20 sides,
  R2–R3 on the tray). No logos.
- **3 mm shell**, open at the bottom. Width 368 mm (the original is ~373) so it fits common
  printers' 370 mm build limit in one piece.
- **The base** is 12 mm plywood, cut to fit inside the shell (corners R17). It carries the board on
  9 standoffs, the **speaker face down** in a round pocket (41 mm, 6 mm deep, from the top) under the
  space bar, with a grille of 19 × 3 mm holes through the base, and **four rubber feet** so the grille
  is clear of the table. The base is 2 mm short at the front (see fitting).
- **Fixing like the original:** four screws **from the sides** into the edge of the base, two per
  side, 45 mm from the front and the rear, 6 mm up. Wood screws ~3.5 × 16 mm, pre-drill the base
  edge 2.5 mm.
- **Rear panel printed in:** a 2 mm wall just behind the sockets, set 5.5 mm back from the rear face
  like the original's recessed panels. The holes for the parts that stick out past the board edge
  (volume shaft, power switch, debug socket) are 1 mm oversize; the D-sub's hex posts pass through.
- No vents: the board uses only 1–2 W.

## Fitting

Hold the case with its **front lifted**, feed the parts that stick out at the rear into their holes,
then lower the front. The holes slide straight along those parts over the last few degrees, and the
base is 2 mm short at the front so the front wall can swing down past it. Then fit the four side
screws.

## Before ordering: the paper test

The hole positions come from the KiCad board and were checked on a built board. Still, print
`rear_panel_1to1.pdf` at **100 %** (check the 50 mm bar), cut it out and hold it against **your**
board: the dashed "PCB top" line on the PCB's top surface, the "PCB edge" mark on the board corner
at the USB-C end. If a hole is off, fix the `OPENINGS` table in `make_case_print.py`, rebuild the
model in FreeCAD (see the script header) and regenerate the template.

## Ordering the print

Upload the STL to an online print service (for example JLC3DP, or Craftcloud, which compares many
print shops). The case was quoted in two processes:

- **SLA resin** — about $50 for this part. Smooth surface (good for paint), but more brittle than
  nylon: a knock on a corner can crack it, and sunlight can yellow it (paint or a clear UV coat
  prevents that). Don't over-tighten the side screws or the D-sub screws.
- **MJF nylon (PA12)** — about $100 more, tougher, grainier surface, grey or dyed black.

Of the resins offered, **LEDO 6060** (white, tough, described as not yellowing easily) is the
recommended choice; **CBY** ("ABS-like", the toughest) if the case will be carried around a lot.
These ratings are the print service's own descriptions, not lab tests.
