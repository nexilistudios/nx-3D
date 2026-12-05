"""Generate original low-poly weapon OBJ assets for nx-3D.

The rifles point along +Z, with +Y up. All geometry and materials are authored
here; no downloaded models or textures are used.
"""

from pathlib import Path
import math
import struct
import zlib


MATERIALS = {
    "ak_polymer": (0.075, 0.079, 0.083),
    "ak_metal": (0.105, 0.110, 0.115),
    "ak_edge": (0.180, 0.185, 0.190),
    "ak_shadow": (0.025, 0.027, 0.030),
    "m16_polymer": (0.195, 0.200, 0.205),
    "m16_metal": (0.260, 0.270, 0.275),
    "m16_edge": (0.350, 0.360, 0.360),
    "m16_shadow": (0.080, 0.085, 0.090),
    "glock_body": (0.13, 0.15, 0.16),
    "glock_slide": (0.25, 0.27, 0.28),
    "glock_detail": (0.04, 0.05, 0.06),
    "usp_body": (0.12, 0.14, 0.17),
    "usp_slide": (0.35, 0.37, 0.38),
    "usp_detail": (0.05, 0.06, 0.07),
    "deagle_body": (0.24, 0.25, 0.27),
    "deagle_slide": (0.50, 0.51, 0.53),
    "deagle_detail": (0.08, 0.09, 0.10),
    "mp5_body": (0.12, 0.13, 0.14),
    "mp5_metal": (0.26, 0.27, 0.28),
    "mp5_detail": (0.045, 0.05, 0.055),
    "m60_body": (0.20, 0.22, 0.20),
    "m60_metal": (0.10, 0.11, 0.10),
    "m60_detail": (0.035, 0.040, 0.035),
    "launcher_body": (0.16, 0.20, 0.18),
    "launcher_metal": (0.31, 0.34, 0.32),
    "launcher_dark": (0.045, 0.055, 0.050),
    "awp_stock": (0.16, 0.21, 0.16),
    "awp_metal": (0.12, 0.14, 0.14),
    "awp_scope": (0.035, 0.045, 0.05),
    "shotgun_wood": (0.29, 0.17, 0.09),
    "shotgun_steel": (0.10, 0.12, 0.13),
    "shotgun_rubber": (0.035, 0.038, 0.04),
}


def write_swatch(path, color):
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data)))

    rgb = bytes(round(channel * 255) for channel in color)
    header = b"\x89PNG\r\n\x1a\n"
    header += chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0))
    header += chunk(b"IDAT", zlib.compress(b"\x00" + rgb, 9))
    header += chunk(b"IEND", b"")
    path.write_bytes(header)


