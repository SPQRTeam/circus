#!/usr/bin/env python3
"""Import a Gazebo Fuel model into circus' object format.

An object is a directory holding a `model.yaml` plus the files it references:

    <out>/<name>/
        model.yaml            visual and collision description, source and license
        visual/*.obj          visual meshes, one per material (MuJoCo gives a mesh geom one material)
        textures/*.png        diffuse textures (MuJoCo loads PNG)
        collision/*.obj       collision pieces; MuJoCo collides with the convex hull of each piece

Visual and collision geometry are kept separate, as in SDF: visuals are textured meshes that do not
collide, collisions are primitives or convex pieces. A collision mesh is split into its connected
components, so a Fuel `_Col` mesh made of boxes (table top, legs, ...) becomes one convex piece per
box instead of a single convex hull that would fill the space under the table.

Only the Python standard library is needed. ffmpeg, if installed, converts non-PNG textures and
downscales big ones. COLLADA (.dae) meshes are not supported: convert them to OBJ first.

Usage:
    import_fuel_model.py OpenRobotics/TVStand --name tv_stand --out <framework>/src/app/sim/objects
    import_fuel_model.py https://app.gazebosim.org/OpenRobotics/fuel/models/TVStand --name tv_stand
"""

import argparse
import io
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
import zipfile

FUEL_API = "https://fuel.gazebosim.org/1.0"


# --------------------------------------------------------------------------- poses


def rpy_to_matrix(r, p, y):
    """SDF/ROS roll-pitch-yaw: R = Rz(y) Ry(p) Rx(r)."""
    cr, sr, cp, sp, cy, sy = math.cos(r), math.sin(r), math.cos(p), math.sin(p), math.cos(y), math.sin(y)
    return [
        [cy * cp, cy * sp * sr - sy * cr, cy * sp * cr + sy * sr],
        [sy * cp, sy * sp * sr + cy * cr, sy * sp * cr - cy * sr],
        [-sp, cp * sr, cp * cr],
    ]


def matrix_to_rpy(m):
    pitch = math.asin(max(-1.0, min(1.0, -m[2][0])))
    if abs(math.cos(pitch)) > 1e-9:
        roll = math.atan2(m[2][1], m[2][2])
        yaw = math.atan2(m[1][0], m[0][0])
    else:  # gimbal lock
        roll = math.atan2(-m[1][2], m[1][1])
        yaw = 0.0
    return [roll, pitch, yaw]


def matmul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]


def compose(parent, child):
    """Pose (xyz, rpy) of `child` expressed in the frame `parent` is expressed in."""
    rp = rpy_to_matrix(*parent[3:])
    pos = [parent[i] + sum(rp[i][k] * child[k] for k in range(3)) for i in range(3)]
    return pos + matrix_to_rpy(matmul(rp, rpy_to_matrix(*child[3:])))


def parse_pose(element):
    if element is None or not (element.text or "").strip():
        return [0.0] * 6
    values = [float(v) for v in element.text.split()]
    if len(values) != 6:
        raise ValueError(f"unsupported pose '{element.text}'")
    if element.get("degrees") == "true":
        values[3:] = [math.radians(v) for v in values[3:]]
    return values


# --------------------------------------------------------------------------- OBJ / MTL


