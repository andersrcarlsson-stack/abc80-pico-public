# ABC80-Pico case, 3D-PRINT version (styled after the original ABC80). Builds abc80_case_print.FCStd + STL.
# Needs board.json (part positions exported from the KiCad board) next to this script.
# Run:  QT_QPA_PLATFORM=offscreen FreeCAD_1.1.4-Linux-x86_64-py311.AppImage make_case_print.py
# Coordinates: X = KiCad x, Y = -KiCad y (so +Y = towards the rear), Z = up, 0 = bottom of base.
# All sizes in mm. Heights of parts are ESTIMATES (no parts measured yet).
import json, os, sys, traceback
def _die(t, v, tb):
    traceback.print_exception(t, v, tb); os._exit(1)
sys.excepthook = _die
import FreeCAD as App, Part
from FreeCAD import Vector as V
try:
    import FreeCADGui as Gui
except ImportError:
    Gui = None

HERE = os.path.dirname(os.path.abspath(__file__))
B = json.load(open(os.path.join(HERE, 'board.json')))
P = {k['ref']: k for k in B}

# ---------------- parameters ----------------
CASE_W, CASE_D = 368.0, 240.0      # 368: fits JLC3DP MJF (max 370 x 276 x 360)
WALL_SIDE      = 3.0               # printed wall (side + front)              # side + front wall of the top (wraps the base)
WALL_REAR      = 8.0               # rear wall (plugs reach through it)
BASE_T         = 12.0              # crossply base
WASHER_T       = 0.5
STANDOFF_L     = 8.0               # Wurth 971080354, male up through the PCB
PCB_T          = 1.6
PCB_X0, PCB_X1, PCB_Y0, PCB_Y1 = 63.0, 353.0, 58.5, 232.0   # KiCad outline
DECK_ABOVE_PCB = 10.0              # tray floor = bottom edge of the caps (measured 10, 2026-12-18)
DECK_T         = 8.0               # wood thickness under the tray floor
TRAY_DEPTH     = 5.0               # recessed tray around the keys (like the original)
TRAY_W         = 300.0             # tray width (original ~302 mm, from the top photo)
TRAY_FRONT_GAP = 45.0              # case front edge to tray front edge (original ~45 mm)
TRAY_R         = 15.0              # tray front corners seen from above
HUMP_TOP       = 52.0              # top of the raised rear part
HUMP_T         = 8.0               # wood above the rear cavity
HUMP_CAV_FRONT = 117.0             # KiCad y where the tall rear parts end (U2 = 116.3)
KEY_GAP        = 1.0               # opening clearance around each cap
ROUNDOVER      = 12.0              # (unused in the printed version)
CORNER_R       = 20.0              # outer corners seen from above (template + flush-trim bit)
INNER_R        = 17.0              # base corners = inner shell corner (R_SIDE - WALL_P)              # inside corners of the cavity and the base: same centre as the 20 mm outer corner, so the wall stays 10 mm (8 at the rear)
CAP_BOTTOM     = 10.0              # cap bottom edge above PCB (measured on the real caps 2026-12-18)
CAP_TOP = {140.7: 19.5, 159.8: 17.0, 178.8: 16.5, 197.8: 17.0, 216.9: 17.5}  # R1..R4, space (measured, mean of back/front)
PART_H = {'A1': 12.5, 'J1': 17, 'U3': 21, 'U2': 13, 'J2': 8, 'SW57': 10, 'RV1': 12,
          'C3': 11.5, 'J4': 6, 'SW56': 4, 'D57': 3, 'U1': 2.5}   # above PCB, estimates