class Mesh:
    def __init__(self):
        self.vertices = []
        self.faces = []
        self.parts = []
        self.part = "body"

    def face(self, points, material):
        start = len(self.vertices) + 1
        self.vertices.extend(points)
        for index in range(1, len(points) - 1):
            self.faces.append((material, (start, start + index, start + index + 1)))
            self.parts.append(self.part)

    def box(self, x0, x1, y0, y1, z0, z1, material):
        a = (x0, y0, z0)
        b = (x1, y0, z0)
        c = (x1, y1, z0)
        d = (x0, y1, z0)
        e = (x0, y0, z1)
        f = (x1, y0, z1)
        g = (x1, y1, z1)
        h = (x0, y1, z1)
        for quad in ((a, d, c, b), (e, f, g, h), (a, b, f, e),
                     (d, h, g, c), (a, e, h, d), (b, c, g, f)):
            self.face(quad, material)

    def silhouette(self, points, half_width, material):
        """Extrude a polygon of (z, y) points across the rifle's width."""
        left = [(-half_width, y, z) for z, y in points]
        right = [(half_width, y, z) for z, y in points]
        self.face(list(reversed(left)), material)
        self.face(right, material)
        for index in range(len(points)):
            next_index = (index + 1) % len(points)
            self.face((left[index], left[next_index],
                       right[next_index], right[index]), material)

    def cylinder_z(self, z0, z1, radius, y=0, material="ak_metal", sides=10):
        near = [(radius * math.cos(2 * math.pi * i / sides),
                 y + radius * math.sin(2 * math.pi * i / sides), z0)
                for i in range(sides)]
        far = [(x, yy, z1) for x, yy, _ in near]
        self.face(list(reversed(near)), material)
        self.face(far, material)
        for i in range(sides):
            j = (i + 1) % sides
            self.face((near[i], near[j], far[j], far[i]), material)

    def write(self, name, directory):
        for part in (None, "body", "magazine", "bolt"):
            obj = [f"# Original procedural low-poly {name} model", f"mtllib {name}.mtl"]
            obj.extend(f"v {x:.5f} {y:.5f} {z:.5f}" for x, y, z in self.vertices)
            material = None
            for (face_material, indices), face_part in zip(self.faces, self.parts):
                if part is not None and face_part != part:
                    continue
                if face_material != material:
                    material = face_material
                    obj.append(f"usemtl {material}")
                obj.append("f " + " ".join(map(str, indices)))
            suffix = "" if part is None else f"_{part}"
            (directory / f"{name}{suffix}.obj").write_text("\n".join(obj) + "\n")
        mtl = ["# Original material palette with 1-pixel diffuse swatches"]
        for material_name in sorted({face[0] for face in self.faces}):
            r, g, b = MATERIALS[material_name]
            mtl.extend((f"newmtl {material_name}",
                        f"Ka {r * 0.45:.3f} {g * 0.45:.3f} {b * 0.45:.3f}",
                        f"Kd {r:.3f} {g:.3f} {b:.3f}",
                        f"map_Kd {material_name}.png",
                        "Ks 0.18 0.18 0.18", "Ns 32", "illum 2", ""))
            write_swatch(directory / f"{material_name}.png", (r, g, b))
        (directory / f"{name}.mtl").write_text("\n".join(mtl))


def ak47():
    gun = Mesh()
    gun.box(-.125, .125, -.115, .135, -.37, .48, "ak_metal")
    gun.box(-.117, .117, .136, .172, -.31, .40, "ak_edge")
    gun.box(-.131, -.119, -.05, .07, -.25, .32, "ak_shadow")
    gun.box(.119, .132, -.05, .06, -.25, .32, "ak_edge")
    gun.silhouette([(-.36, .08), (-.55, .035), (-1.17, -.12),
                    (-1.17, -.32), (-.99, -.30), (-.40, -.17)],
                   .098, "ak_polymer")
    gun.box(-.11, .11, -.34, -.12, -1.23, -1.15, "ak_shadow")
    gun.silhouette([(-.30, -.11), (-.48, -.12), (-.62, -.58),
                    (-.45, -.63), (-.24, -.30)], .071, "ak_polymer")
    gun.part = "magazine"
    gun.silhouette([(-.02, -.11), (.15, -.13), (.20, -.43),
                    (.28, -.72), (.48, -.75), (.50, -.91),
                    (.26, -.88), (.03, -.58)], .087, "ak_metal")
    gun.part = "body"
    gun.box(-.092, .092, -.54, -.52, .16, .31, "ak_edge")
    gun.silhouette([(.42, .13), (.48, .17), (1.12, .12),
                    (1.17, -.04), (.51, -.06)], .109, "ak_polymer")
    gun.box(-.085, .085, .14, .18, .50, 1.10, "ak_edge")
    gun.cylinder_z(.45, 1.16, .043, .19, "ak_metal", 8)
    gun.cylinder_z(1.08, 1.83, .037, .015, "ak_metal", 10)
    gun.cylinder_z(1.77, 1.93, .056, .015, "ak_shadow", 8)
    gun.box(-.069, .069, -.045, .079, 1.12, 1.23, "ak_metal")
    gun.box(-.047, .047, .075, .175, 1.21, 1.26, "ak_shadow")
    gun.box(-.075, .075, .17, .225, -.31, -.23, "ak_shadow")
    # The charging handle rides the bolt carrier on the right side.
    gun.part = "bolt"
    gun.box(.125, .17, .035, .075, .06, .30, "ak_metal")
    gun.box(.17, .23, .03, .085, .06, .12, "ak_edge")
    gun.part = "body"
    gun.box(-.018, .018, .22, .29, -.29, -.27, "ak_edge")
    for z in (.58, .72, .86, 1.00):
        gun.box(-.111, -.103, -.005, .083, z, z + .025, "ak_shadow")
        gun.box(.103, .111, -.005, .083, z, z + .025, "ak_shadow")
    return gun