class Obj:
    """Minimal Wavefront OBJ: positions, texcoords, normals and faces grouped by material."""

    def __init__(self, path):
        self.path = path
        self.v, self.vt, self.vn = [], [], []
        self.faces = []  # (material, [(vi, ti, ni), ...]) with 0-based indices, -1 when missing
        self.mtllibs = []
        material = None
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                parts = line.split()
                if not parts:
                    continue
                key = parts[0]
                if key == "v":
                    self.v.append(tuple(float(x) for x in parts[1:4]))
                elif key == "vt":
                    self.vt.append(tuple(float(x) for x in parts[1:3]))
                elif key == "vn":
                    self.vn.append(tuple(float(x) for x in parts[1:4]))
                elif key == "f":
                    self.faces.append((material, [self._corner(c) for c in parts[1:]]))
                elif key == "usemtl":
                    material = " ".join(parts[1:])
                elif key == "mtllib":
                    self.mtllibs.append(line.split(None, 1)[1].strip())

    def _corner(self, token):
        idx = token.split("/")

        def resolve(i, n):
            if i >= len(idx) or idx[i] == "":
                return -1
            k = int(idx[i])
            return k - 1 if k > 0 else n + k

        return (resolve(0, len(self.v)), resolve(1, len(self.vt)), resolve(2, len(self.vn)))

    def write(self, path, faces, with_uv_normals=True):
        """Writes the given faces to a new OBJ, keeping only the vertices they use."""
        vmap, tmap, nmap = {}, {}, {}
        out_v, out_t, out_n, out_f = [], [], [], []

        def remap(i, table, src, out):
            if i < 0:
                return 0
            if i not in table:
                table[i] = len(out) + 1
                out.append(src[i])
            return table[i]

        for corners in faces:
            tokens = []
            for vi, ti, ni in corners:
                v = remap(vi, vmap, self.v, out_v)
                t = remap(ti, tmap, self.vt, out_t) if with_uv_normals else 0
                n = remap(ni, nmap, self.vn, out_n) if with_uv_normals else 0
                tokens.append(f"{v}/{t or ''}/{n or ''}".rstrip("/") if (t or n) else str(v))
            out_f.append("f " + " ".join(tokens))
        with open(path, "w") as f:
            f.write(f"# from {os.path.basename(self.path)}\n")
            f.writelines(f"v {x:.6g} {y:.6g} {z:.6g}\n" for x, y, z in out_v)
            f.writelines(f"vt {u:.6g} {v:.6g}\n" for u, v in out_t)
            f.writelines(f"vn {x:.6g} {y:.6g} {z:.6g}\n" for x, y, z in out_n)
            f.write("\n".join(out_f) + "\n")


def parse_mtl(path):
    materials, current = {}, None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "newmtl":
                current = materials.setdefault(" ".join(parts[1:]), {})
            elif current is None:
                continue
            elif parts[0] == "Kd":
                current["Kd"] = [float(x) for x in parts[1:4]]
            elif parts[0] == "d":
                current["d"] = float(parts[1])
            elif parts[0] == "map_Kd":
                current["map_Kd"] = parts[-1]  # options (-s, -o, ...) come before the file name
    return materials


def connected_components(obj, faces):
    """Splits faces into groups sharing vertices, welding vertices that sit at the same position."""
    weld = {}
    vid = [weld.setdefault(tuple(round(c, 5) for c in p), len(weld)) for p in obj.v]
    parent = list(range(len(weld)))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    for corners in faces:
        roots = [find(vid[c[0]]) for c in corners]
        for r in roots[1:]:
            parent[find(r)] = find(roots[0])
    groups = {}
    for corners in faces:
        groups.setdefault(find(vid[corners[0][0]]), []).append(corners)
    return list(groups.values())


# --------------------------------------------------------------------------- COLLADA


def _strip_ns(root):
    for el in root.iter():
        if isinstance(el.tag, str) and "}" in el.tag:
            el.tag = el.tag.split("}", 1)[1]
    return root


def _mat_identity():
    return [[1.0 if i == j else 0.0 for j in range(4)] for i in range(4)]


def _mat_mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]


def _node_transform(node):
    """Local transform of a COLLADA node: its transform elements applied in document order."""
    m = _mat_identity()
    for el in node:
        values = [float(v) for v in (el.text or "").split()]
        if el.tag == "matrix":
            t = [values[i * 4:(i + 1) * 4] for i in range(4)]
        elif el.tag == "translate":
            t = _mat_identity()
            for i in range(3):
                t[i][3] = values[i]
        elif el.tag == "scale":
            t = _mat_identity()
            for i in range(3):
                t[i][i] = values[i]
        elif el.tag == "rotate":
            x, y, z, angle = values
            n = math.sqrt(x * x + y * y + z * z) or 1.0
            x, y, z = x / n, y / n, z / n
            c, s = math.cos(math.radians(angle)), math.sin(math.radians(angle))
            r = [
                [c + x * x * (1 - c), x * y * (1 - c) - z * s, x * z * (1 - c) + y * s],
                [y * x * (1 - c) + z * s, c + y * y * (1 - c), y * z * (1 - c) - x * s],
                [z * x * (1 - c) - y * s, z * y * (1 - c) + x * s, c + z * z * (1 - c)],
            ]
            t = [r[0] + [0.0], r[1] + [0.0], r[2] + [0.0], [0.0, 0.0, 0.0, 1.0]]
        else:
            continue
        m = _mat_mul(m, t)
    return m


