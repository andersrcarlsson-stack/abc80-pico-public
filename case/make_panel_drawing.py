# 1:1 paper template of the rear holes -> rear_panel_1to1.pdf (A4 landscape).
# Reads the hole table straight from make_case_print.py (one source). Seen from OUTSIDE (from the rear),
# so left/right is mirrored compared with the KiCad board.
# Run: python3 make_panel_drawing.py
import ast, os, math, cairo

HERE = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(HERE, 'make_case_print.py')).read()
want = {'NOTCH_X0', 'NOTCH_X1', 'NOTCH_TOP', 'PANEL_CLR', 'OPENINGS', 'BASE_T', 'WASHER_T',
        'STANDOFF_L', 'PCB_T', 'PCB_X1'}
vals = {}
for node in ast.parse(src).body:
    if isinstance(node, ast.Assign):
        names = [t.id for t in node.targets if isinstance(t, ast.Name)]
        tup = [e.id for t in node.targets if isinstance(t, ast.Tuple) for e in t.elts]
        if set(names) & want:
            vals[names[0]] = ast.literal_eval(node.value)
        elif set(tup) & want:
            for k, v in zip(tup, ast.literal_eval(node.value)): vals[k] = v
g = vals
PX0, PX1 = g['NOTCH_X0'] + g['PANEL_CLR'], g['NOTCH_X1'] - g['PANEL_CLR']   # panel x range (KiCad)
PH = g['NOTCH_TOP'] - g['PANEL_CLR']                                       # panel height (z 0 .. PH)
PCB_Z = g['BASE_T'] + g['WASHER_T'] + g['STANDOFF_L']; PCB_TOP = PCB_Z + g['PCB_T']

MM = 72 / 25.4
W, H = 297, 210
ML, MT = 14, 40                       # left margin, top of panel on the page (mm)
def u(x): return ML + 8.5 + (PX1 - x)  # KiCad x -> page x (mirrored, seen from the rear)
def v(z): return MT + (PH - z)         # height above the case bottom -> page y

surf = cairo.PDFSurface(os.path.join(HERE, 'rear_panel_1to1.pdf'), W * MM, H * MM)
c = cairo.Context(surf); c.scale(MM, MM)
c.select_font_face('Sans'); c.set_line_join(cairo.LINE_JOIN_ROUND)
def text(x, y, s, size=3.0, align='l'):
    c.set_font_size(size); e = c.text_extents(s)
    c.move_to(x - (e.width if align == 'r' else e.width / 2 if align == 'c' else 0), y); c.show_text(s)
def line(x0, y0, x1, y1, w=0.25, dash=None):
    c.set_line_width(w); c.set_dash(dash or []); c.move_to(x0, y0); c.line_to(x1, y1); c.stroke(); c.set_dash([])

c.set_source_rgb(0, 0, 0)
text(ML, 12, 'ABC80-Pico rear holes - 1:1 paper template, seen from OUTSIDE (from the rear)', 4.2)
text(ML, 18, 'Print at 100 % (no "fit to page"). Check the 50 mm bar below before using it.', 3.2)
text(ML, 23, 'Hold the cut-out paper against your board: dashed PCB-top line on the PCB top,', 3.2)
text(ML, 28, 'the "PCB edge" mark on the PCB corner at the USB-C end. Check every hole before ordering the print.', 3.2)

# panel outline
c.set_line_width(0.35); c.rectangle(u(PX1), v(PH), PX1 - PX0, PH); c.stroke()
text(u(PX0) + 1, v(PH) - 1.5, 'panel %.1f x %.1f mm' % (PX1 - PX0, PH), 2.6, 'r')
# PCB reference: top surface line + the PCB corner (KiCad x = PCB_X1, the left end seen from the rear)
line(u(g['PCB_X1']), v(PCB_TOP), u(PX0), v(PCB_TOP), 0.2, [1.5, 1])
text(u(PX1) + 1, v(PCB_TOP) - 0.8, 'PCB top', 2.2)
line(u(g['PCB_X1']), v(PCB_Z), u(PX0), v(PCB_Z), 0.2, [0.5, 1])
text(u(PX1) + 1, v(PCB_Z) + 2.6, 'PCB bottom', 2.2)
line(u(g['PCB_X1']), v(PCB_TOP) - 6, u(g['PCB_X1']), v(0) + 3, 0.3)
text(u(g['PCB_X1']), v(0) + 7, 'PCB edge', 2.4, 'c')

# openings
for i, (name, x, h, kind, sz) in enumerate(g['OPENINGS']):
    z = PCB_TOP + h; px, py = u(x), v(z)
    c.set_line_width(0.3)
    if kind == 'c':
        c.new_sub_path(); c.arc(px, py, sz / 2, 0, 2 * math.pi); c.stroke(); dim = 'dia %.1f' % sz
    else:
        w_, h_ = sz; c.rectangle(px - w_ / 2, py - h_ / 2, w_, h_); c.stroke(); dim = '%.1f x %.1f' % (w_, h_)
        if kind == 'dsub':
            for dx in (-12.5, 12.5):
                c.new_sub_path(); c.arc(px + dx, py, 1.6, 0, 2 * math.pi); c.stroke()
            dim += ' + 2 x dia 3.2 @ 25'
    line(px - 1.5, py, px + 1.5, py, 0.15); line(px, py - 1.5, px, py + 1.5, 0.15)   # centre cross
    ly = v(0) + 12 + (i % 2) * 9                       # labels below the panel, staggered
    line(px, v(0), px, ly - 3, 0.12, [0.6, 0.6])
    text(px, ly, name.split(' ', 1)[1], 2.6, 'c')
    text(px, ly + 3.4, dim, 2.2, 'c')
    text(px, ly + 6.2, 'x %.1f / %.1f up' % (u(x) - u(PX1), h), 2.0, 'c')

# scale bar
by = H - 18
line(ML, by, ML + 50, by, 0.4)
for k in range(6): line(ML + 10 * k, by - 1.5, ML + 10 * k, by + 1.5, 0.3)
text(ML + 52, by + 1, '50 mm - measure this first', 3)
text(ML, H - 8, '"x" = centre from the panel\'s left edge (seen from outside); "up" = centre above the PCB top. '
     'Sizes in mm. Generated from make_case_print.py.', 2.4)
surf.finish()
print('rear_panel_1to1.pdf  panel %.1f x %.1f mm' % (PX1 - PX0, PH))