def m16():
    gun = Mesh()
    gun.box(-.117, .117, -.12, .13, -.35, .43, "m16_metal")
    gun.silhouette([(-.37, .08), (-.59, .07), (-.76, -.01),
                    (-1.11, -.02), (-1.15, -.21), (-.74, -.22),
                    (-.54, -.14), (-.37, -.14)], .080, "m16_polymer")
    gun.box(-.105, .105, -.25, -.04, -1.19, -1.09, "m16_shadow")
    gun.cylinder_z(-.78, -.36, .048, .025, "m16_metal", 10)
    gun.silhouette([(-.31, -.12), (-.46, -.14), (-.61, -.57),
                    (-.44, -.60), (-.22, -.28)], .071, "m16_polymer")
    gun.part = "magazine"
    gun.silhouette([(.04, -.12), (.19, -.13), (.20, -.73),
                    (.36, -.74), (.34, -.12)], .078, "m16_metal")
    gun.part = "body"
    gun.box(-.090, .090, -.75, -.70, .17, .37, "m16_shadow")
    gun.silhouette([(.39, .14), (.48, .15), (1.20, .085),
                    (1.20, -.10), (.46, -.10)], .093, "m16_polymer")
    gun.cylinder_z(.44, 1.33, .045, .015, "m16_metal", 8)
    gun.cylinder_z(1.27, 1.91, .033, .015, "m16_metal", 10)
    gun.cylinder_z(1.87, 2.00, .058, .015, "m16_shadow", 8)
    gun.box(-.088, .088, .135, .169, -.34, .39, "m16_edge")
    # T-shaped charging handle at the rear of the upper receiver.
    gun.part = "bolt"
    gun.box(-.025, .025, .17, .205, -.42, -.18, "m16_metal")
    gun.box(-.085, .085, .17, .215, -.45, -.40, "m16_shadow")
    gun.part = "body"
    gun.box(-.073, .073, .26, .304, -.17, .29, "m16_metal")
    gun.box(-.073, -.052, .17, .303, -.17, -.08, "m16_metal")
    gun.box(.052, .073, .17, .303, -.17, -.08, "m16_metal")
    gun.box(-.073, -.052, .17, .303, .20, .29, "m16_metal")
    gun.box(.052, .073, .17, .303, .20, .29, "m16_metal")
    gun.box(-.080, .080, -.06, .09, 1.31, 1.41, "m16_metal")
    gun.box(-.018, .018, .09, .33, 1.34, 1.38, "m16_shadow")
    gun.box(-.084, .084, .30, .33, 1.34, 1.40, "m16_edge")
    for z in (.59, .75, .91, 1.07):
        gun.box(-.096, -.088, -.055, .085, z, z + .018, "m16_shadow")
        gun.box(.088, .096, -.055, .085, z, z + .018, "m16_shadow")
    return gun


