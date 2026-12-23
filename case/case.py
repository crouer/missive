# Boîte aux lettres Missive : génère les pièces à imprimer en 3D (STL) et des aperçus.
# Lancer : blender -b --python case.py -- <dossier de sortie> [mini|qr204]
#   ex. : blender -b --python case.py -- mini mini   et   -- qr204 qr204
#   mini  (par défaut) : mini imprimante thermique type Adafruit 597
#   qr204 : imprimante QR204 58 mm
# Toutes les cotes sont en millimètres. Repère : façade en y = 0 (regarde vers -y),
# arrière en y = L, x vers la droite quand on regarde la façade, z vers le haut.
import bpy, bmesh, math, os, sys
from mathutils import Matrix, Vector

ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
OUT = ARGS[0] if ARGS else "."
PRINTER = ARGS[1] if len(ARGS) > 1 else "mini"

# ---------------------------------------------------------------- imprimante
# cadre (bezel) visible devant la façade, découpe = corps de l'imprimante + 0,6 mm de jeu
if PRINTER == "qr204":     # QR204 : cadre 82 x 58, corps 77 x 53 x 42
    W = 110.0
    BEZ_W, BEZ_H = 82.0, 58.0
    CUT_W, CUT_H = 77.6, 53.6
    PRINTER_DEPTH = 44.0
    TEXT_W = 62.0
    FLAG_Y = 57.0      # drapeau sur l'avant du flanc ; le moteur (y 51 à 74) passe juste derrière l'imprimante
elif PRINTER == "mini":    # Adafruit 597 : 111 x 65 x 57, découpe de montage 103 x 57
    W = 132.0
    BEZ_W, BEZ_H = 111.0, 65.0
    CUT_W, CUT_H = 103.6, 57.6
    PRINTER_DEPTH = 57.0
    TEXT_W = 75.0
    FLAG_Y = 80.0      # moteur du drapeau derrière l'imprimante, plus profonde
else:
    sys.exit("imprimante inconnue : " + PRINTER)

# ---------------------------------------------------------------- réglages
HS = 75.0          # hauteur des flancs droits (le toit arrondi commence là)
L = 168.0          # longueur du corps
T = 2.0            # épaisseur des parois (2,4 avant le 20 déc. : plus fin = moins cher)
PLATE = 2.5        # épaisseur de la façade (l'imprimante se clipse dedans)
GAP = 0.25         # jeu entre façade et corps
LIP = 2.0          # rebord intérieur sur lequel la façade vient buter
EDGE = 1.6         # arrondi des bords avant et arrière

PZ = T + GAP + 9.0 + BEZ_H / 2       # centre de l'imprimante en hauteur

TEXT = "MISSIVE"                     # largeur du mot : TEXT_W (selon l'imprimante)
TEXT_Z = PZ + BEZ_H / 2 + 13.35      # bas des lettres (83 mm pour la QR204)
TEXT_D = 1.2       # relief des lettres
FONT = "/System/Library/Fonts/Supplemental/Arial Rounded Bold.ttf"

JACK_W, JACK_H, JACK_Z = 26.0, 13.0, 12.0   # passage des câbles (bloc + USB), arrière en bas
FLAG_Z = HS - 10.0                   # axe du drapeau, haut du flanc droit, à FLAG_Y de la façade
FLAG_T = 3.0       # épaisseur du drapeau
FLAG_ARM = 78.0    # longueur du drapeau, de l'axe au haut du panneau
# tête du moteur SG90 qui sort du flanc : un grand rond autour de l'axe + un petit rond collé
# Mesuré à la règle : environ 10 mm et 4 mm. Le trou du corps prend la taille 2
# de la plaquette d'essai ; changer ces valeurs selon la taille qui s'emboîte le mieux.
SG_SIZES = [(11.2, 3.6, 6.0), (11.6, 3.6, 6.0), (12.0, 3.6, 6.0)]   # tailles 1, 2, 3 : gros rond 11,6 / 12,0 / 12,4 mm et petit rond 4,0 mm dessous, jeu compris
SG_BIG_D, SG_SMALL_D, SG_DIST = SG_SIZES[1]   # diamètres et écart des centres (mm)
SG_PLAY = 0.2      # jeu tout autour : la tête s'emboîte sans forcer

