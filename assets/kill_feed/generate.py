"""Render HUD icons from the game's OBJ files. Requires Pillow."""

from pathlib import Path
import math

from PIL import Image, ImageDraw


OUTPUT = Path(__file__).resolve().parent
ASSETS = OUTPUT.parent
SUPERSAMPLE = 4


def project_model(name, model, project, size):
    vertices = []
    faces = []
    material = ""
    materials = {}
    for line in model.read_text().splitlines():
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "mtllib":
            for definition in (model.parent / parts[1]).read_text().splitlines():
                fields = definition.split()
                if fields and fields[0] == "newmtl":
                    key = fields[1]
                elif fields and fields[0] == "Kd":
                    materials[key] = sum(map(float, fields[1:4])) / 3
        elif parts[0] == "v":
            vertices.append(project(*map(float, parts[1:4])))
        elif parts[0] == "usemtl":
            material = parts[1]
        elif parts[0] == "f":
            face = [vertices[int(field.split("/")[0]) - 1] for field in parts[1:]]
            depth = sum(point[2] for point in face) / len(face)
            faces.append((depth, material, face))

    width, height = (value * SUPERSAMPLE for value in size)
    min_x, max_x = min(v[0] for v in vertices), max(v[0] for v in vertices)
    min_y, max_y = min(v[1] for v in vertices), max(v[1] for v in vertices)
    scale = min((width - 4 * SUPERSAMPLE) / (max_x - min_x),
                (height - 4 * SUPERSAMPLE) / (max_y - min_y))
    center_x = (min_x + max_x) * 0.5
    center_y = (min_y + max_y) * 0.5
    image = Image.new("RGBA", (width, height))
    draw = ImageDraw.Draw(image)
    for _, material, face in sorted(faces, key=lambda face: face[0]):
        points = [(width * 0.5 + (x - center_x) * scale,
                   height * 0.5 - (y - center_y) * scale) for x, y, _ in face]
        area = sum(x1 * y2 - y1 * x2 for (x1, y1), (x2, y2) in zip(points, points[1:] + points[:1]))
        if abs(area) < 1:
            continue
        shade = 196 + round(59 * math.sqrt(min(1.0, materials.get(material, 0.3))))
        draw.polygon(points, fill=(shade, shade, min(255, shade + 5), 255))
    save(image, name, size)


def save(image, name, size):
    image.resize(size, Image.Resampling.LANCZOS).save(OUTPUT / f"{name}.png", optimize=True)


def draw_symbol(name, size, polygon, cutouts=()):
    image = Image.new("RGBA", tuple(value * SUPERSAMPLE for value in size))
    draw = ImageDraw.Draw(image)
    draw.polygon([(x * SUPERSAMPLE, y * SUPERSAMPLE) for x, y in polygon],
                 fill=(244, 244, 249, 255))
    for cutout in cutouts:
        draw.polygon([(x * SUPERSAMPLE, y * SUPERSAMPLE) for x, y in cutout], fill=(0, 0, 0, 0))
    save(image, name, size)


def main():
    for weapon in ("ak47", "m16", "glock", "usp", "deagle", "mp5", "m60", "awp", "shotgun", "launcher"):
        size = (64, 42) if weapon in ("glock", "usp", "deagle") else (132, 44)
        project_model(weapon, ASSETS / "weapons" / f"{weapon}.obj", lambda x, y, z: (z, y, x), size)
    project_model("bomb", ASSETS / "bomb/c4.obj", lambda x, y, z: (z, -x, y), (58, 44))
    draw_symbol("knife", (88, 40), [(6, 27), (32, 22), (31, 17), (37, 16), (39, 19),
                                    (82, 9), (70, 19), (41, 28), (42, 31), (36, 33),
                                    (34, 29), (9, 34)])
    draw_symbol("grenade", (40, 42), [(10, 12), (13, 9), (15, 9), (15, 4), (23, 4), (29, 8),
                                      (34, 20), (31, 21), (26, 13), (31, 24), (30, 34),
                                      (25, 38), (12, 38), (7, 33), (6, 25)])
    draw_symbol("headshot", (36, 36), [(6, 16), (8, 8), (14, 4), (23, 4), (29, 8), (30, 13),
                                       (34, 18), (30, 20), (30, 27), (24, 27), (24, 32),
                                       (10, 32), (11, 25), (7, 22)],
                [[(17, 8), (20, 8), (20, 13), (25, 13), (25, 16), (20, 16),
                  (20, 21), (17, 21), (17, 16), (12, 16), (12, 13), (17, 13)]])
    draw_symbol("fall", (36, 36), [(15, 4), (21, 4), (21, 20), (30, 20), (18, 33), (6, 20), (15, 20)])


if __name__ == "__main__":
    main()