def pistol(name):
    gun = Mesh()
    body, slide, detail = (f"{name}_body", f"{name}_slide", f"{name}_detail")
    heavy = name == "deagle"
    width = .14 if heavy else .11
    front = .91 if heavy else .72
    gun.box(-width, width, -.08, .16, -.40, front, body)
    # The slide and its sights recoil as one part.
    gun.part = "bolt"
    gun.box(-width * 1.06, width * 1.06, .09, .25, -.42, front, slide)
    gun.box(-.025, .025, .24, .30, -.32, -.28, detail)
    gun.box(-.026, .026, .24, .31, front - .08, front - .04, detail)
    if heavy:
        gun.box(-width, width, .20, .29, -.32, front - .08, slide)
    gun.part = "body"
    gun.part = "magazine"
    gun.box(-.078, .078, -.68, -.05, -.20, .12, body)
    gun.box(-.084, .084, -.70, -.64, -.23, .15, detail)
    gun.part = "body"
    gun.box(-.025, .025, -.37, -.15, .22, .25, detail)
    gun.box(-.077, .077, -.11, -.06, .13, .40, detail)
    gun.cylinder_z(front - .05, front + .17, .042 if heavy else .035,
                   .055, slide, 8)
    if name == "usp":
        gun.cylinder_z(front + .10, front + .48, .061, .055, detail, 10)
    return gun


def mp5():
    gun = Mesh()
    gun.box(-.12, .12, -.13, .14, -.45, .54, "mp5_metal")
    gun.box(-.15, .15, -.10, .04, .49, 1.17, "mp5_body")
    gun.box(-.075, .075, -.20, -.13, -1.12, -.43, "mp5_metal")
    gun.box(-.14, .14, -.37, -.15, -1.19, -1.08, "mp5_body")
    gun.box(-.08, .08, -.63, -.12, -.28, .02, "mp5_body")
    gun.part = "magazine"
    gun.box(-.06, .06, -.67, -.21, .24, .41, "mp5_detail")
    gun.box(-.10, .10, -.72, -.65, .22, .43, "mp5_metal")
    gun.part = "body"
    gun.cylinder_z(.56, 1.56, .048, .025, "mp5_metal", 10)
    gun.cylinder_z(1.47, 1.67, .065, .025, "mp5_detail", 8)
    gun.box(-.085, .085, .14, .19, -.29, .34, "mp5_detail")
    gun.box(-.023, .023, .17, .31, 1.10, 1.14, "mp5_metal")
    # Cocking lever on the left of the tube above the barrel.
    gun.part = "bolt"
    gun.box(-.21, -.15, -.02, .03, .92, 1.00, "mp5_metal")
    gun.part = "body"
    for z in (.61, .77, .93, 1.09):
        gun.box(-.156, -.148, -.07, .02, z, z + .025, "mp5_detail")
        gun.box(.148, .156, -.07, .02, z, z + .025, "mp5_detail")
    return gun