R_OUT = W / 2

# ---------------------------------------------------------------- outils
def clear():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)

def profile(d, n=72):
    """Profil de la boîte (rectangle + demi-cercle), rentré de d vers l'intérieur."""
    hw, zf, r = R_OUT - d, d, R_OUT - d
    pts = [(-hw, zf), (hw, zf)]
    for i in range(n + 1):
        a = math.pi * i / n
        pts.append((r * math.cos(a), HS + r * math.sin(a)))
    return pts

def rings_mesh(name, rings):
    """Solide fermé à partir d'anneaux successifs [(y, [(x, z), ...]), ...] de même taille."""
    bm = bmesh.new()
    vr = [[bm.verts.new((x, y, z)) for (x, z) in pts] for (y, pts) in rings]
    n = len(vr[0])
    for a, b in zip(vr, vr[1:]):
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new((a[i], a[j], b[j], b[i]))
    bm.faces.new(list(reversed(vr[0])))
    bm.faces.new(vr[-1])
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return to_obj(bm, name)

def to_obj(bm, name):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    return ob

def box(name, x0, x1, y0, y1, z0, z1):
    bm = bmesh.new()
    m = Matrix.Translation(((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2)) @ Matrix.Diagonal((x1 - x0, y1 - y0, z1 - z0, 1))
    bmesh.ops.create_cube(bm, size=1.0, matrix=m)
    return to_obj(bm, name)

def cyl(name, r, depth, matrix, seg=64):
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=seg, radius1=r, radius2=r, depth=depth, matrix=matrix)
    return to_obj(bm, name)

def prism(name, outline, z0, z1):
    """Prisme vertical à partir d'un contour 2D (x, y)."""
    return rings_mesh_xy(name, outline, z0, z1)

def rings_mesh_xy(name, outline, z0, z1):
    bm = bmesh.new()
    a = [bm.verts.new((x, y, z0)) for (x, y) in outline]
    b = [bm.verts.new((x, y, z1)) for (x, y) in outline]
    n = len(a)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((a[i], a[j], b[j], b[i]))
    bm.faces.new(list(reversed(a)))
    bm.faces.new(b)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return to_obj(bm, name)

def apply_bool(a, b, op):
    m = a.modifiers.new("b", "BOOLEAN")
    m.operation = op
    m.solver = "EXACT"
    m.object = b
    dg = bpy.context.evaluated_depsgraph_get()
    me = bpy.data.meshes.new_from_object(a.evaluated_get(dg))
    a.modifiers.clear()
    old = a.data
    a.data = me
    bpy.data.meshes.remove(old)
    bpy.data.objects.remove(b)
    return a

def text_mesh(body, size, depth):
    cu = bpy.data.curves.new("txt", type="FONT")
    cu.body = body
    cu.font = bpy.data.fonts.load(FONT)
    cu.size = size
    cu.extrude = depth / 2
    cu.align_x = "CENTER"
    ob = bpy.data.objects.new("txt", cu)
    bpy.context.collection.objects.link(ob)
    dg = bpy.context.evaluated_depsgraph_get()
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
    bpy.data.objects.remove(ob)
    tob = bpy.data.objects.new("texte", me)
    bpy.context.collection.objects.link(tob)
    return tob

def check(ob):
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bad = sum(1 for e in bm.edges if not e.is_manifold)
    vol = bm.calc_volume(signed=False)
    xs = [v.co.x for v in bm.verts]; ys = [v.co.y for v in bm.verts]; zs = [v.co.z for v in bm.verts]
    bm.free()
    return bad, vol, (max(xs) - min(xs), max(ys) - min(ys), max(zs) - min(zs))