SPK_D, SPK_H   = 40.0, 19.0          # speaker OT480-B33 (measured height 19, rim to magnet back)
SPK_POCKET_D   = 41.0              # round pocket routed into the top of the base
SPK_POCKET     = 6.0               # pocket depth (base stays 6 mm under the speaker)
SPK_HOLE, SPK_PITCH = 3.0, 6.0     # grille: 3 mm holes, 6 mm hex pitch, through the rest of the base
FOOT_D, FOOT_H = 15.0, 6.0          # 4 rubber feet under the base: lift the speaker grille off the table
FOOT_INSET     = 30.0              # foot centre from the outer side / front / rear face
# Rear panel: ONE notch in the wooden rear wall, open at the bottom (so the top drops over the board),
# closed by a 2 mm aluminium panel that sits just behind the sockets (y 56-58) and carries every
# opening. Centre heights are ESTIMATES above the PCB top: check with a 1:1 paper print before drilling.
NOTCH_X0, NOTCH_X1, NOTCH_TOP = 79.0, 345.0, 39.0
PANEL_T, PANEL_GAP = 2.0, 0.5      # panel thickness; gap to the PCB rear edge
PANEL_CLR = 0.5                    # panel to notch clearance (each side + top)
# (ref, x centre (KiCad), centre height above PCB top, kind, size) - kind 'r' = w x h rectangle, 'c' = diameter
OPENINGS = [
    ('U3 V24 D-sub',   102.1, 7.0, 'dsub', (20.0, 12.0)),   # shell cut-out + 2 x 3.2 mm jackscrew holes, 25 mm apart
    ('A1 Pico USB',    145.0, 5.0, 'r', (12.0, 8.5)),       # micro-USB overmold
    ('J4 debug',       165.75, 3.0, 'r', (9.0, 7.0)),       # the turned PH socket sticks through
    ('J1 HDMI',        185.7, 7.0, 'r', (16.0, 7.0)),       # plug shell
    ('SW56 RESET',     223.0, 3.5, 'c', 4.0),               # press with a pen
    ('RV1 volume',     256.0, 6.5, 'c', 8.0),               # shaft over the MIDDLE pin (PCB + ruler: 97 mm from the USB-C corner, 2026-12-06)
    ('SW57 power',     304.87, 4.5, 'c', 6.5),              # M6 bushing; 2 mm lower after the paper test 2026-12-06
    ('J2 USB-C',       328.3, 5.7, 'r', (13.5, 7.5)),       # USB-C overmold
]
# ---------------------------------------------

PCB_Z = BASE_T + WASHER_T + STANDOFF_L          # bottom of PCB
PCB_TOP = PCB_Z + PCB_T
TRAY_Z = PCB_TOP + DECK_ABOVE_PCB               # tray floor = bottom edge of the caps
DECK_Z = TRAY_Z + TRAY_DEPTH                    # rim around the tray
cx = (PCB_X0 + PCB_X1) / 2
X0, X1 = cx - CASE_W / 2, cx + CASE_W / 2
REAR = PCB_Y0 - WALL_REAR                       # KiCad y of the outer rear face
FRONT = REAR + CASE_D

def box(x0, y0, x1, y1, z0, z1):
    """Box from KiCad x/y range and z range."""
    xa, xb = sorted((x0, x1)); ya, yb = sorted((-y0, -y1))
    return Part.makeBox(xb - xa, yb - ya, z1 - z0, V(xa, ya, z0))

doc = App.newDocument('abc80_case')
def add(name, shape, color, group, alpha=0):
    o = doc.addObject('Part::Feature', name); o.Shape = shape; group.addObject(o)
    if Gui and o.ViewObject:
        o.ViewObject.ShapeColor = color; o.ViewObject.Transparency = alpha
        if name == 'Top': o.ViewObject.DisplayMode = 'Shaded'   # no seam lines: they make tangent curves look sharp
    return o
def grp(n): return doc.addObject('App::DocumentObjectGroup', n)
gB, gP, gK, gT = grp('Base'), grp('PCB_and_parts'), grp('Keys'), grp('Top')

# Base: fits inside the top's walls
def vround(sh, r):
    """Round the vertical edges of a box seen from above."""
    return sh.makeFillet(r, [e for e in sh.Edges if abs(e.Vertexes[0].Point.z - e.Vertexes[-1].Point.z) > 1e-6])