def m60():
    gun = Mesh()
    # Broad receiver, fixed stock, and long barrel distinguish the belt-fed LMG.
    gun.box(-.17, .17, -.15, .15, -.49, .62, "m60_metal")
    gun.box(-.18, .18, .15, .20, -.43, .43, "m60_body")
    gun.silhouette([(-.47, .09), (-.72, .11), (-1.32, .03),
                    (-1.36, -.24), (-.78, -.25), (-.46, -.12)],
                   .12, "m60_body")
    gun.box(-.13, .13, -.28, -.10, -1.37, -1.26, "m60_detail")
    gun.silhouette([(-.28, -.13), (-.45, -.16), (-.59, -.68),
                    (-.37, -.70), (-.18, -.29)], .09, "m60_body")
    gun.box(-.04, .04, -.34, -.18, .00, .15, "m60_detail")
    gun.part = "bolt"
    gun.box(.17, .25, -.06, .00, .20, .30, "m60_metal")
    gun.part = "body"
    # The ammunition box is the removable reload part.
    gun.part = "magazine"
    gun.box(-.40, -.14, -.64, -.15, -.15, .46, "m60_body")
    gun.box(-.41, -.13, -.67, -.61, -.17, .48, "m60_metal")
    for z in (-.09, .04, .17, .30):
        gun.box(-.42, -.40, -.60, -.19, z, z + .025, "m60_detail")
    gun.part = "body"
    gun.box(-.21, .21, -.10, .05, .53, 1.29, "m60_body")
    gun.cylinder_z(.54, 1.35, .09, -.02, "m60_metal", 12)
    gun.cylinder_z(1.32, 2.20, .05, -.02, "m60_metal", 12)
    gun.cylinder_z(2.14, 2.29, .075, -.02, "m60_detail", 10)
    gun.box(-.025, .025, .04, .26, 2.05, 2.10, "m60_metal")
    gun.box(-.14, .14, .22, .27, -.24, .45, "m60_metal")
    gun.box(-.15, -.11, .14, .25, -.26, .48, "m60_detail")
    gun.box(.11, .15, .14, .25, -.26, .48, "m60_detail")
    gun.box(-.19, .19, .17, .22, 1.17, 1.22, "m60_metal")
    # Folding bipod under the barrel.
    for side in (-1, 1):
        x = side * .17
        gun.box(x - .018, x + .018, -.59, -.12, 1.25, 1.31, "m60_metal")
        gun.box(x - .09, x + .09, -.61, -.57, 1.23, 1.34, "m60_detail")
    for z in (.65, .81, .97, 1.13):
        gun.box(-.225, -.215, -.04, .04, z, z + .025, "m60_detail")
        gun.box(.215, .225, -.04, .04, z, z + .025, "m60_detail")
    return gun


def launcher():
    gun = Mesh()
    gun.box(-.13, .13, -.14, .15, -.48, .47, "launcher_body")
    gun.box(-.10, .10, -.12, .10, -.98, -.45, "launcher_metal")
    gun.box(-.18, .18, -.33, -.12, -1.02, -.85, "launcher_body")
    gun.silhouette([(-.38, -.12), (-.55, -.14), (-.70, -.64),
                    (-.49, -.68), (-.30, -.27)], .09, "launcher_dark")
    gun.part = "magazine"
    gun.box(-.13, .13, -.47, -.13, .12, .38, "launcher_metal")
    gun.box(-.14, .14, -.48, -.43, .11, .39, "launcher_dark")
    gun.part = "body"
    gun.cylinder_z(.42, 1.65, .15, .02, "launcher_metal", 16)
    gun.cylinder_z(1.63, 1.77, .18, .02, "launcher_dark", 16)
    gun.cylinder_z(1.75, 1.79, .105, .02, "launcher_body", 16)
    gun.box(-.19, .19, -.16, -.11, .58, 1.32, "launcher_body")
    gun.box(-.06, .06, .17, .25, -.24, .20, "launcher_dark")
    gun.box(-.022, .022, .24, .35, 1.43, 1.48, "launcher_metal")
    # Breech latch, worked after every shot and reload.
    gun.part = "bolt"
    gun.box(.13, .19, .00, .07, .22, .36, "launcher_dark")
    gun.part = "body"
    return gun