# ---------------------------------------------------------------- corps
def make_body():
    outer = rings_mesh("corps", [(0.0, profile(0)), (L, profile(0))])
    # bords avant et arrière arrondis, comme une tôle roulée
    bm = bmesh.new()
    bm.from_mesh(outer.data)
    rim = [e for e in bm.edges if abs(e.verts[0].co.y - e.verts[1].co.y) < 1e-6]
    bmesh.ops.bevel(bm, geom=rim, offset=EDGE, segments=4, affect="EDGES", profile=0.5)
    bm.to_mesh(outer.data)
    bm.free()

    inner, lip = profile(T), profile(T + LIP)
    cavity = rings_mesh("vide", [
        (-1.0, inner),            # logement de la façade
        (PLATE, inner),
        (PLATE, lip),             # rebord où bute la façade...
        (PLATE + LIP, inner),     # ... en pente à 45° : s'imprime sans support
        (L - T, inner),           # fond (paroi arrière pleine)
    ])
    apply_bool(outer, cavity, "DIFFERENCE")
    # passage des câbles en bas de la paroi arrière : fente aux bouts ronds
    rx = (JACK_W - JACK_H) / 2
    rot_y = Matrix.Rotation(math.pi / 2, 4, "X")
    slot = box("fente", -rx, rx, L - 3 * T, L + T, JACK_Z - JACK_H / 2, JACK_Z + JACK_H / 2)
    for sx in (-rx, rx):
        apply_bool(slot, cyl("fente_bout", JACK_H / 2, 4 * T, Matrix.Translation((sx, L - T / 2, JACK_Z)) @ rot_y), "UNION")
    apply_bool(outer, slot, "DIFFERENCE")
    # trou du drapeau, flanc droit : la forme exacte de la tête du moteur (deux ronds),
    # petit rond en dessous ; le moteur, collé dedans, ne peut plus tourner
    rot_x = Matrix.Rotation(math.pi / 2, 4, "Y")
    head = cyl("axe", SG_BIG_D / 2 + SG_PLAY, 4 * T, Matrix.Translation((R_OUT - T / 2, FLAG_Y, FLAG_Z)) @ rot_x)
    apply_bool(head, cyl("axe2", SG_SMALL_D / 2 + SG_PLAY, 4 * T, Matrix.Translation((R_OUT - T / 2, FLAG_Y, FLAG_Z - SG_DIST)) @ rot_x), "UNION")
    apply_bool(outer, head, "DIFFERENCE")
    return outer

# ---------------------------------------------------------------- plaquette d'essai du moteur
def make_motor_test():
    """Plaquette de 2,4 mm (comme la paroi) avec les trois tailles de trou, numérotées 1, 2, 3."""
    p = box("essai_moteur", -36, 36, -13, 13, 0, T)
    for i, (big, small, dist) in enumerate(SG_SIZES):
        x = -22 + 22 * i
        hole = cyl("g", big / 2 + SG_PLAY, 3 * T, Matrix.Translation((x, 2, T / 2)))
        apply_bool(hole, cyl("p", small / 2 + SG_PLAY, 3 * T, Matrix.Translation((x, 2 - dist, T / 2))), "UNION")
        apply_bool(p, hole, "DIFFERENCE")
        n = text_mesh(str(i + 1), 6.0, 1.2)
        ys = [v.co.y for v in n.data.vertices]
        n.data.transform(Matrix.Translation((x + 7, 6 - min(ys), T - 0.6)))
        apply_bool(p, n, "DIFFERENCE")
    return p