BASE_FRONT_CLR = 2.0     # base 2 mm short at the front: room to tilt the case on over the rear parts
base = vround(box(X0 + WALL_SIDE, PCB_Y0, X1 - WALL_SIDE, FRONT - WALL_SIDE - BASE_FRONT_CLR, 0, BASE_T), INNER_R)
# Speaker: face down in front of the PCB, centred under the space bar, in a pocket in the base;
# it sounds through a grille of holes in the base (nothing on the top surface).
SPK_X = P['SW55']['x']
SPK_Y = (PCB_Y1 + FRONT - WALL_SIDE) / 2            # midway: PCB front edge .. inner front wall
base = base.cut(Part.makeCylinder(SPK_POCKET_D / 2, SPK_POCKET + 1, V(SPK_X, -SPK_Y, BASE_T - SPK_POCKET)))
import math
grille = []
for j in range(-4, 5):
    for i in range(-4, 5):
        hx = SPK_X + (i + (j % 2) * 0.5) * SPK_PITCH; hy = -SPK_Y + j * SPK_PITCH * math.sqrt(3) / 2
        if math.hypot(hx - SPK_X, hy + SPK_Y) <= SPK_D / 2 - 5:
            grille.append(Part.makeCylinder(SPK_HOLE / 2, BASE_T, V(hx, hy, -1)))
for g_ in grille: base = base.cut(g_)
add('Base', base, (0.80, 0.65, 0.45), gB)
spk = Part.makeCylinder(SPK_D / 2, 3, V(SPK_X, -SPK_Y, BASE_T - SPK_POCKET)).fuse(
      Part.makeCone(SPK_D / 2 - 1, 11, SPK_H - 3, V(SPK_X, -SPK_Y, BASE_T - SPK_POCKET + 3)))
add('Speaker', spk, (0.2, 0.2, 0.25), gP)
feet = [Part.makeCylinder(FOOT_D / 2, FOOT_H, V(fx, -fy, -FOOT_H))
        for fx in (X0 + FOOT_INSET, X1 - FOOT_INSET) for fy in (REAR + FOOT_INSET, FRONT - FOOT_INSET)]
add('Feet', Part.makeCompound(feet), (0.1, 0.1, 0.1), gB)

# PCB with mounting holes
pcb = box(PCB_X0, PCB_Y0, PCB_X1, PCB_Y1, PCB_Z, PCB_TOP)
holes = [k for k in B if k['ref'].startswith('H')]
for h in holes:
    pcb = pcb.cut(Part.makeCylinder(1.6, 5, V(h['x'], -h['y'], PCB_Z - 1)))
add('PCB', pcb, (0.1, 0.45, 0.15), gP)

# Standoffs, washers, nuts, screws
hw = []
for h in holes:
    x, y = h['x'], -h['y']
    hw.append(Part.makeCylinder(3.5, WASHER_T, V(x, y, BASE_T)))
    hexs = Part.makePolygon([V(x + 3.175 * __import__('math').cos(a * 3.14159265 / 3),
                               y + 3.175 * __import__('math').sin(a * 3.14159265 / 3), 0) for a in range(7)])
    hw.append(Part.Face(hexs).extrude(V(0, 0, STANDOFF_L)).translate(V(0, 0, BASE_T + WASHER_T)))
    hw.append(Part.Face(hexs).extrude(V(0, 0, 2.4)).translate(V(0, 0, PCB_TOP)))      # nut, stud cut flush
    hw.append(Part.makeCylinder(2.75, 1.7, V(x, y, 0)))                                 # countersunk head
add('Standoffs', Part.makeCompound(hw), (0.85, 0.75, 0.3), gP)

# Other parts on top of the PCB (Fab outline approximated by the footprint box)
parts = []
for r, hgt in PART_H.items():
    k = P[r]; x0, y0, x1, y1 = k['bb']
    if r == 'A1': y0, y1 = 58.7, 111.1
    if r == 'U3': y0 = 51.8
    if r == 'SW57': y0 = 41.8
    if r == 'RV1': y0 = 52.5
    parts.append(box(x0, y0, x1, y1, PCB_TOP, PCB_TOP + hgt))
add('Parts', Part.makeCompound(parts), (0.3, 0.3, 0.35), gP)