def awp():
    gun = Mesh()
    # Long bolt-action receiver, thumbhole stock, scope, and heavy barrel.
    gun.box(-.15, .15, -.16, .13, -.48, .55, "awp_metal")
    gun.silhouette([(-.42, .08), (-.72, .10), (-1.38, -.03),
                    (-1.45, -.31), (-.95, -.30), (-.65, -.19),
                    (-.43, -.17)], .12, "awp_stock")
    gun.box(-.17, .17, -.34, -.26, -1.47, -1.39, "awp_scope")
    gun.silhouette([(-.33, -.14), (-.54, -.17), (-.68, -.61),
                    (-.45, -.65), (-.24, -.25)], .08, "awp_stock")
    gun.part = "magazine"
    gun.box(-.105, .105, -.46, -.13, -.04, .20, "awp_metal")
    gun.box(-.11, .11, -.50, -.44, -.05, .21, "awp_scope")
    gun.part = "body"
    gun.box(-.15, .15, -.13, .09, .50, 1.53, "awp_stock")
    gun.cylinder_z(1.37, 2.64, .052, -.015, "awp_metal", 12)
    gun.cylinder_z(2.57, 2.69, .078, -.015, "awp_scope", 12)
    gun.box(-.075, .075, .10, .22, -.26, .72, "awp_metal")
    gun.cylinder_z(-.53, .86, .115, .31, "awp_scope", 12)
    gun.cylinder_z(.80, .89, .14, .31, "awp_metal", 12)
    gun.cylinder_z(-.58, -.49, .14, .31, "awp_metal", 12)
    gun.part = "bolt"
    gun.box(.12, .23, .02, .10, -.10, .28, "awp_metal")
    gun.box(.21, .29, .05, .12, -.16, -.09, "awp_scope")
    gun.part = "body"
    for z in (.71, .91, 1.11, 1.31):
        gun.box(-.17, -.155, -.055, .025, z, z + .025, "awp_metal")
        gun.box(.155, .17, -.055, .025, z, z + .025, "awp_metal")
    return gun


def shotgun():
    gun = Mesh()
    # M870-style pump shotgun: wooden butt and fore-end, steel receiver,
    # long smoothbore barrel, and a parallel tubular magazine.
    gun.box(-.16, .16, -.14, .13, -.48, .47, "shotgun_steel")
    gun.silhouette([(-.42, .08), (-.75, .10), (-1.38, -.03),
                    (-1.46, -.28), (-.85, -.28), (-.43, -.15)],
                   .12, "shotgun_wood")
    gun.box(-.17, .17, -.29, -.23, -1.48, -1.42, "shotgun_rubber")
    gun.silhouette([(-.28, -.13), (-.48, -.16), (-.61, -.59),
                    (-.43, -.64), (-.20, -.29)], .08, "shotgun_wood")
    gun.box(-.035, .035, -.34, -.19, -.04, .06, "shotgun_rubber")
    gun.box(-.18, .18, -.12, .13, .39, .76, "shotgun_steel")
    gun.cylinder_z(.55, 2.45, .083, .025, "shotgun_steel", 14)
    gun.cylinder_z(2.40, 2.51, .092, .025, "shotgun_rubber", 14)
    gun.cylinder_z(.56, 1.77, .067, -.17, "shotgun_steel", 12)
    gun.box(-.028, .028, .115, .145, .73, 2.35, "shotgun_steel")
    gun.box(-.026, .026, .145, .23, 2.32, 2.37, "shotgun_steel")
    # The pump fore-end works the action after every shot.
    gun.part = "bolt"
    gun.box(-.17, .17, -.26, -.085, .75, 1.54, "shotgun_wood")
    for z in (.84, .98, 1.12, 1.26, 1.40):
        gun.box(-.178, -.17, -.23, -.12, z, z + .035, "shotgun_rubber")
        gun.box(.17, .178, -.23, -.12, z, z + .035, "shotgun_rubber")
    # A shell pushed into the loading port under the receiver on reload.
    gun.part = "magazine"
    gun.cylinder_z(.05, .30, .045, -.19, "shotgun_rubber", 8)
    gun.cylinder_z(.00, .05, .05, -.19, "shotgun_steel", 8)
    return gun


def main():
    output = Path(__file__).resolve().parent
    ak47().write("ak47", output)
    m16().write("m16", output)
    for name in ("glock", "usp", "deagle"):
        pistol(name).write(name, output)
    mp5().write("mp5", output)
    m60().write("m60", output)
    awp().write("awp", output)
    shotgun().write("shotgun", output)
    launcher().write("launcher", output)


if __name__ == "__main__":
    main()
