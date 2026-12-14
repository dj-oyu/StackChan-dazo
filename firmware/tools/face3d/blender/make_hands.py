"""Build face3d's hand (a mitten with a thumb) in Blender, save it, and render poses.

  blender --background --factory-startup --python make_hands.py -- <output .blend> <render folder>
  .\\run_blender.ps1 make_hands.py build\\hands_wip.blend build\\renders   (Blender from the Microsoft Store)
  python hands_sheet.py build/renders build/hands.png                       (the renders as a 5 pose x 4 view grid)

With HANDS_EXPORT=<path> set, it also writes the hand for the board (agent/components/face3d/hand_model.h).

Units and axes follow the face3d .blend: 1 unit = 1 head pixel, Blender X = screen right,
Blender Z = screen up, Blender -Y = toward the viewer. The model is the hand on the right of the
screen (its thumb points toward the face, -X), palm toward the viewer; the left hand is its mirror.

Shape: one closed cage (rings from the wrist to the fingertips, the thumb extruded from the side of
the palm toward the palm) smoothed by a Subdivision Surface modifier, so the thumb grows out of the
palm with no seam. The back is domed with a knuckle ridge; the palm is flatter, with a pad at the
heel and a shallow hollow.

Bending: the finger part folds at three hinges with flat panels between them, so a fist is a square
roll (like a square-pressed sushi roll) on top of the palm. A thick tube cannot bend at a single sharp hinge without collapsing,
so each hinge is a few close joints. Every cage ring of the finger part has its own bone (a chain), and each turns a share
of the total angle about a pivot inside the finger part, between the palm surface and the middle: each
ring stays rigid, so the thickness is kept, and a fist closes against the palm. The thumb is a chain of three in
the same way. Each cage vertex belongs to one bone; Subdivision Surface (after the Armature
modifier) smooths between them.
"""
import math
import os
import sys

import bmesh
import bpy
from mathutils import Euler, Matrix, Quaternion, Vector

ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
OUT_BLEND = ARGS[0] if ARGS else "hands_wip.blend"
OUT_DIR = ARGS[1] if len(ARGS) > 1 else "renders"

# Cage rings from the wrist up: (Z, half width X, depth toward the back +Y, depth toward the palm -Y,
# palm hollow, Y shift).
RINGS = [
    (-32, 14, 9, 8, 0, 0),
    (-22, 21, 12, 13, 0, 0),      # heel of the hand: the palm pad
    (-8, 27, 16, 9, 2.5, 0),      # middle of the palm: hollow; the back domes
    (3.5, 28, 17.5, 11, 0.5, -0.1),  # knuckle ridge; the finger part starts here
    # Each hinge is three rings 1.5 apart, each its own joint: the fold is short, so the folded
    # fingers have defined corners, but it is not one thin hinge, so it keeps its thickness.
    (5, 28, 18, 11.5, 0, -0.2),  # hinge 1 (knuckle), pivots at rings 3-5
    (6.5, 28, 17.5, 11, 0, -0.3),
    (12.5, 27.5, 15.5, 9.5, 0, -0.7),   # hinge 2, pivots at rings 6-8: a short top panel (about 9 from
    (14, 27.5, 15, 9, 0, -0.8),     # hinge 1), so the fist roll is not long front to back
    (15.5, 27, 14.5, 9, 0, -0.9),
    (19.5, 26.5, 14.5, 9, 0, -1.2), # panel 2, the front of the fist: about 12 long, so the curled
    (22, 26, 14.5, 9, 0, -1.4),     # fingers do not reach far down the palm
    (24.5, 25.5, 14, 8.5, 0, -1.7), # hinge 3, pivots at rings 11-13: the tips tuck back and up to the palm
    (26, 25, 13.5, 8.5, 0, -1.8),
    (27.5, 24.5, 13, 8, 0, -1.9),
    (34, 23, 12, 7.5, 0, -2.4),     # panel 3 up to the tip
    (40, 18.5, 8.5, 6, 0, -3),
    (44, 9, 3.5, 3.5, 0, -3.5),
]
SEGS, OFFSET = 12, 15            # points per ring, at OFFSET + 30k degrees: faces are centred on multiples of 30
BEND_FROM = 3                    # rings after this one each get a finger bone
BEND_SHARE = [1, 1, 1, 1, 1, 1, 0.1, 0.1, 0.6, 0.6, 0.6, 0.1, 0.1]   # per finger bone: the bend goes into the hinges
FIST_SHARE = [1, 1, 1, 1, 1, 1, 0, 0, 1.2, 1.2, 1.2, 0, 0]   # a fist: about 90 deg at the first two hinges and 105 at
                                                     # the last (the tips turn up into the fist), the panels stay
                                                     # flat, so the fingers make a square roll on top of the palm