# Keys: switch housings + caps
sw, caps, opening = [], [], []
for k in B:
    if not (k['ref'].startswith('SW') and 'Cherry' in k['fp']): continue
    u = 7.0 if k['ref'] == 'SW55' else (1.5 if '1.50u' in k['fp'] else 1.0)
    x, y = k['x'], k['y']
    row = min(CAP_TOP, key=lambda r: abs(r - y))
    sw.append(box(x - 7, y - 7, x + 7, y + 7, PCB_TOP, PCB_TOP + 11.6))
    w = 19.05 * u - 1.05; d = 18.0
    zb, zt = PCB_TOP + CAP_BOTTOM, PCB_TOP + CAP_TOP[row]
    bot = Part.makePolygon([V(x - w/2, -y - d/2, zb), V(x + w/2, -y - d/2, zb), V(x + w/2, -y + d/2, zb),
                            V(x - w/2, -y + d/2, zb), V(x - w/2, -y - d/2, zb)])
    tw, td = w - 5.5, d - 5.0
    top = Part.makePolygon([V(x - tw/2, -y - td/2, zt), V(x + tw/2, -y - td/2, zt), V(x + tw/2, -y + td/2, zt),
                            V(x - tw/2, -y + td/2, zt), V(x - tw/2, -y - td/2, zt)])
    caps.append(Part.makeLoft([bot, top], True))
    g = KEY_GAP
    opening.append(box(x - w/2 - g, y - d/2 - g, x + w/2 + g, y + d/2 + g, TRAY_Z - DECK_T - 1, TRAY_Z + 1))
add('Switches', Part.makeCompound(sw), (0.15, 0.15, 0.15), gK)
add('Caps', Part.makeCompound(caps), (0.93, 0.90, 0.80), gK)

# ---- 3D-printed shell, styled after the original ABC80 (replaces the wooden top) ----
# Side profile (y = KiCad y, front = larger y; z up), extruded across the width, then cut to the
# rounded plan outline and hollowed to a WALL_P shell. Open at the bottom; the crossply base sits inside.
WALL_P      = 3.0        # printed wall
BULL_R      = 20.0       # big rounded front edge (was 16)
DECK_FRONT  = 38.0       # deck surface just behind the front bullnose (was 40; caps measured 2 mm lower, 2026-12-18)
DECK_REAR   = 41.0       # deck surface where the rear part starts (gentle wedge; was 43)
SLOPE_Y0    = HUMP_CAV_FRONT + HUMP_T   # rear part: sloped vent face from here (y 125) ...
SLOPE_Y1    = 105.0      # ... up to here
REAR_TOP    = 58.0       # top of the rear part
REAR_R      = 15.0       # rounded rear top edge (was 10)
FIN_Y0, FIN_Y1, FIN_DEPTH = 62.0, 100.0, 5.0   # recessed "heatsink" field on top of the rear part
FIN_T, FIN_PITCH = 2.0, 5.0
VENT_W, VENT_PITCH = 2.5, 7.0                  # slots in the sloped face
VENTS      = False      # 2026-12-05: tried without the vent slots
FINS       = False      # 2026-12-05: no fins either (dust); the recessed field stays
PLAN_R      = 30.0       # corners seen from above (was 20)
R_CONCAVE   = 20.0       # deck -> sloped face
R_CONVEX    = 15.0       # sloped face -> top of the rear part
R_SIDE      = 10.0       # side faces -> top surfaces (the original is very smooth)
R_RIM       = 3.0        # rim of the tray and of the pencil recess
R_RECESS    = 8.0        # pencil recess corners seen from above
LOG = open(os.path.join(HERE, 'make_case_print.log'), 'w')
STRIPE_FROM_FRONT = 30.0 # pinstripe groove on the deck, mm from the front face

def deck_z(y):           # deck surface height at KiCad y
    yf = FRONT - BULL_R
    return DECK_FRONT + (DECK_REAR - DECK_FRONT) * (yf - y) / (yf - SLOPE_Y0)