# ---------------------------------------------------------------- façade
def make_front(cut_only=False):
    if cut_only:   # petit cadre d'essai pour vérifier que l'imprimante se clipse bien
        plate = box("essai", -(CUT_W / 2 + 7), CUT_W / 2 + 7, 0, PLATE, PZ - CUT_H / 2 - 7, PZ + CUT_H / 2 + 7)
    else:
        plate = rings_mesh("facade", [(0.0, profile(T + GAP)), (PLATE, profile(T + GAP))])
    apply_bool(plate, box("decoupe", -CUT_W / 2, CUT_W / 2, -1, PLATE + 1, PZ - CUT_H / 2, PZ + CUT_H / 2), "DIFFERENCE")
    if cut_only:
        return plate
    t = text_mesh(TEXT, 10.0, TEXT_D)
    xs = [v.co.x for v in t.data.vertices]; ys = [v.co.y for v in t.data.vertices]
    s = TEXT_W / (max(xs) - min(xs))
    # texte dans le plan (x, z), en relief vers l'avant (-y)
    t.data.transform(Matrix.Translation((0, -min(ys) * s + TEXT_Z, 0)) @ Matrix.Diagonal((s, s, 1, 1)))
    t.data.transform(Matrix.Translation((0, -TEXT_D / 2 + 0.1, 0)) @ Matrix.Rotation(math.pi / 2, 4, "X"))
    apply_bool(plate, t, "UNION")
    # liseré en relief à 3 mm du bord, comme la porte emboutie d'une vraie boîte aux lettres
    rim = rings_mesh("lisere", [(-0.8, profile(T + GAP + 3)), (0.1, profile(T + GAP + 3))])
    apply_bool(rim, rings_mesh("lisere_int", [(-2, profile(T + GAP + 4.6)), (1, profile(T + GAP + 4.6))]), "DIFFERENCE")
    apply_bool(rim, box("lisere_imp", -BEZ_W / 2 - 3, BEZ_W / 2 + 3, -2, 1, PZ - BEZ_H / 2 - 3, PZ + BEZ_H / 2 + 3), "DIFFERENCE")
    apply_bool(plate, rim, "UNION")
    # loquet en haut
    top = HS + R_OUT - T - GAP
    apply_bool(plate, box("loquet", -8, 8, -3.0, 0.1, top - 16, top - 7), "UNION")
    return plate

# ---------------------------------------------------------------- drapeau
def heart(cx, cy, size, n=80):
    pts = []
    for i in range(n):
        a = 2 * math.pi * i / n
        x = 16 * math.sin(a) ** 3
        y = 13 * math.cos(a) - 5 * math.cos(2 * a) - 2 * math.cos(3 * a) - math.cos(4 * a)
        pts.append((cx + x * size / 34, cy + y * size / 34 + size * 0.05))
    return pts

def make_flag():
    # bras de 12 mm, axe en (0, 0), panneau avec un cœur en haut
    f = box("drapeau", -6, 6, 0, FLAG_ARM, 0, FLAG_T)
    apply_bool(f, cyl("bout", 8, FLAG_T, Matrix.Translation((0, 0, FLAG_T / 2))), "UNION")
    apply_bool(f, box("panneau", -6, 26, FLAG_ARM - 26, FLAG_ARM, 0, FLAG_T), "UNION")
    apply_bool(f, prism("coeur", heart(10, FLAG_ARM - 13, 17), -1, FLAG_T + 1), "DIFFERENCE")
    apply_bool(f, cyl("vis", 2.6, 3 * FLAG_T, Matrix.Translation((0, 0, FLAG_T / 2))), "DIFFERENCE")
    return f

# ---------------------------------------------------------------- export
def export(ob, path, matrix):
    me = ob.data.copy()
    me.transform(matrix)
    tmp = bpy.data.objects.new("export", me)
    bpy.context.collection.objects.link(tmp)
    zs = [v.co.z for v in me.vertices]
    me.transform(Matrix.Translation((0, 0, -min(zs))))
    for o in bpy.context.scene.objects:
        o.select_set(o == tmp)
    bpy.context.view_layer.objects.active = tmp
    bpy.ops.wm.stl_export(filepath=path, export_selected_objects=True, global_scale=1.0, apply_modifiers=True)
    bpy.data.objects.remove(tmp)

def render(objs_colors, path, cam_loc, target):
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_WORKBENCH"
    sc.display.shading.light = "STUDIO"
    sc.display.shading.color_type = "OBJECT"
    sc.display.shading.show_cavity = True
    sc.display.shading.show_shadows = True
    sc.render.resolution_x, sc.render.resolution_y = 1400, 1050
    sc.render.film_transparent = False
    if sc.world is None:
        sc.world = bpy.data.worlds.new("w")
    sc.world.color = (0.30, 0.29, 0.31)
    for ob, col in objs_colors:
        ob.color = col
    camd = bpy.data.cameras.new("cam")
    camd.lens = 60
    camd.clip_start, camd.clip_end = 1, 5000
    cam = bpy.data.objects.new("cam", camd)
    sc.collection.objects.link(cam)
    cam.location = cam_loc
    d = Vector(target) - Vector(cam_loc)
    cam.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()
    sc.camera = cam
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    bpy.data.objects.remove(cam)