def dae_to_obj(dae_path, obj_path):
    """Bakes the visual scene of a COLLADA file (static triangle meshes) into an OBJ + MTL.

    Applies node transforms and the asset unit (output in meters), and keeps one
    material per COLLADA material, with its diffuse texture or colour. Skinned or animated parts are
    taken in their bind pose.
    """
    root = _strip_ns(ET.parse(dae_path).getroot())
    unit = float(root.find("asset/unit").get("meter", "1")) if root.find("asset/unit") is not None else 1.0
    # up_axis is ignored on purpose, as Gazebo does: Fuel models are authored against Gazebo, and many
    # declare Y_UP while their vertices are already Z-up (their STL collisions only match this way).
    base = [[unit, 0, 0, 0], [0, unit, 0, 0], [0, 0, unit, 0], [0, 0, 0, 1]]

    ids = {}
    for el in root.iter():  # ids are not always unique (a node may reuse its scene's id): first one wins
        if el.get("id"):
            ids.setdefault(el.get("id"), el)

    def ref(url):
        return ids.get((url or "").lstrip("#"))

    def floats(source_el):
        arr = source_el.find("float_array")
        acc = source_el.find("technique_common/accessor")
        stride = int(acc.get("stride", "1")) if acc is not None else 1
        values = [float(v) for v in (arr.text or "").split()]
        return [values[i:i + stride] for i in range(0, len(values) - stride + 1, stride)]

    def material_props(material_id):
        """material id -> (diffuse image path or None, rgba)."""
        material = ids.get(material_id)
        effect = ref(material.find("instance_effect").get("url")) if material is not None else None
        if effect is None:
            return None, [0.7, 0.7, 0.7, 1.0]
        params = {p.get("sid"): p for p in effect.iter("newparam")}
        diffuse = None
        for tech in ("phong", "lambert", "blinn", "constant"):
            diffuse = effect.find(f".//technique/{tech}/diffuse")
            if diffuse is not None:
                break
        if diffuse is None:
            return None, [0.7, 0.7, 0.7, 1.0]
        tex = diffuse.find("texture")
        if tex is not None:
            image_id = tex.get("texture")
            sampler = params.get(image_id)
            if sampler is not None and sampler.find("sampler2D/source") is not None:
                surface = params.get(sampler.findtext("sampler2D/source"))
                if surface is not None:
                    image_id = surface.findtext("surface/init_from")
            elif sampler is not None and sampler.find("sampler2D/instance_image") is not None:
                image_id = sampler.find("sampler2D/instance_image").get("url").lstrip("#")
            image = ids.get(image_id)
            if image is not None:
                path = (image.findtext("init_from/ref") or image.findtext("init_from") or "").strip()
                return urllib.parse.unquote(path.replace("file://", "")), [1.0, 1.0, 1.0, 1.0]
        color = diffuse.findtext("color")
        rgba = [float(v) for v in color.split()] if color else [0.7, 0.7, 0.7, 1.0]
        return None, (rgba + [1.0])[:4]

    out_v, out_t, out_n, groups = [], [], [], {}

    def emit_geometry(geometry, matrix, bindings):
        mesh = geometry.find("mesh")
        if mesh is None:
            return
        normal_m = [row[:3] for row in matrix[:3]]
        for prim in mesh:
            if prim.tag not in ("triangles", "polylist", "polygons"):
                continue
            inputs, stride = {}, 0
            for inp in prim.findall("input"):
                offset = int(inp.get("offset"))
                stride = max(stride, offset + 1)
                semantic, src = inp.get("semantic"), ref(inp.get("source"))
                if semantic == "VERTEX":
                    for vin in src.findall("input"):
                        if vin.get("semantic") in ("POSITION", "NORMAL", "TEXCOORD"):
                            inputs.setdefault(vin.get("semantic"), (offset, floats(ref(vin.get("source")))))
                elif semantic in ("NORMAL", "TEXCOORD") and semantic not in inputs:
                    inputs[semantic] = (offset, floats(src))
            if "POSITION" not in inputs:
                continue
            if prim.tag == "polygons":
                polys = [[int(x) for x in p.text.split()] for p in prim.findall("p")]
            else:
                flat = [int(x) for x in (prim.findtext("p") or "").split()]
                counts = [int(c) for c in prim.findtext("vcount").split()] if prim.tag == "polylist" else [3] * (len(flat) // (3 * stride))
                polys, at = [], 0
                for c in counts:
                    polys.append(flat[at:at + c * stride])
                    at += c * stride
            material = bindings.get(prim.get("material"), prim.get("material"))
            group = groups.setdefault(material, [])
            for poly in polys:
                corners = []
                for k in range(len(poly) // stride):
                    idx = poly[k * stride:(k + 1) * stride]
                    po, pdata = inputs["POSITION"]
                    p = pdata[idx[po]]
                    out_v.append([sum(matrix[i][j] * p[j] for j in range(3)) + matrix[i][3] for i in range(3)])
                    t = n = 0
                    if "TEXCOORD" in inputs:
                        to, tdata = inputs["TEXCOORD"]
                        out_t.append(tdata[idx[to]][:2])
                        t = len(out_t)
                    if "NORMAL" in inputs:
                        no, ndata = inputs["NORMAL"]
                        q = ndata[idx[no]]
                        v = [sum(normal_m[i][j] * q[j] for j in range(3)) for i in range(3)]
                        length = math.sqrt(sum(c * c for c in v)) or 1.0
                        out_n.append([c / length for c in v])
                        n = len(out_n)
                    corners.append((len(out_v), t, n))
                for k in range(1, len(corners) - 1):  # fan triangulation
                    group.append((corners[0], corners[k], corners[k + 1]))

    def walk(node, matrix):
        matrix = _mat_mul(matrix, _node_transform(node))
        for inst in list(node.findall("instance_geometry")) + list(node.findall("instance_controller")):
            bindings = {im.get("symbol"): im.get("target", "").lstrip("#") for im in inst.iter("instance_material")}
            target = ref(inst.get("url"))
            if inst.tag == "instance_controller" and target is not None:
                skin = target.find("skin")
                target = ref(skin.get("source")) if skin is not None else None
                if skin is not None and skin.findtext("bind_shape_matrix"):
                    values = [float(v) for v in skin.findtext("bind_shape_matrix").split()]
                    matrix_bind = _mat_mul(matrix, [values[i * 4:(i + 1) * 4] for i in range(4)])
                    emit_geometry(target, matrix_bind, bindings)
                    continue
            if target is not None:
                emit_geometry(target, matrix, bindings)
        for inst in node.findall("instance_node"):
            target = ref(inst.get("url"))
            if target is not None:
                walk(target, matrix)
        for child in node.findall("node"):
            walk(child, matrix)

    scene_id = root.find("scene/instance_visual_scene").get("url").lstrip("#")
    scene = next((vs for vs in root.iter("visual_scene") if vs.get("id") == scene_id), None)
    for node in scene.findall("node"):
        walk(node, base)
    if not groups:
        sys.exit(f"error: {os.path.basename(dae_path)}: no triangle geometry found")

    stem = os.path.splitext(obj_path)[0]
    with open(stem + ".mtl", "w") as f:
        for material in groups:
            image, rgba = material_props(material)
            f.write(f"newmtl {slug(material or 'default')}\nKd {rgba[0]} {rgba[1]} {rgba[2]}\nd {rgba[3]}\n")
            if image:
                f.write(f"map_Kd {image}\n")
    with open(obj_path, "w") as f:
        f.write(f"mtllib {os.path.basename(stem)}.mtl\n")
        f.writelines(f"v {x:.6g} {y:.6g} {z:.6g}\n" for x, y, z in out_v)
        f.writelines(f"vt {u:.6g} {v:.6g}\n" for u, v in out_t)
        f.writelines(f"vn {x:.5g} {y:.5g} {z:.5g}\n" for x, y, z in out_n)
        for material, tris in groups.items():
            f.write(f"usemtl {slug(material or 'default')}\n")
            for tri in tris:
                f.write("f " + " ".join("/".join([str(v), str(t) if t else "", str(n) if n else ""]).rstrip("/") for v, t, n in tri) + "\n")


def load_mesh(path):
    """Loads an OBJ, converting COLLADA to OBJ (next to the source, so texture paths still resolve)."""
    lower = path.lower()
    if lower.endswith(".dae"):
        converted = os.path.splitext(path)[0] + ".from_dae.obj"
        if not os.path.exists(converted):
            dae_to_obj(path, converted)
        return Obj(converted)
    if lower.endswith(".obj"):
        return Obj(path)
    if lower.endswith(".stl"):
        return stl_to_obj(path)
    sys.exit(f"error: {os.path.basename(path)}: unsupported mesh format (OBJ, COLLADA or STL)")


def stl_to_obj(path):
    """Reads a binary or ASCII STL into an Obj (positions and triangles only)."""
    obj = Obj.__new__(Obj)
    obj.path, obj.vt, obj.vn, obj.mtllibs, obj.v, obj.faces = path, [], [], [], [], []
    with open(path, "rb") as f:
        data = f.read()
    triangles = []
    count = struct.unpack("<I", data[80:84])[0] if len(data) >= 84 else 0
    if len(data) == 84 + 50 * count:  # binary
        for i in range(count):
            values = struct.unpack("<12f", data[84 + 50 * i:84 + 50 * i + 48])
            triangles.append([values[3:6], values[6:9], values[9:12]])
    else:
        vertices = [tuple(float(x) for x in line.split()[1:4]) for line in data.decode(errors="replace").splitlines() if line.strip().startswith("vertex")]
        triangles = [vertices[i:i + 3] for i in range(0, len(vertices) - 2, 3)]
    for tri in triangles:
        base = len(obj.v)
        obj.v.extend(tuple(p) for p in tri)
        obj.faces.append((None, [(base + k, -1, -1) for k in range(3)]))
    return obj


# --------------------------------------------------------------------------- textures


def png_size(path):
    with open(path, "rb") as f:
        head = f.read(24)
    if head[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    return struct.unpack(">II", head[16:24])


def convert_texture(src, dst, max_size):
    size = png_size(src)
    if size is not None and max(size) <= max_size:
        shutil.copyfile(src, dst)
        return
    if shutil.which("ffmpeg") is None:
        if size is not None:  # a big PNG still works, it is only heavier
            print(f"  warning: ffmpeg not found, keeping {os.path.basename(src)} at {size[0]}x{size[1]}")
            shutil.copyfile(src, dst)
            return
        sys.exit(f"error: {src} is not a PNG and ffmpeg is not installed to convert it")
    scale = f"scale='if(gt(iw,ih),min(iw,{max_size}),-2)':'if(gt(iw,ih),-2,min(ih,{max_size}))'"
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", src, "-vf", scale, dst], check=True)


# --------------------------------------------------------------------------- Fuel


def parse_model_ref(ref):
    """'Owner/Name', a fuel.gazebosim.org API url or an app.gazebosim.org page url -> (owner, name)."""
    if "://" not in ref:
        owner, name = ref.split("/", 1)
        return owner, urllib.parse.unquote(name)
    path = [urllib.parse.unquote(p) for p in urllib.parse.urlparse(ref).path.split("/") if p]
    if "models" in path:
        i = path.index("models")
        owner = path[i - 2] if path[i - 1] == "fuel" else path[i - 1]
        return owner, path[i + 1]
    sys.exit(f"error: cannot parse model reference '{ref}'")


def fuel_url(owner, name, suffix=""):
    return f"{FUEL_API}/{urllib.parse.quote(owner)}/models/{urllib.parse.quote(name)}{suffix}"


def fetch(url, timeout, attempts=6):
    """GET with retries: Fuel sometimes answers 400/5xx under load."""
    for attempt in range(attempts):
        try:
            request = urllib.request.Request(url, headers={"User-Agent": "circus-import-fuel-model"})
            with urllib.request.urlopen(request, timeout=timeout) as r:
                return r.read()
        except urllib.error.HTTPError as e:
            if e.code == 404 or attempt == attempts - 1:
                raise
        except urllib.error.URLError:
            if attempt == attempts - 1:
                raise
        time.sleep(5 * (attempt + 1))


def download(owner, name, version, dest):
    meta = json.loads(fetch(fuel_url(owner, name), timeout=60))
    data = fetch(fuel_url(owner, name, f"/{version}/{urllib.parse.quote(name)}.zip"), timeout=600)
    zipfile.ZipFile(io.BytesIO(data)).extractall(dest)
    return meta


def find_file(root, rel):
    """Finds `rel` under root, ignoring case and leading directories that do not exist locally."""
    rel = rel.replace("\\", "/")
    parts = [p for p in rel.split("/") if p]
    for start in range(len(parts)):
        candidate = os.path.join(root, *parts[start:])
        if os.path.exists(candidate):
            return candidate
    target = parts[-1].lower()
    for dirpath, _, files in os.walk(root):
        for f in files:
            if f.lower() == target:
                return os.path.join(dirpath, f)
    return None


def resolve_uri(root, uri):
    uri = urllib.parse.unquote(uri.strip())
    if "/files/" in uri:  # https://fuel.../models/<name>/<version>/files/<path>
        uri = uri.split("/files/", 1)[1]
    elif uri.startswith("model://"):
        uri = uri[len("model://"):].split("/", 1)[1]
    elif uri.startswith("file://"):
        uri = uri[len("file://"):]
    path = find_file(root, uri)
    if path is None:
        sys.exit(f"error: '{uri}' not found in the downloaded model")
    return path


# --------------------------------------------------------------------------- conversion


def slug(text):
    return re.sub(r"[^A-Za-z0-9_]+", "_", text).strip("_") or "part"


def fmt(values):
    return "[" + ", ".join(f"{v:.6g}" for v in values) + "]"


def geom_fields(pose, scale=None):
    fields = []
    if any(abs(v) > 1e-9 for v in pose[:3]):
        fields.append(f"position: {fmt(pose[:3])}")
    if any(abs(v) > 1e-9 for v in pose[3:]):
        fields.append(f"orientation: {fmt(pose[3:])}")
    if scale is not None and any(abs(s - 1.0) > 1e-9 for s in scale):
        fields.append(f"scale: {fmt(scale)}")
    return fields


class Geom:
    """One output geom: its shape/look fields, pose and mesh scale, and its points (for the bounding box)."""

    def __init__(self, fields, pose, scale, points):
        self.fields, self.pose, self.scale, self.points = fields, list(pose), scale, points

    def world_points(self):
        r = rpy_to_matrix(*self.pose[3:])
        sc = self.scale or [1.0, 1.0, 1.0]
        for p in self.points:
            q = [p[i] * sc[i] for i in range(3)]
            yield [sum(r[i][k] * q[k] for k in range(3)) + self.pose[i] for i in range(3)]

    def yaml(self):
        return "{" + ", ".join(self.fields + geom_fields(self.pose, self.scale)) + "}"


def primitive_points(geometry):
    if (box := geometry.find("box")) is not None:
        h = [float(v) / 2 for v in box.findtext("size").split()]
    elif (cyl := geometry.find("cylinder")) is not None:
        r = float(cyl.findtext("radius"))
        h = [r, r, float(cyl.findtext("length")) / 2]
    elif (sph := geometry.find("sphere")) is not None:
        h = [float(sph.findtext("radius"))] * 3
    else:
        cap = geometry.find("capsule")
        r = float(cap.findtext("radius"))
        h = [r, r, float(cap.findtext("length")) / 2 + r]
    return [(a * h[0], b * h[1], c * h[2]) for a in (-1, 1) for b in (-1, 1) for c in (-1, 1)]


def mesh_points(obj, faces):
    return [obj.v[c[0]] for corners in faces for c in corners]


def primitive(geometry):
    """SDF primitive geometry -> circus fields, or None."""
    if (box := geometry.find("box")) is not None:
        return ["type: box", f"size: {fmt([float(v) for v in box.findtext('size').split()])}"]
    if (cyl := geometry.find("cylinder")) is not None:
        return ["type: cylinder", f"size: {fmt([float(cyl.findtext('radius')), float(cyl.findtext('length'))])}"]
    if (sph := geometry.find("sphere")) is not None:
        return ["type: sphere", f"size: {fmt([float(sph.findtext('radius'))])}"]
    if (cap := geometry.find("capsule")) is not None:
        return ["type: capsule", f"size: {fmt([float(cap.findtext('radius')), float(cap.findtext('length'))])}"]
    return None


def mesh_of(geometry):
    mesh = geometry.find("mesh")
    if mesh is None:
        return None, None
    scale = [float(v) for v in mesh.findtext("scale", "1 1 1").split()]
    return mesh.findtext("uri"), scale


def sdf_rgba(visual):
    material = visual.find("material")
    if material is None:
        return None
    for tag in ("diffuse", "ambient"):
        text = material.findtext(tag)
        if text:
            values = [float(v) for v in text.split()]
            return (values + [1.0])[:4]
    return None


def sdf_texture(visual, root):
    """Diffuse texture of an SDF visual: a PBR albedo map, or the texture of an Ogre material script."""
    material = visual.find("material")
    if material is None:
        return None
    albedo = material.findtext("pbr/metal/albedo_map") or material.findtext("pbr/specular/albedo_map")
    if albedo:
        path = None
        try:
            path = resolve_uri(root, albedo)
        except SystemExit:
            pass
        if path:
            return path
    name = material.findtext("script/name")
    if not name:
        return None
    for dirpath, _, files in os.walk(root):
        for f in files:
            if not f.endswith(".material"):
                continue
            with open(os.path.join(dirpath, f), encoding="utf-8", errors="replace") as fh:
                text = fh.read()
            block = re.search(r"material\s+" + re.escape(name) + r"\b(.*?)(?=\nmaterial\s|\Z)", text, re.S)
            texture = block and re.search(r"\btexture\s+(\S+)", block.group(1))
            if texture:
                return find_file(root, texture.group(1))
    return None


def convert(model_dir, out_dir, name, meta, owner, mass, max_texture, origin, collision_from_visual):
    sdf_path = find_file(model_dir, "model.sdf")
    if sdf_path is None:
        sys.exit("error: model.sdf not found")
    model = ET.parse(sdf_path).getroot().find("model")
    root = os.path.dirname(sdf_path)

    if os.path.exists(out_dir):
        shutil.rmtree(out_dir)
    for sub in ("visual", "collision", "textures"):
        os.makedirs(os.path.join(out_dir, sub))

    visuals, collisions, textures = [], [], {}
    visual_meshes = []  # (obj, pose, scale) of every visual mesh, for --collision-from-visual
    model_pose = parse_pose(model.find("pose"))

    for link in model.findall("link"):
        link_pose = compose(model_pose, parse_pose(link.find("pose")))

        for visual in link.findall("visual"):
            pose = compose(link_pose, parse_pose(visual.find("pose")))
            geometry = visual.find("geometry")
            if (prim := primitive(geometry)) is not None:
                tex_path = sdf_texture(visual, root)
                if tex_path:
                    if tex_path not in textures:
                        textures[tex_path] = f"textures/{slug(os.path.splitext(os.path.basename(tex_path))[0])}.png"
                        convert_texture(tex_path, os.path.join(out_dir, textures[tex_path]), max_texture)
                    look = f"texture: {textures[tex_path]}"
                else:
                    look = f"rgba: {fmt(sdf_rgba(visual) or [0.7, 0.7, 0.7, 1.0])}"
                visuals.append(Geom(prim + [look], pose, None, primitive_points(geometry)))
                continue
            uri, scale = mesh_of(geometry)
            if uri is None:
                print(f"  warning: skipping visual '{visual.get('name')}' with unsupported geometry")
                continue
            path = resolve_uri(root, uri)
            obj = load_mesh(path)
            path = obj.path
            visual_meshes.append((obj, pose, scale))
            materials = {}
            for lib in obj.mtllibs:
                mtl = find_file(os.path.dirname(path), lib) or find_file(root, lib)
                if mtl:
                    materials.update(parse_mtl(mtl))
            by_material = {}
            for material, corners in obj.faces:
                by_material.setdefault(material, []).append(corners)
            stem = slug(os.path.basename(path).split(".")[0])
            for material, faces in by_material.items():
                piece = f"{stem}_{slug(material or 'default')}" if len(by_material) > 1 else stem
                rel = f"visual/{piece}.obj"
                obj.write(os.path.join(out_dir, rel), faces)
                fields = [f"mesh: {rel}"]
                props = materials.get(material, {})
                texture = props.get("map_Kd")
                tex_path = texture and (find_file(os.path.dirname(path), texture) or find_file(root, texture))
                if not tex_path:  # the texture may come from the SDF material (PBR albedo map, Ogre script)
                    tex_path = sdf_texture(visual, root)
                if tex_path and obj.vt:
                    if tex_path not in textures:
                        textures[tex_path] = f"textures/{slug(os.path.splitext(os.path.basename(tex_path))[0])}.png"
                        convert_texture(tex_path, os.path.join(out_dir, textures[tex_path]), max_texture)
                    fields.append(f"texture: {textures[tex_path]}")
                else:
                    kd = props.get("Kd", [0.7, 0.7, 0.7])
                    fields.append(f"rgba: {fmt(kd + [props.get('d', 1.0)])}")
                visuals.append(Geom(fields, pose, scale, mesh_points(obj, faces)))

        for collision in ([] if collision_from_visual else link.findall("collision")):
            pose = compose(link_pose, parse_pose(collision.find("pose")))
            geometry = collision.find("geometry")
            if (prim := primitive(geometry)) is not None:
                collisions.append(Geom(prim, pose, None, primitive_points(geometry)))
                continue
            uri, scale = mesh_of(geometry)
            if uri is None:
                print(f"  warning: skipping collision '{collision.get('name')}' with unsupported geometry")
                continue
            path = resolve_uri(root, uri)
            obj = load_mesh(path)
            pieces = connected_components(obj, [c for _, c in obj.faces])
            # MuJoCo cannot build the convex hull of a flat or point-like piece: drop them (they are
            # modelling leftovers; a real thin part needs some thickness in the collision mesh anyway).
            kept = []
            for faces in pieces:
                pts = mesh_points(obj, faces)
                extent = min(max(p[i] for p in pts) - min(p[i] for p in pts) for i in range(3))
                if extent * min(scale) < 1e-3:
                    print(f"  warning: dropping a flat collision piece of {os.path.basename(path)} ({len(faces)} faces)")
                else:
                    kept.append(faces)
            pieces = kept
            stem = slug(os.path.basename(path).split(".")[0])
            for i, faces in enumerate(pieces):
                rel = f"collision/{stem}_{i}.obj"
                obj.write(os.path.join(out_dir, rel), faces, with_uv_normals=False)
                collisions.append(Geom([f"mesh: {rel}"], pose, scale, mesh_points(obj, faces)))
            print(f"  collision {os.path.basename(path)}: {len(pieces)} convex piece(s)")

    if not visuals:
        sys.exit("error: the model has no supported visual")
    if collision_from_visual:
        # One convex piece per visual mesh: the hull of a scanned object is a good grasping proxy.
        for i, (obj, pose, scale) in enumerate(visual_meshes):
            faces = [c for _, c in obj.faces]
            rel = f"collision/{slug(os.path.basename(obj.path).split('.')[0])}_hull_{i}.obj"
            obj.write(os.path.join(out_dir, rel), faces, with_uv_normals=False)
            collisions.append(Geom([f"mesh: {rel}"], pose, scale, mesh_points(obj, faces)))
        print(f"  collision: hull of {len(visual_meshes)} visual mesh(es)")
    if not collisions:
        print("  warning: no collision geometry, the object will not collide")

    for sub in ("visual", "collision", "textures"):
        if not os.listdir(os.path.join(out_dir, sub)):
            os.rmdir(os.path.join(out_dir, sub))

    if origin == "bottom-center":
        # Moves the origin to the centre of the footprint, on the bottom face, so objects are placed by
        # the point they rest on. The collision geometry decides, as it is what touches the support.
        pts = [p for g in (collisions or visuals) for p in g.world_points()]
        lo = [min(p[i] for p in pts) for i in range(3)]
        hi = [max(p[i] for p in pts) for i in range(3)]
        shift = [-(lo[0] + hi[0]) / 2, -(lo[1] + hi[1]) / 2, -lo[2]]
        for g in visuals + collisions:
            g.pose[:3] = [g.pose[i] + shift[i] for i in range(3)]
        print(f"  origin moved by {fmt(shift)}")

    author = (meta.get("authors") or [{}])[0].get("name") if isinstance(meta.get("authors"), list) else None
    lines = [
        "# Generated by circus/tools/import_fuel_model.py",
        f"name: {name}",
        f"source: {fuel_url(owner, meta.get('name', name))}",
        f"license: {meta.get('license_name', 'unknown')}",
    ]
    if author:
        lines.append(f"author: {author}")
    lines.append(f"mass: {mass}   # [kg] used when the object is dynamic")
    lines.append("visual:")
    lines += ["  - " + v.yaml() for v in visuals]
    lines.append("collision:" + ("" if collisions else " []"))
    lines += ["  - " + c.yaml() for c in collisions]
    with open(os.path.join(out_dir, "model.yaml"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print(f"  {len(visuals)} visual geom(s), {len(collisions)} collision geom(s) -> {out_dir}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("model", help="Fuel model: Owner/Name or its URL")
    parser.add_argument("--name", help="object name in circus (default: the model name in snake_case)")
    parser.add_argument("--out", help="object library directory (default: $FRAMEWORK_PATH/src/app/sim/objects)")
    parser.add_argument("--version", default="tip", help="Fuel model version (default: latest)")
    parser.add_argument("--mass", type=float, default=1.0, help="mass used when the object is dynamic [kg]")
    parser.add_argument("--origin", choices=["keep", "bottom-center"], default="keep",
                        help="keep the model origin, or move it to the bottom centre of the collision geometry")
    parser.add_argument("--collision-from-visual", action="store_true",
                        help="ignore the SDF collisions and collide with the convex hull of each visual mesh")
    parser.add_argument("--max-texture", type=int, default=1024, help="max texture side, bigger ones are downscaled")
    args = parser.parse_args()

    owner, model_name = parse_model_ref(args.model)
    name = args.name or slug(re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", model_name)).lower()
    out = args.out
    if out is None:
        framework = os.environ.get("FRAMEWORK_PATH") or os.environ.get("PIXI_PROJECT_ROOT")
        if not framework:
            sys.exit("error: pass --out or set FRAMEWORK_PATH")
        out = os.path.join(framework, "src", "app", "sim", "objects")

    print(f"importing {owner}/{model_name} as '{name}'")
    with tempfile.TemporaryDirectory() as tmp:
        meta = download(owner, model_name, args.version, tmp)
        convert(tmp, os.path.join(out, name), name, meta, owner, args.mass, args.max_texture, args.origin, args.collision_from_visual)


if __name__ == "__main__":
    main()