def profile(t, zb=None):
    """Closed side profile, inset by t (t=0 outer skin, t=WALL_P inner cavity)."""
    if zb is None: zb = -1 if t else 0
    yF, yR = FRONT - t, REAR + t
    pts = [V(0, -yR, zb), V(0, -yF, zb), V(0, -yF, deck_z(FRONT - BULL_R) - BULL_R)]
    edges = []
    def seg(a, b): edges.append(Part.LineSegment(a, b).toShape())
    seg(pts[0], pts[1]); seg(pts[1], pts[2])
    # front bullnose: quarter circle from the front face up onto the deck
    r = BULL_R - t; cyy, czz = FRONT - BULL_R, deck_z(FRONT - BULL_R) - BULL_R
    a = V(0, -(cyy + r), czz); m = V(0, -(cyy + r * 0.7071), czz + r * 0.7071); b = V(0, -cyy, czz + r)
    edges.append(Part.Arc(a, m, b).toShape())
    p_deck_rear = V(0, -(SLOPE_Y0 + (t * 0.6)), deck_z(SLOPE_Y0) - t)
    seg(b, p_deck_rear)
    p_top_front = V(0, -(SLOPE_Y1 + t * 0.6), REAR_TOP - t)
    seg(p_deck_rear, p_top_front)
    rr = max(REAR_R - t, 1.0)
    p_top_rear = V(0, -(REAR + REAR_R), REAR_TOP - t)
    seg(p_top_front, p_top_rear)
    c2 = V(0, -(REAR + REAR_R), REAR_TOP - REAR_R)
    q = V(0, -(REAR + REAR_R - rr * 0.7071), REAR_TOP - REAR_R + rr * 0.7071)
    e = V(0, -yR, REAR_TOP - REAR_R)
    edges.append(Part.Arc(p_top_rear, q, e).toShape())
    seg(e, pts[0])
    return Part.Face(Part.Wire(Part.__sortEdges__(edges)))

def plan(t, z0=-2, z1=80):
    return vround(box(X0 + t, REAR + t, X1 - t, FRONT - t, z0, z1), PLAN_R - t)

def smooth(t):
    """Profile solid inset by t, with the profile transitions rounded, cut to the plan and the top edges rounded."""
    sh = profile(t).extrude(V(X1 - X0 + 20, 0, 0)).translate(V(X0 - 10, 0, 0))
    def along_x(e, y, z):
        a, b = e.Vertexes[0].Point, e.Vertexes[-1].Point
        return abs(a.y - b.y) < 1e-6 and abs(a.z - b.z) < 1e-6 and abs(a.x - b.x) > 1 and \
               abs(-a.y - y) < 2 + t and abs(a.z - z) < 2 + t
    for (y, z, r) in ((SLOPE_Y0, deck_z(SLOPE_Y0), R_CONCAVE + t), (SLOPE_Y1, REAR_TOP, R_CONVEX - t)):
        es = [e for e in sh.Edges if along_x(e, y, z)]
        try: sh = sh.makeFillet(r, es)
        except Exception as ex: LOG.write('t=%s profile fillet failed at y=%s: %s\n' % (t, y, ex))
    sh = sh.common(plan(t))
    rs = R_SIDE - t
    def side_top(e):
        if any(vx.Point.z < 1.0 for vx in e.Vertexes): return False
        m = e.valueAt((e.FirstParameter + e.LastParameter) / 2)
        hx, hy = (X1 - X0) / 2 - t, (FRONT - REAR) / 2 - t
        mx, my = (X0 + X1) / 2, -(REAR + FRONT) / 2
        qx = abs(m.x - mx) - hx + (PLAN_R - t); qy = abs(m.y - my) - hy + (PLAN_R - t)
        d = (max(qx, 0) ** 2 + max(qy, 0) ** 2) ** 0.5 + min(max(qx, qy), 0) - (PLAN_R - t)
        return abs(d) < 1e-3 and m.z > 1.0
    es = [e for e in sh.Edges if side_top(e)]
    try: sh = sh.makeFillet(rs, es); LOG.write('t=%s side fillet R%.0f ok, %d edges\n' % (t, rs, len(es)))
    except Exception as ex: LOG.write('t=%s side fillet R%.0f FAILED, %d edges: %s\n' % (t, rs, len(es), ex))
    return sh
# Smooth everywhere: extrude the side profile, round its transitions, then round the WHOLE outline of
# both side faces (side -> top, bullnose, rear, and the front/rear corners) in one go. Inner = same at
# WALL_P inset with the radius minus WALL_P, so the wall stays WALL_P all round.
def along_x(sh, y, z, t):
    out = []
    for e in sh.Edges:
        a, b = e.Vertexes[0].Point, e.Vertexes[-1].Point
        if abs(a.y - b.y) < 1e-6 and abs(a.z - b.z) < 1e-6 and abs(a.x - b.x) > 1 and abs(-a.y - y) < 2 + t and abs(a.z - z) < 2 + t:
            out.append(e)
    return out