HINGE_CREASE = {4: 0.8, 7: 0.8, 12: 0.8}   # ring -> edge crease on its back half: the middle ring of each hinge, so the
                                           # folded fingers have defined corners (flat tube when open)
PIVOT_INSET = 8                  # joint pivots sit this far inside the palm surface (toward the middle, so a
                                 # folded finger part closes against the palm, as soft fingers do)
THUMB_RING = 1                   # the thumb grows between rings 1 and 2,
THUMB_K = (6, 7)                 # from the two faces centred at 210 and 240 deg: the side, toward the palm
# (direction, length, scale, scale across): a full pad at the root, then the thumb. Each step's
# section is turned to face its direction (so the thumb does not flatten as it turns up). The thumb
# starts from two faces side by side (twice as wide as tall); "scale across" narrows that width
# step by step so the thumb is round in section.
THUMB_STEPS = [
    ((-0.85, -0.7, 0.6), 8, 0.97, 0.9),    # a little smaller than the root: broad base, no waist
    ((-0.6, -0.65, 0.8), 11.5, 0.86, 0.78),
    ((-0.25, -0.45, 1.0), 10.5, 0.72, 0.85),   # tapers: broad at the root, thin toward the tip
    ((-0.2, -0.4, 1.0), 4, 0.62, 0.9),      # a short last step domes the tip (rounded, not pointed)
]
THUMB_BONES = 3                  # bones of the thumb; the tip dome moves with the last one

SKIN = (1.0, 0.91, 0.80, 1)      # the light end of face3d's SKIN ramp
BRONZE = (0.87, 0.64, 0.36, 1)


def clean():
    for c in (bpy.data.objects, bpy.data.meshes, bpy.data.armatures, bpy.data.materials, bpy.data.cameras, bpy.data.lights):
        for x in list(c):
            c.remove(x)


def material(name, rgba):
    m = bpy.data.materials.new(name)
    m.diffuse_color = rgba
    return m


# Lean toward the index finger (-X, the thumb side), as a real hand: the middle and index fingers
# are the longest and the little finger the shortest. By ring height: (z, x shift, slope of the ring
# (the little-finger side lower), little-finger side width factor); linear between the points.
# The little-finger side of the palm is slimmed too, so that edge runs nearly straight from the
# wrist up instead of bulging out low down.
LEAN = [(-32, 0, 0, 1), (-22, 0, 0, 0.95), (-8, 0, 0, 0.87), (3.5, -1.5, 0.07, 0.89),
        (23, -3, 0.12, 0.9), (44, -4, 0.3, 0.85)]


# The ball of the thumb: the flesh at the root of the thumb swells out of the palm face, on its thumb
# half, from the wrist up past the thumb. Ring -> how far (units) its points around THENAR_AT deg
# (palm face, thumb side) are pushed outward, falling off with the angle.
THENAR = {0: 0, 1: 6, 2: 5, 3: 1.5}
# The wrist ring swells out under the thumb, so the thumb's underside runs straight down into the
# wrist instead of hanging over a narrow wrist and folding back in: (angle, amount) for ring 0.
WRIST_FLARE = (232, 6)
# How the ball of the thumb swells in a fist: (ring, point) -> weight, and the swell at weight 1.
# The points are round the thumb's root on the palm side (the root itself is points 6-8 of rings 1-2).
# The muscle at the ball of the thumb tenses in a fist: it stands out of the palm and swells toward
# the folded fingers, like a chest muscle, while the thumb itself and its joints stay as they are.
# (ring, point) -> weight: the palm-side flesh at the root of the thumb (not the wrist: the cuff).
THENAR_BULGE = {(1, 6): 0.3, (1, 7): 0.7, (1, 8): 0.8, (1, 9): 0.4,
                (2, 6): 0.6, (2, 7): 1, (2, 8): 1, (2, 9): 0.8,
                (3, 6): 0.3, (3, 7): 0.6, (3, 8): 0.6, (3, 9): 0.4}
THENAR_OUT = 6                   # how far it stands out of the palm surface
THENAR_TOWARD = 11               # how far it swells toward the folded fingers
THENAR_TOWARD_AT = (-4, -14, -8) # where the curled fingertips meet the palm (rest coordinates)
FIST_FINGERS = 282               # the fist's finger curl: the swell is full here
THENAR_AT = 255
# The thumb's root reaches further down on the palm side, so the thumb is broad at the base (a low
# pyramid): ring THUMB_RING's points -> how far (units) they are pulled down toward the wrist.
THUMB_DROP = {6: 1.5, 7: 4.5, 8: 6, 9: 2.5}


def lean(z):
    if z <= LEAN[0][0]:
        return LEAN[0][1:]
    for (z0, *a), (z1, *b) in zip(LEAN, LEAN[1:]):
        if z <= z1:
            t = (z - z0) / (z1 - z0)
            return [p + (q - p) * t for p, q in zip(a, b)]
    return LEAN[-1][1:]