def main():
    clear()
    os.makedirs(os.path.join(OUT, "stl"), exist_ok=True)
    os.makedirs(os.path.join(OUT, "apercu"), exist_ok=True)

    body = make_body()
    front = make_front()
    flag = make_flag()
    mtest = make_motor_test()

    report = []
    for ob in (body, front, flag):
        bad, vol, dims = check(ob)
        report.append(f"{ob.name}: {dims[0]:.1f} x {dims[1]:.1f} x {dims[2]:.1f} mm, {vol / 1000:.1f} cm3, aretes non fermees: {bad}")

    # orientation d'impression
    to_bed_back = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, -1, 0, L), (0, 0, 0, 1)))   # arrière sur le plateau
    face_up = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, -1, 0, 0), (0, 0, 0, 1)))      # façade à plat, lettres en haut
    export(body, os.path.join(OUT, "stl", "1_corps.stl"), to_bed_back)
    export(front, os.path.join(OUT, "stl", "2_facade.stl"), face_up)
    export(flag, os.path.join(OUT, "stl", "3_drapeau.stl"), Matrix.Identity(4))
    export(mtest, os.path.join(OUT, "stl", "0_essai_moteur.stl"), Matrix.Identity(4))
    bad, vol, dims = check(mtest)
    report.append(f"essai_moteur: {dims[0]:.1f} x {dims[1]:.1f} x {dims[2]:.1f} mm, aretes non fermees: {bad}")
    bpy.data.objects.remove(mtest)

    # ---- aperçus : pièces montées, imprimante et papier figurés
    printer = box("imprimante", -BEZ_W / 2, BEZ_W / 2, -1.2, 0, PZ - BEZ_H / 2, PZ + BEZ_H / 2)
    pbody = box("imprimante_corps", -CUT_W / 2 + 0.3, CUT_W / 2 - 0.3, 0, PRINTER_DEPTH, PZ - CUT_H / 2 + 0.3, PZ + CUT_H / 2 - 0.3)
    paper = box("papier", -29, 29, -26, -1.2, PZ + BEZ_H / 2 - 7, PZ + BEZ_H / 2 - 6.4)
    # drapeau levé, contre le flanc droit
    # repère du drapeau -> monde : largeur du panneau vers l'arrière, bras vers le haut, épaisseur vers l'extérieur
    to_side = Matrix.Translation((R_OUT + 4.5, FLAG_Y, FLAG_Z)) @ Matrix(((0, 0, 1, 0), (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 0, 1)))
    flag_up = flag.data.copy()
    flag.data.transform(to_side)
    # gris clair métallique
    cols = [(body, (0.80, 0.81, 0.83, 1)), (front, (0.84, 0.85, 0.87, 1)), (flag, (0.80, 0.18, 0.12, 1)),
            (printer, (0.08, 0.08, 0.09, 1)), (pbody, (0.08, 0.08, 0.09, 1)), (paper, (0.97, 0.96, 0.93, 1))]
    render(cols, os.path.join(OUT, "apercu", "avant.png"), (330, -330, 230), (0, L / 2 - 20, 60))
    render(cols, os.path.join(OUT, "apercu", "cote.png"), (420, 40, 150), (0, L / 2, 60))
    render(cols, os.path.join(OUT, "apercu", "face.png"), (0, -560, 75), (0, 0, 65))
    # drapeau baissé : couché vers l'arrière, il ne dépasse pas de la boîte
    flag_up.transform(Matrix.Translation((R_OUT + 4.5, FLAG_Y, FLAG_Z)) @ Matrix.Rotation(-math.pi / 2, 4, "X") @ Matrix(((0, 0, 1, 0), (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 0, 1))))
    flag.data = flag_up
    render(cols, os.path.join(OUT, "apercu", "cote_baisse.png"), (420, 40, 150), (0, L / 2, 60))
    # vue de dessus sans façade pour voir l'intérieur
    front.hide_render = True; printer.hide_render = True; paper.hide_render = True
    render(cols, os.path.join(OUT, "apercu", "interieur.png"), (-240, -260, 300), (0, 40, 40))

    with open(os.path.join(OUT, "rapport.txt"), "w") as fh:
        fh.write("\n".join(report) + "\n")
    print("\n".join(report))

main()