def body(t, r_side):
    sh = profile(t).extrude(V(X1 - X0 - 2 * t, 0, 0)).translate(V(X0 + t, 0, 0))
    for (y, z, r) in ((SLOPE_Y0, deck_z(SLOPE_Y0), R_CONCAVE + t), (SLOPE_Y1, REAR_TOP, R_CONVEX - t)):
        try: sh = sh.makeFillet(r, along_x(sh, y, z, t))
        except Exception as ex: LOG.write('t=%s profile fillet y=%s FAILED %s\n' % (t, y, ex))
    sides = [f for f in sh.Faces if f.Surface.__class__.__name__ == 'Plane' and abs(abs(f.normalAt(0, 0).x) - 1) < 1e-6]
    es = [e for f in sides for e in f.Edges if max(v.Point.z for v in e.Vertexes) > 0.5]
    sh = sh.makeFillet(r_side, es)
    LOG.write('t=%s side outline R%.0f ok (%d edges)\n' % (t, r_side, len(es)))
    return sh
for R_SIDE in (20.0, 15.0, 12.0):
    try:
        outer = body(0, R_SIDE); inner = body(WALL_P, R_SIDE - WALL_P); break
    except Exception as ex:
        LOG.write('side R%.0f failed: %s\n' % (R_SIDE, ex))
top = outer.cut(inner)
# fixing bosses (heat-set insert M3 from below, screw through the base): 4, outside the PCB
BOSSES = []   # 2026-12-05: no screw towers. Like the original: screws from the SIDES into the base edge.
SIDE_SCREW_Y = (REAR + 45, FRONT - 45)        # 2 per side
SIDE_SCREW_Z = BASE_T / 2                      # middle of the 12 mm crossply
for sy in SIDE_SCREW_Y:
    for xs, d in ((X0 - 1, 1), (X1 + 1, -1)):
        top = top.cut(Part.makeCylinder(1.9, WALL_P + 2, V(xs, -sy, SIDE_SCREW_Z), V(d, 0, 0)))     # 3.8 mm clearance
        top = top.cut(Part.makeCylinder(3.6, 1.2, V(xs, -sy, SIDE_SCREW_Z), V(d, 0, 0)))            # seat for a pan head
LOG.write('side screws: %d holes at y=%s, z=%.0f\n' % (2 * len(SIDE_SCREW_Y), SIDE_SCREW_Y, SIDE_SCREW_Z))
for bx, by in BOSSES:
    b = Part.makeCylinder(4.5, 80, V(bx, -by, BASE_T)).common(outer)
    top = top.fuse(b).cut(Part.makeCylinder(2.0, 8, V(bx, -by, BASE_T - 0.1)))
# recessed tray around the keys (front corners rounded), floor = cap bottom
def trayplan(off, z0, z1):
    t = box(cx - TRAY_W / 2 - off, SLOPE_Y0 - off, cx + TRAY_W / 2 + off, FRONT - TRAY_FRONT_GAP + off, z0, z1)
    return t.makeFillet(TRAY_R + off, [e for e in t.Edges if abs(e.Vertexes[0].Point.z - e.Vertexes[-1].Point.z) > 1e-6
                                        and abs(e.Vertexes[0].Point.y + (FRONT - TRAY_FRONT_GAP + off)) < 1e-6])
top = top.fuse(trayplan(WALL_P, TRAY_Z - WALL_P, 80).common(outer))     # floor + walls of the tray
top = top.cut(trayplan(0, TRAY_Z, 80))
op = opening[0]
for o in opening[1:]: op = op.fuse(o)
top = top.cut(op.removeSplitter())
# "heatsink" field: recessed area on the rear part with fins running across the width
fin_x0, fin_x1 = cx - TRAY_W / 2, cx + TRAY_W / 2
top = top.fuse(vround(box(fin_x0 - WALL_P, FIN_Y0 - WALL_P, fin_x1 + WALL_P, FIN_Y1 + WALL_P,
                   REAR_TOP - FIN_DEPTH - WALL_P, 80), R_RECESS + WALL_P).common(outer))     # floor + walls of the recess