def ring(z, w, back, palm, hollow, shift):
    dx, slope, little = lean(z)
    out = []
    for k in range(SEGS):
        a = math.radians(OFFSET + 360 / SEGS * k)
        s = math.sin(a)
        y = s * (back if s > 0 else palm) + shift
        if s < -0.9:
            y += hollow   # pull the middle of the palm in
        x = w * math.cos(a) * (little if math.cos(a) > 0 else 1)
        out.append(Vector((x + dx, y, z - slope * x)))
    return out


def centre(verts):
    return sum((v.co for v in verts), Vector()) / len(verts)


SECTION_LOG = []


def build_mitten():
    bm = bmesh.new()
    rings = [[bm.verts.new(p) for p in ring(*r)] for r in RINGS]
    for i, amount in THENAR.items():
        for k, v in enumerate(rings[i]):
            a = math.radians(OFFSET + 360 / SEGS * k)
            weight = max(0.0, math.cos(a - math.radians(THENAR_AT)))
            v.co += Vector((math.cos(a), math.sin(a), 0)) * amount * weight
    at, amount = WRIST_FLARE
    for k, v in enumerate(rings[0]):
        a = math.radians(OFFSET + 360 / SEGS * k)
        weight = max(0.0, math.cos(a - math.radians(at))) ** 1.5
        v.co += Vector((math.cos(a), math.sin(a), 0)) * amount * weight
    for k, drop in THUMB_DROP.items():
        rings[THUMB_RING][k].co.z -= drop
    faces = {}
    for i in range(len(rings) - 1):
        for k in range(SEGS):
            a, b = rings[i][k], rings[i][(k + 1) % SEGS]
            c, d = rings[i + 1][(k + 1) % SEGS], rings[i + 1][k]
            faces[(i, k)] = bm.faces.new((a, b, c, d))
    bm.faces.new(list(reversed(rings[0])))   # wrist cap
    bm.faces.new(rings[-1])                  # fingertip cap

    region = [faces[(THUMB_RING, k)] for k in THUMB_K]
    root = sum((v.co for f in region for v in f.verts), Vector()) / sum(len(f.verts) for f in region)
    across = (region[1].calc_center_median() - region[0].calc_center_median()).normalized()
    facing = sum((f.normal for f in region), Vector()).normalized()
    steps = []
    for direction, length, scale, scale_across in THUMB_STEPS:
        r = bmesh.ops.extrude_face_region(bm, geom=region)
        new_verts = [g for g in r["geom"] if isinstance(g, bmesh.types.BMVert)]
        old, region = region, [g for g in r["geom"] if isinstance(g, bmesh.types.BMFace)]
        bmesh.ops.delete(bm, geom=old, context="FACES")   # also the edge between the old faces: a loose edge left inside dents the smoothing
        heading = Vector(direction).normalized()
        turn_to = facing.rotation_difference(heading)
        old_c = centre(new_verts)
        c = old_c + heading * length
        across = turn_to @ across
        for v in new_verts:
            d = turn_to @ (v.co - old_c)
            along = across * d.dot(across)
            v.co = c + (d - along) * scale + along * scale * scale_across
        facing = heading
        # The root faces are not square to the thumb (the root is pulled down on the palm side), and
        # each step copies its section. The first step keeps that slant, so the underside of the thumb
        # runs straight down into the wrist with no waist; from the second step on, each section is
        # squared to the thumb and its points put evenly round an ellipse that gets rounder toward the
        # tip, so the tip does not end in a slanted, flat oval.
        n = len(steps)
        across = (across - heading * across.dot(heading)).normalized()   # keep it square to the thumb
        third = heading.cross(across).normalized()
        c = centre(new_verts)
        # The points keep the order round the section from step to step (each follows the point it
        # was extruded from), so the faces between sections do not twist and pinch.
        if n == 0:
            order = sorted(new_verts, key=lambda v: math.atan2((v.co - c).dot(third), (v.co - c).dot(across)))
            steps.append(new_verts)
            continue
        fresh = set(new_verts)
        order = [next(e.other_vert(o) for e in o.link_edges if e.other_vert(o) in fresh) for o in order]
        for v in new_verts:
            d = v.co - c
            v.co = c + d - heading * d.dot(heading)
        ext = lambda ax: max(v.co.dot(ax) for v in new_verts) - min(v.co.dot(ax) for v in new_verts)
        ra, ro = ext(across) / 2, ext(third) / 2
        rnd = (0, 0.5, 1, 1)[min(n, 3)]
        ra, ro = ra + ((ra + ro) / 2 - ra) * rnd, ro + ((ra + ro) / 2 - ro) * rnd
        step = 2 * math.pi / len(order)
        angs = [math.atan2((v.co - c).dot(third), (v.co - c).dot(across)) for v in order]
        SECTION_LOG.append("angles " + " ".join(f"{math.degrees(a):6.0f}" for a in angs))
        wrap = lambda a: (a + math.pi) % (2 * math.pi) - math.pi
        base = angs[0] + sum(wrap(a - i * step - angs[0]) for i, a in enumerate(angs)) / len(angs)
        for i, v in enumerate(order):
            t = base + i * step
            v.co = c + across * math.cos(t) * ra + third * math.sin(t) * ro
        steps.append(new_verts)
        ext = lambda ax: max(v.co.dot(ax) for v in new_verts) - min(v.co.dot(ax) for v in new_verts)
        SECTION_LOG.append(f"step {len(steps)}: across {ext(across):5.1f}  other {ext(third):5.1f}  along {ext(heading):5.1f}  n {len(new_verts)}")
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)

    me = bpy.data.meshes.new("Hand")
    bm.to_mesh(me)
    ids = {
        "rings": [[v.index for v in r] for r in rings],
        "thumb": [[v.index for v in s] for s in steps],
        "thumb_joints": [root.copy()] + [centre(s) for s in steps],   # root, then the centre of each step
    }
    bm.free()
    for p in me.polygons:
        p.use_smooth = True
    return me, ids


def pivot(i):
    """Joint pivot for ring i: on the centre line, just inside the palm surface."""
    z, w, back, palm, hollow, shift = RINGS[i]
    return Vector((0, -palm + shift + PIVOT_INSET, z))


def build():
    clean()
    me, ids = build_mitten()
    hand = bpy.data.objects.new("Hand", me)
    bpy.context.scene.collection.objects.link(hand)
    me.materials.append(material("HandSkin", SKIN))

    # The ball of the thumb swells as the fingers curl (the hand tenses): a shape key, driven by the
    # curl in pose(), that moves only the flesh, out of the palm and toward the folded fingers. The
    # joints (bones) were placed from the rest cage and stay where they are.
    me.update()
    hand.shape_key_add(name="Basis")
    bulge = hand.shape_key_add(name="ThenarBulge", from_mix=False)
    toward_at = Vector(THENAR_TOWARD_AT)
    for (i, k), w in THENAR_BULGE.items():
        v = me.vertices[ids["rings"][i][k]]
        toward = (toward_at - v.co).normalized()
        bulge.data[v.index].co = v.co + (v.normal * THENAR_OUT + toward * THENAR_TOWARD) * w

    arm = bpy.data.armatures.new("HandRig")
    rig = bpy.data.objects.new("HandRig", arm)
    bpy.context.scene.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode="EDIT")
    root = arm.edit_bones.new("hand")
    root.head, root.tail = (0, 0, RINGS[0][0]), pivot(BEND_FROM)
    finger_bones, parent = [], root
    for n, i in enumerate(range(BEND_FROM + 1, len(RINGS))):
        b = arm.edit_bones.new(f"finger{n + 1}")
        b.head = pivot(i - 1)
        b.tail = pivot(i) if i + 1 < len(RINGS) else pivot(i) + Vector((0, 0, 4))
        b.parent, b.use_connect = parent, True
        finger_bones.append(b.name)
        parent = b
    thumb_bones, parent, j = [], root, ids["thumb_joints"]
    for n in range(THUMB_BONES):
        b = arm.edit_bones.new(f"thumb{n + 1}")
        b.head, b.tail = j[n], j[n + 1]
        b.parent, b.use_connect = parent, n > 0
        thumb_bones.append(b.name)
        parent = b
    for b in arm.edit_bones:
        b.roll = 0
    bpy.ops.object.mode_set(mode="OBJECT")
    for b in rig.pose.bones:
        b.rotation_mode = "QUATERNION"

    # Each ring is rigid on one bone: the palm rings on "hand", ring i of the finger part on its bone.
    groups = {n: hand.vertex_groups.new(name=n) for n in ["hand"] + finger_bones + thumb_bones}
    ring_sets = [set(r) for r in ids["rings"]]
    for i, r in enumerate(ids["rings"]):
        name = "hand" if i <= BEND_FROM else finger_bones[i - BEND_FROM - 1]
        groups[name].add(r, 1.0, "REPLACE")
    for i, step in enumerate(ids["thumb"]):
        groups[thumb_bones[min(i, THUMB_BONES - 1)]].add(step, 1.0, "REPLACE")

    crease = me.attributes.get("crease_edge") or me.attributes.new("crease_edge", "FLOAT", "EDGE")
    for e in me.edges:
        a, b = e.vertices
        for i, c in HINGE_CREASE.items():
            # only the back half: those are the fist's outside corners; the palm side stays smooth when open
            if a in ring_sets[i] and b in ring_sets[i] and min(me.vertices[a].co.y, me.vertices[b].co.y) > RINGS[i][5]:
                crease.data[e.index].value = c

    hand.parent = rig
    mod = hand.modifiers.new("Armature", "ARMATURE")
    mod.object = rig
    sub = hand.modifiers.new("Subdivision", "SUBSURF")
    sub.levels, sub.render_levels = 2, 2   # the board will use fewer triangles

    # Gold wrist ring.
    bpy.ops.mesh.primitive_torus_add(major_radius=15, minor_radius=4.5, major_segments=24, minor_segments=8,
                                     location=(0, 0, -29))
    cuff = bpy.context.active_object
    cuff.name = "Cuff"
    cuff.scale = (1.2, 0.9, 1.0)
    cuff.parent = rig
    cuff.data.materials.append(material("Bronze", BRONZE))
    for p in cuff.data.polygons:
        p.use_smooth = True

    # a marker for the turning point of the whole hand, to see it in the .blend
    piv = bpy.data.objects.new("HandPivot", None)
    piv.empty_display_type, piv.empty_display_size = "PLAIN_AXES", 40
    piv.location = HAND_PIVOT
    piv.parent = rig
    bpy.context.scene.collection.objects.link(piv)

    rig["finger_bones"] = finger_bones
    rig["thumb_bones"] = thumb_bones
    rig["thumb_rest"] = list((j[-1] - j[0]).normalized())
    return hand, rig