top = top.cut(vround(box(fin_x0, FIN_Y0, fin_x1, FIN_Y1, REAR_TOP - FIN_DEPTH, 80), R_RECESS))
# round the rims of the tray and of the recess (edges on their outline, above the floors)
def on_rr(m, x0, y0, x1, y1, r, front_only=False):
    mx, my, hx, hy = (x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2, (y1 - y0) / 2
    qx = abs(m.x - mx) - hx + r; qy = abs(-m.y - my) - hy + r
    if front_only and -m.y < my: qx, qy, r0 = abs(m.x - mx) - hx, abs(-m.y - my) - hy, 0
    else: r0 = r
    d = (max(qx, 0) ** 2 + max(qy, 0) ** 2) ** 0.5 + min(max(qx, qy), 0) - r0
    return abs(d) < 1e-3
def rim_edges(sh, which):
    out = []
    for e in sh.Edges:
        m = e.valueAt((e.FirstParameter + e.LastParameter) / 2)
        zmin = min(vx.Point.z for vx in e.Vertexes)
        if which == 'tray' and zmin > TRAY_Z + 4 and -m.y > SLOPE_Y0 + 0.5 and \
           on_rr(m, cx - TRAY_W / 2, SLOPE_Y0, cx + TRAY_W / 2, FRONT - TRAY_FRONT_GAP, TRAY_R, True):
            out.append(e)
        if which == 'recess' and zmin > REAR_TOP - FIN_DEPTH + 1 and on_rr(m, fin_x0, FIN_Y0, fin_x1, FIN_Y1, R_RECESS):
            out.append(e)
    return out
# tray floor -> tray walls: small concave radius (fills the inside corner)
def floor_edges(sh):
    out = []
    for e in sh.Edges:
        zs = [vx.Point.z for vx in e.Vertexes]
        m = e.valueAt((e.FirstParameter + e.LastParameter) / 2)
        if max(abs(z - TRAY_Z) for z in zs) < 0.01 and abs(m.z - TRAY_Z) < 0.01 and -m.y > SLOPE_Y0 - 0.5 and \
           on_rr(m, cx - TRAY_W / 2, SLOPE_Y0, cx + TRAY_W / 2, FRONT - TRAY_FRONT_GAP, TRAY_R, True):
            out.append(e)
    return out
for r in (3.0, 2.0, 1.5):
    es = floor_edges(top)
    try: top = top.makeFillet(r, es); LOG.write('tray floor fillet R%.1f ok, %d edges\n' % (r, len(es))); break
    except Exception as ex: LOG.write('tray floor fillet R%.1f failed (%d edges): %s\n' % (r, len(es), ex))
for which in ('recess', 'tray'):
    done = False
    for r in (R_RIM, 2.0, 1.5, 1.0):
        es = rim_edges(top, which)
        try:
            top = top.makeFillet(r, es); LOG.write('%s rim fillet R%.1f ok, %d edges\n' % (which, r, len(es))); done = True; break
        except Exception as ex:
            LOG.write('%s rim fillet R%.1f failed (%d edges): %s\n' % (which, r, len(es), ex))
    if not done and which == 'tray':      # last try: front edge + front corners only (the part you see most)
        es = [e for e in rim_edges(top, 'tray') if -e.valueAt((e.FirstParameter + e.LastParameter) / 2).y > SLOPE_Y0 + 40]
        try: top = top.makeFillet(2.0, es); LOG.write('tray FRONT rim R2 ok, %d edges\n' % len(es))
        except Exception as ex: LOG.write('tray front rim failed: %s\n' % ex)
fins = []
y = FIN_Y0 + FIN_PITCH - FIN_T / 2
while y + FIN_T < FIN_Y1 - 1:
    fins.append(box(fin_x0, y, fin_x1, y + FIN_T, REAR_TOP - FIN_DEPTH - 0.1, REAR_TOP - 0.5)); y += FIN_PITCH
if FINS:
    for f in fins: top = top.fuse(f)
# vent slots through the sloped face
vents = []
xv = fin_x0 + 6
while xv < fin_x1 - 6:
    vents.append(box(xv - VENT_W / 2, SLOPE_Y1 + 3, xv + VENT_W / 2, SLOPE_Y0 - 3, DECK_REAR - 5, REAR_TOP + 5)); xv += VENT_PITCH
vv = vents[0]
for v_ in vents[1:]: vv = vv.fuse(v_)
if VENTS: top = top.cut(vv.common(outer.cut(inner)))
# pinstripe groove across the deck near the front
ys = FRONT - STRIPE_FROM_FRONT
top = top.cut(box(X0 + 30, ys - 0.5, X1 - 30, ys + 0.5, deck_z(ys) - 0.6, deck_z(ys) + 2))
# rear: window for the aluminium panel, open at the bottom (panel sits just behind the sockets)
# Rear panel INTEGRATED in the shell (2026-12-05): a 2 mm printed wall just behind the sockets (y 56-58),
# recessed 5.5 mm from the rear face like the original's black panels. Fitting: hold the case with the front
# lifted, feed the parts that stick out (volume shaft, power switch, J4, D-sub posts) into their holes, then
# lower the front. Those holes are oversized for that; the base is shortened at the front to give room.
py1 = PCB_Y0 - PANEL_GAP; py0 = py1 - PANEL_T
top = top.fuse(box(NOTCH_X0 - WALL_P, REAR + WALL_P - 0.01, NOTCH_X1 + WALL_P, py1, 0, NOTCH_TOP + WALL_P))
top = top.cut(box(NOTCH_X0, REAR - 1, NOTCH_X1, py0, -1, NOTCH_TOP))          # the recess, open at the bottom
TILT_CLR = 1.0                                                                # extra hole size for the tilt-in fitting
STICK_OUT = ('J4 debug', 'RV1 volume', 'SW57 power')
for name, x, h, kind, sz in OPENINGS:
    z = PCB_TOP + h; extra = TILT_CLR if name in STICK_OUT else 0.0
    if kind == 'c':
        hole = Part.makeCylinder(sz / 2 + extra / 2, PANEL_T + 2, V(x, -(py0 - 1), z), V(0, -1, 0))
    else:
        w, hh = sz
        hole = box(x - (w + extra) / 2, py0 - 1, x + (w + extra) / 2, py1 + 1, z - (hh + extra) / 2, z + (hh + extra) / 2)
        if kind == 'dsub':
            for dx in (-12.5, 12.5):                                          # 5.5: the hex posts pass through
                hole = hole.fuse(Part.makeCylinder(2.75, PANEL_T + 2, V(x + dx, -(py0 - 1), z), V(0, -1, 0)))
    top = top.cut(hole)
top = top.removeSplitter()
add('Top', top, (0.86, 0.80, 0.66), gT, alpha=0)

doc.recompute()
doc.saveAs(os.path.join(HERE, 'abc80_case_print.FCStd'))
import MeshPart, Mesh
Mesh.Mesh(MeshPart.meshFromShape(Shape=doc.getObject('Top').Shape, LinearDeflection=0.05, AngularDeflection=0.2)).write(os.path.join(HERE, 'abc80_case_print_top.stl'))
doc.getObject('Top').Shape.exportStep(os.path.join(HERE, 'abc80_case_print_top.step'))
print('VOLUME_CM3 %.1f BBOX %s' % (doc.getObject('Top').Shape.Volume / 1000, doc.getObject('Top').Shape.BoundBox))

if Gui:
    import math
    v = Gui.ActiveDocument.ActiveView
    def shot(view, fname):
        for _ in range(3):              # offscreen camera lags: set the view several times
            getattr(v, view)(); Gui.updateGui(); v.fitAll(); Gui.updateGui()
        v.saveImage(os.path.join(HERE, fname), 1400, 900, 'White')
    shot('viewIsometric', 'print_outside.png')
    shot('viewRight', 'print_side.png')
    shot('viewBottom', 'print_bottom.png')
    shot('viewRear', 'print_rear.png')
    doc.getObject('Top').ViewObject.Visibility = False
    shot('viewIsometric', 'print_inside.png')
    doc.getObject('Top').ViewObject.Visibility = True
    doc.save()
    import glob
    [os.remove(f) for f in glob.glob(os.path.join(HERE, '*.FCBak'))]
print('DONE pcb_z=%.1f tray_z=%.1f deck_z=%.1f front_y=%.1f spk_xy=%.1f,%.1f spk_top=%.1f cavity_top=%.1f holes=%d' % (PCB_Z, TRAY_Z, DECK_Z, FRONT, SPK_X, SPK_Y, BASE_T - SPK_POCKET + SPK_H, TRAY_Z - DECK_T, len(grille)))
LOG.close()
os._exit(0)