# fingers: the total bend (degrees), spread over the finger bones by BEND_SHARE (or the pose's own
# "share"). The finger part folds at two hinges (knuckle and middle), each a few close joints.
# thumb: the direction the whole thumb points (None = as modelled), spread over its three bones;
# or one direction per thumb section (a fist's thumb goes forward, then across the front).
# The point the whole hand turns about (a gesture's roll, pitch and yaw on the board, and the
# thumbs-up's roll here): toward the little finger (+X) and toward the back of the hand (+Y) from the
# middle, about where the wrist's turn is felt.
HAND_PIVOT = (8, 5, 0)

POSES = {
    "open":      {"fingers": 0, "thumb": None},
    "relaxed":   {"fingers": 40, "thumb": (-0.4, -0.6, 0.7)},
    "half":      {"fingers": 100, "thumb": (-0.05, -0.8, 0.6)},
    # fist: the thumb comes forward from its root, then rises across the lower front of the roll at
    # about 50 degrees (seen from the side); its tip joint folds in, so the tip lies across the front
    "fist":      {"fingers": FIST_FINGERS, "thumb": [(-0.2, -1, 0.3), (0.2, -0.65, 0.78), (0.9, -0.32, 0.05)], "share": FIST_SHARE},
    # thumbs up: the thumb sticks out straight from the side of the fist, angled down away from the
    # curled fingers so it does not run into them, its last joints bent only a little backward (toward
    # the back of the hand, as a real thumb can), and the whole hand is turned 109 degrees (on the
    # board, by the gesture's roll) so that the thumb points straight up
    "thumbs_up": {"fingers": FIST_FINGERS, "thumb": [(-1, -0.3, -0.35), (-1, -0.2, -0.35), (-1, -0.08, -0.35)], "share": FIST_SHARE, "roll": 109},
}


def turn(pb, q_armature):
    """Give a pose bone the rotation q (in armature space, about its own head)."""
    m = pb.bone.matrix_local.to_quaternion()
    pb.rotation_quaternion = m.inverted() @ q_armature @ m


def pose(rig, name):
    p = POSES[name]
    curl = min(1.0, p["fingers"] / FIST_FINGERS)
    bpy.data.objects["Hand"].data.shape_keys.key_blocks["ThenarBulge"].value = curl ** 1.5   # grows as the fingers curl
    bones = list(rig["finger_bones"])
    shares = p.get("share", BEND_SHARE)
    total = sum(shares[: len(bones)])
    for b, share in zip(bones, shares):
        # toward the palm (-Y): a positive turn about X takes +Z toward -Y
        turn(rig.pose.bones[b], Quaternion((1, 0, 0), math.radians(p["fingers"] * share / total)))
    # turn the whole hand (about the view axis) about HAND_PIVOT
    pv = Vector(HAND_PIVOT)
    rig.matrix_world = Matrix.Translation(pv) @ Matrix.Rotation(math.radians(p.get("roll", 0)), 4, "Y") @ Matrix.Translation(-pv)
    thumbs = list(rig["thumb_bones"])
    if "thumb_aim" in p:
        # aim the whole thumb from its root bone, keeping its own curve: the middle joints stay as
        # they are (turning each bone to a direction separately would twist them against each other)
        q = Vector(rig["thumb_rest"]).rotation_difference(Vector(p["thumb_aim"]).normalized())
        turn(rig.pose.bones[thumbs[0]], q)
        for b in thumbs[1:]:
            rig.pose.bones[b].rotation_quaternion = Quaternion()
    elif p["thumb"] and isinstance(p["thumb"][0], (tuple, list, Vector)):
        # one direction per section: turn each bone, after its parent, to point that way
        parent = Quaternion()
        for b, d in zip(thumbs, p["thumb"]):
            pb = rig.pose.bones[b]
            now = parent @ (pb.bone.tail_local - pb.bone.head_local).normalized()
            q = now.rotation_difference(Vector(d).normalized())
            m = pb.bone.matrix_local.to_quaternion()
            pb.rotation_quaternion = m.inverted() @ parent.inverted() @ q @ parent @ m
            parent = q @ parent
    else:
        rest = Vector(rig["thumb_rest"])
        q = rest.rotation_difference(Vector(p["thumb"]).normalized() if p["thumb"] else rest)
        part = Quaternion().slerp(q, 1 / len(thumbs))
        for b in thumbs:
            turn(rig.pose.bones[b], part)
    bpy.context.view_layer.update()


def render_all(rig):
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.display.shading.light = "STUDIO"
    scene.display.shading.color_type = "MATERIAL"
    scene.render.resolution_x = scene.render.resolution_y = 400
    scene.display.shading.background_type = "VIEWPORT"
    scene.display.shading.background_color = (0.16, 0.18, 0.32)
    cam_data = bpy.data.cameras.new("Cam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 115
    cam = bpy.data.objects.new("Cam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    os.makedirs(OUT_DIR, exist_ok=True)
    views = {"palm": ((0, -300, 4), (90, 0, 0)), "back": ((0, 300, 4), (90, 0, 180)), "side": ((-300, 0, 4), (90, 0, -90)),
             "three_q": ((-190, -230, 32), (84, 0, -39))}
    for name in POSES:
        pose(rig, name)
        for view, (loc, rot) in views.items():
            cam.location = loc
            cam.rotation_euler = Euler([math.radians(a) for a in rot])
            scene.render.filepath = os.path.join(OUT_DIR, f"{name}_{view}.png")
            bpy.ops.render.render(write_still=True)
    pose(rig, "relaxed")
    bpy.data.objects.remove(cam)


def render_cage(hand, rig, name):
    """The cage without smoothing, flat shaded, to see how the bones move it."""
    scene = bpy.context.scene
    sub = hand.modifiers["Subdivision"]
    sub.show_render = False
    for p in hand.data.polygons:
        p.use_smooth = False
    cam_data = bpy.data.cameras.new("CageCam")
    cam_data.type, cam_data.ortho_scale = "ORTHO", 115
    cam = bpy.data.objects.new("CageCam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    pose(rig, name)
    for view, (loc, rot) in {"side": ((-300, 0, 4), (90, 0, -90)), "palm": ((0, -300, 4), (90, 0, 0))}.items():
        cam.location = loc
        cam.rotation_euler = Euler([math.radians(a) for a in rot])
        scene.render.filepath = os.path.join(OUT_DIR, f"cage_{name}_{view}.png")
        bpy.ops.render.render(write_still=True)
    bpy.data.objects.remove(cam)
    sub.show_render = True
    for p in hand.data.polygons:
        p.use_smooth = True
    pose(rig, "relaxed")


def render_zoom(hand, rig, name):
    """Close-ups of the thumb (debug): the cage flat shaded and the smoothed surface, side and palm."""
    scene = bpy.context.scene
    sub = hand.modifiers["Subdivision"]
    cam_data = bpy.data.cameras.new("ZoomCam")
    cam_data.type, cam_data.ortho_scale = "ORTHO", 45
    cuff = bpy.data.objects["Cuff"]
    cuff.hide_render = True   # to see where the thumb meets the wrist
    cam = bpy.data.objects.new("ZoomCam", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    pose(rig, name)
    t = rig.matrix_world @ rig.pose.bones["thumb2"].tail   # frame on the middle of the thumb
    views = {"side": ((-300, t.y, t.z), (90, 0, -90)), "palm": ((t.x, -300, t.z), (90, 0, 0))}
    for smooth in (False, True):
        sub.show_render = smooth
        for p in hand.data.polygons:
            p.use_smooth = smooth
        for view, (loc, rot) in views.items():
            cam.location = loc
            cam.rotation_euler = Euler([math.radians(a) for a in rot])
            scene.render.filepath = os.path.join(OUT_DIR, f"zoom_{name}_{view}_{'smooth' if smooth else 'cage'}.png")
            bpy.ops.render.render(write_still=True)
    bpy.data.objects.remove(cam)
    cuff.hide_render = False
    pose(rig, "relaxed")


EXPORT_POSES = ["open", "relaxed", "half", "fist", "thumbs_up"]
EXPORT_ORIGIN = Vector(HAND_PIVOT)   # the point face3d places (hands.cpp's "at") and turns the hand about


def export_c(hand, rig, path):
    """Write the hand for face3d (components/face3d/hand_model.h): the cage (not smoothed: face3d draws
    it flat shaded, one colour per face), each point's bone, the swell of the ball of the thumb, and for
    each pose each bone's rotation about its joint. In face3d's axes: x right, y down, z toward the
    viewer (Blender X, -Z, -Y), with HAND_PIVOT at 0."""
    C = Matrix(((1, 0, 0), (0, 0, -1), (0, -1, 0)))   # Blender -> face3d (a mirror: turns are converted as C R C^T)
    me = hand.data
    keys = me.shape_keys.key_blocks
    basis, bulge = keys["Basis"], keys["ThenarBulge"]
    bones = ["hand"] + list(rig["finger_bones"]) + list(rig["thumb_bones"])
    group_bone = {hand.vertex_groups[n].index: i for i, n in enumerate(bones)}
    pt = lambda v: C @ (v - EXPORT_ORIGIN)
    rest = [pt(basis.data[v.index].co) for v in me.vertices]
    swell = [C @ (bulge.data[v.index].co - basis.data[v.index].co) for v in me.vertices]
    vbone = [group_bone[v.groups[0].group] for v in me.vertices]
    parent = [-1] + [bones.index(rig.data.bones[b].parent.name) for b in bones[1:]]
    pivot = [Vector((0, 0, 0))] + [pt(rig.data.bones[b].head_local) for b in bones[1:]]
    # Faces: in face3d's axes a point order whose right-hand normal points out of the hand
    faces = []
    for p in me.polygons:
        idx = list(p.vertices)
        pts = [rest[i] for i in idx]
        n = Vector((0, 0, 0))
        for a, b in zip(pts, pts[1:] + pts[:1]):
            n += a.cross(b)
        if n.dot(C @ p.normal) < 0:
            idx.reverse()
        faces.append(idx)
    poses = []
    for name in EXPORT_POSES:
        pose(rig, name)
        world = {}
        for b in bones:
            pb = rig.pose.bones[b]
            world[b] = pb.matrix @ pb.bone.matrix_local.inverted()   # armature space: the hand's own turn is the board's
        quats = []
        for i, b in enumerate(bones):
            rel = world[b] if parent[i] < 0 else world[bones[parent[i]]].inverted() @ world[b]
            q = (C @ rel.to_3x3() @ C.transposed()).to_quaternion()
            quats.append(q)
        poses.append((name, quats, keys["ThenarBulge"].value, POSES[name]["fingers"] / FIST_FINGERS))
    pose(rig, "relaxed")
    assert len(rest) < 256, "kFaceIndex is 8-bit"
    f = lambda v: f"{v:.3f}".rstrip("0").rstrip(".") if abs(v) > 5e-4 else "0"
    vec = lambda v: "{" + ", ".join(f(c) for c in v) + "}"
    out = ["// hand_model.h: the hand for face3d. Made by tools/face3d_blender/make_hands.py (HANDS_EXPORT):",
           "// do not edit. Axes: x right, y down, z toward the viewer; 1 = 1 head pixel; 0 = the point the",
           "// whole hand turns about. Palm toward the viewer, thumb toward -x; the other hand is its mirror.",
           "#pragma once", "#include <stdint.h>", "", "namespace hand_model {", "",
           f"constexpr int kVerts = {len(rest)}, kBones = {len(bones)}, kPoseCount = {len(poses)}, kFaces = {len(faces)};",
           "enum Pose { " + ", ".join(f"POSE_{n.upper()}" for n in EXPORT_POSES) + " };", "",
           "// rest position of each cage point, and how far the swell of the ball of the thumb moves it",
           "constexpr float kRest[kVerts][3] = {" + ", ".join(vec(v) for v in rest) + "};",
           "constexpr float kSwell[kVerts][3] = {" + ", ".join(vec(v) for v in swell) + "};",
           "// the bone each point moves with (" + ", ".join(bones) + ")",
           "constexpr uint8_t kVertBone[kVerts] = {" + ", ".join(str(b) for b in vbone) + "};",
           "constexpr int8_t kParent[kBones] = {" + ", ".join(str(p) for p in parent) + "};",
           "// the joint each bone turns about (the hand bone: the turning point of the whole hand, 0)",
           "constexpr float kPivot[kBones][3] = {" + ", ".join(vec(v) for v in pivot) + "};",
           "// per pose, each bone's turn after its parent's (quaternion w, x, y, z), the swell (0-1), the curl (0-1)",
           "constexpr float kPose[kPoseCount][kBones][4] = {"]
    for name, quats, sw, curl in poses:
        out.append(f"    /* {name:9s} */ {{" + ", ".join(vec((q.w, q.x, q.y, q.z)) for q in quats) + "},")
    out += ["};",
            "constexpr float kPoseSwell[kPoseCount] = {" + ", ".join(f(p[2]) for p in poses) + "};",
            "constexpr float kPoseCurl[kPoseCount] = {" + ", ".join(f(p[3]) for p in poses) + "};",
            "// faces: kFaceStart[i] .. kFaceStart[i + 1] in kFaceIndex, in an order whose right-hand normal points out",
            "constexpr uint16_t kFaceStart[kFaces + 1] = {" + ", ".join(str(s) for s in [0] + list(__import__("itertools").accumulate(len(x) for x in faces))) + "};",
            "constexpr uint8_t kFaceIndex[] = {" + ", ".join(str(i) for x in faces for i in x) + "};",
            "// the gold wrist ring: a torus on the hand bone (centre, radii across x and z, tube radius)",
            "constexpr float kCuffCentre[3] = " + vec(pt(Vector((0, 0, -29)))) + ";",
            "constexpr float kCuffRadius[2] = {18, 13.5}, kCuffTube = 4.5;",
            "", "}  // namespace hand_model", ""]
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(out))


hand, rig = build()
render_all(rig)
if os.environ.get("HANDS_EXPORT"):
    export_c(hand, rig, os.environ["HANDS_EXPORT"])
for name in filter(None, os.environ.get("HANDS_ZOOM", "").split(",")):
    render_zoom(hand, rig, name)
if os.environ.get("HANDS_DEBUG"):
    # where the fist's fingers end up, to aim the thumb: cage points per finger bone, posed
    pose(rig, "fist")
    dg = bpy.context.evaluated_depsgraph_get()
    hand.modifiers["Subdivision"].show_viewport = False
    ev = hand.evaluated_get(dg).to_mesh()
    names = {g.index: g.name for g in hand.vertex_groups}
    with open(os.path.join(OUT_DIR, "debug.txt"), "w") as f:
        by = {}
        for v, ve in zip(hand.data.vertices, ev.vertices):
            by.setdefault(names[v.groups[0].group], []).append(ve.co.copy())
        for n, pts in by.items():
            lo = [min(p[i] for p in pts) for i in range(3)]
            hi = [max(p[i] for p in pts) for i in range(3)]
            f.write(f"{n:8s} x {lo[0]:6.1f}..{hi[0]:6.1f}  y {lo[1]:6.1f}..{hi[1]:6.1f}  z {lo[2]:6.1f}..{hi[2]:6.1f}\n")
        cr = hand.data.attributes.get("crease_edge")
        tv = set()
        for g in hand.vertex_groups:
            if g.name.startswith("thumb"):
                tv |= {v.index for v in hand.data.vertices if any(x.group == g.index for x in v.groups)}
        hits = [e.index for e in hand.data.edges if cr and cr.data[e.index].value > 0 and (e.vertices[0] in tv or e.vertices[1] in tv)]
        f.write(f"creased {sum(1 for e in hand.data.edges if cr and cr.data[e.index].value > 0)} thumb {len(hits)}\n")
        counts = {}
        for v in hand.data.vertices:
            counts[len(v.groups)] = counts.get(len(v.groups), 0) + 1
        f.write(f"groups per vertex {sorted(counts.items())}, verts {len(hand.data.vertices)}\n")
        for g in hand.vertex_groups:
            f.write(f"  {g.name}: {sum(1 for v in hand.data.vertices if any(x.group == g.index for x in v.groups))}\n")
        import bmesh as _bm
        _b = _bm.new(); _b.from_mesh(hand.data)
        bad = [(e.index, len(e.link_faces), [v.index for v in e.verts]) for e in _b.edges if len(e.link_faces) != 2]
        f.write(f"edges {len(_b.edges)} faces {len(_b.faces)} non-manifold {bad}\n")
        f.write(f"face sizes {sorted(set(len(x.verts) for x in _b.faces))}\n")
        _b.free()
        f.write("\n".join(SECTION_LOG) + "\n")
        for b in rig["thumb_bones"]:
            pb = rig.pose.bones[b]
            f.write(f"{b} rest head {tuple(round(c,1) for c in pb.bone.head_local)} tail {tuple(round(c,1) for c in pb.bone.tail_local)} len {pb.bone.length:.1f}\n")
    hand.evaluated_get(dg).to_mesh_clear()
    hand.modifiers["Subdivision"].show_viewport = True
    pose(rig, "relaxed")
if os.environ.get("HANDS_CAGE"):
    for name in os.environ["HANDS_CAGE"].split(","):
        render_cage(hand, rig, name)
bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(OUT_BLEND))
