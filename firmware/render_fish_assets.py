#!/usr/bin/env python3
"""Render the BOX0 pixel aquarium with a simulated real-lighting model.

Nothing here is a hand-painted polygon fill. The scene is traced per pixel:
geometry yields a surface id, a world position and a normal; a key light, a
dappled light field and water absorption turn that into radiance; the result is
quantised to a limited palette with ordered dithering so the output still reads
as pixel art instead of a blurred photograph.

Run: python3 firmware/render_fish_assets.py
Writes review images to firmware/assets/preview/ and asset PNGs to
firmware/assets/.
"""

import math
import os
import re

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(HERE, "assets")
PREVIEW = os.path.join(ASSETS, "preview")


# --------------------------------------------------------------------------
# numeric helpers
# --------------------------------------------------------------------------

def _hash2(ix, iy, seed):
    """Deterministic pseudo random value in [0,1) for an integer lattice."""
    h = (ix.astype(np.int64) * 374761393 + iy.astype(np.int64) * 668265263
         + np.int64(seed) * 2654435761) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    h = (h ^ (h >> 16)) & 0xFFFFFF
    return h.astype(np.float64) / float(0x1000000)


def value_noise(x, y, seed=0):
    """Smoothly interpolated value noise."""
    x = np.nan_to_num(x, nan=0.0, posinf=0.0, neginf=0.0)
    y = np.nan_to_num(y, nan=0.0, posinf=0.0, neginf=0.0)
    x0 = np.floor(x)
    y0 = np.floor(y)
    fx = x - x0
    fy = y - y0
    ux = fx * fx * (3.0 - 2.0 * fx)
    uy = fy * fy * (3.0 - 2.0 * fy)
    ix = x0.astype(np.int64)
    iy = y0.astype(np.int64)
    n00 = _hash2(ix, iy, seed)
    n10 = _hash2(ix + 1, iy, seed)
    n01 = _hash2(ix, iy + 1, seed)
    n11 = _hash2(ix + 1, iy + 1, seed)
    return ((n00 * (1 - ux) + n10 * ux) * (1 - uy)
            + (n01 * (1 - ux) + n11 * ux) * uy)


def fbm(x, y, octaves=4, seed=0, lacunarity=2.03, gain=0.5):
    """Fractal sum of value noise, normalised to roughly [0,1]."""
    fx = np.asarray(x, dtype=np.float64)
    fy = np.asarray(y, dtype=np.float64)
    shape = np.broadcast(fx, fy).shape
    total = np.zeros(shape, dtype=np.float64)
    amp = 1.0
    norm = 0.0
    for i in range(octaves):
        total += amp * value_noise(fx, fy, seed + i * 131)
        norm += amp
        amp *= gain
        fx = fx * lacunarity
        fy = fy * lacunarity
    return total / norm


def smoothstep(edge0, edge1, x):
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def dilate(mask):
    """One pixel 4-neighbour dilation, used to build sprite outlines."""
    out = mask.copy()
    out[1:, :] |= mask[:-1, :]
    out[:-1, :] |= mask[1:, :]
    out[:, 1:] |= mask[:, :-1]
    out[:, :-1] |= mask[:, 1:]
    return out


def fill_polygon(mask, pts):
    """Rasterise a polygon into a boolean mask with hard pixel edges."""
    xs = np.array([p[0] for p in pts], dtype=np.float64)
    ys = np.array([p[1] for p in pts], dtype=np.float64)
    x0 = max(0, int(math.floor(xs.min())))
    x1 = min(mask.shape[1] - 1, int(math.ceil(xs.max())))
    y0 = max(0, int(math.floor(ys.min())))
    y1 = min(mask.shape[0] - 1, int(math.ceil(ys.max())))
    if x1 < x0 or y1 < y0:
        return
    gy, gx = np.mgrid[y0:y1 + 1, x0:x1 + 1]
    gx = gx + 0.5
    gy = gy + 0.5
    inside = np.zeros(gy.shape, dtype=bool)
    n = len(xs)
    for i in range(n):
        ax, ay = xs[i], ys[i]
        bx, by = xs[(i + 1) % n], ys[(i + 1) % n]
        if ay == by:
            continue
        cond = (ay > gy) != (by > gy)
        xint = ax + (bx - ax) * (gy - ay) / (by - ay)
        inside ^= cond & (gx < xint)
    mask[y0:y1 + 1, x0:x1 + 1] |= inside


BAYER8 = np.array([
    [0, 32, 8, 40, 2, 34, 10, 42],
    [48, 16, 56, 24, 50, 18, 58, 26],
    [12, 44, 4, 36, 14, 46, 6, 38],
    [60, 28, 52, 20, 62, 30, 54, 22],
    [3, 35, 11, 43, 1, 33, 9, 41],
    [51, 19, 59, 27, 49, 17, 57, 25],
    [15, 47, 7, 39, 13, 45, 5, 37],
    [63, 31, 55, 23, 61, 29, 53, 21],
], dtype=np.float64) / 64.0


def posterise_dither(rgb, levels=12, saturation=1.0):
    """Quantise to a limited palette with an 8x8 Bayer dither."""
    h, w = rgb.shape[0], rgb.shape[1]
    bayer = BAYER8[np.arange(h)[:, None] % 8, np.arange(w)[None, :] % 8]
    if saturation != 1.0:
        lum = rgb @ np.array([0.299, 0.587, 0.114])
        rgb = np.clip(lum[..., None] + (rgb - lum[..., None]) * saturation, 0.0, 1.0)
    stepped = rgb * (levels - 1) + (bayer - 0.5)[..., None]
    return np.clip(np.round(stepped), 0, levels - 1) / (levels - 1)


# --------------------------------------------------------------------------
# scene definition
# --------------------------------------------------------------------------

BX = 0.50           # interior half width
BY0, BY1 = 0.0, 0.74
BZ0, BZ1 = 0.0, 0.85
SURFACE = 0.70      # water line, just under the glass rim
RIM = 0.74
ROOM_FLOOR = -0.04

CAM = np.array([0.0, 0.40, -1.12])
TGT = np.array([0.0, 0.33, 0.55])
FOV_X = 50.0

LAMP = np.array([0.0, 1.55, 0.60])
# Light travels downward and deeper into the tank, so it lands on the
# substrate and rakes the inner face of the back wall.
LIGHT_DIR = np.array([0.05, -1.0, 0.30])
LIGHT_DIR = LIGHT_DIR / np.linalg.norm(LIGHT_DIR)
# Direction from a surface point toward the lamp.
LIGHT_TO = -LIGHT_DIR

# Clear water: red is absorbed a little faster than blue, nothing more.
ABSORB = np.array([0.115, 0.045, 0.032])
WATER_TINT = np.array([0.42, 0.86, 0.92])


def focal(w):
    return (w * 0.5) / math.tan(math.radians(FOV_X * 0.5))


def pixels_per_unit(z):
    """Screen pixels covered by one world unit at a given depth."""
    return focal(240) / (z - CAM[2])


def project(world, w, h, f):
    """Project world points to screen pixels."""
    rel = np.asarray(world, dtype=np.float64) - CAM
    z = np.maximum(rel[..., 2], 1e-4)
    return (w * 0.5 + rel[..., 0] / z * f,
            h * 0.5 - rel[..., 1] / z * f)


def pool_field(sx, sz, seed=11):
    """Dappled light on the water surface plane.

    A ridged noise inverted gives bright cells separated by dark seams, which
    is what light focused by a rippling surface actually looks like. A plain
    fbm would read as smoke instead.
    """
    wx = fbm(sx * 3.4 + 3.0, sz * 3.4 - 5.0, 3, seed + 41)
    wy = fbm(sx * 3.4 - 7.0, sz * 3.4 + 2.0, 3, seed + 53)
    px = sx + (wx - 0.5) * 0.16
    py = sz + (wy - 0.5) * 0.16
    n = fbm(px * 8.5, py * 8.5, 3, seed)
    ridge = 1.0 - np.abs(n * 2.0 - 1.0)
    bright = smoothstep(0.10, 0.78, ridge)
    # A slow envelope keeps some areas of the tank more lit than others.
    envelope = 0.70 + 0.30 * fbm(px * 1.6, py * 1.6, 2, seed + 71)
    return np.clip(bright * envelope, 0.0, 1.0)


def caustic_net(sx, sz, seed=29):
    """Thin bright filaments, the detail that reads as water caustics."""
    n = fbm(sx * 4.4, sz * 4.4, 3, seed)
    ridge = 1.0 - np.abs(n * 2.0 - 1.0)
    return np.clip(smoothstep(0.50, 0.93, ridge), 0.0, 1.0)


def project_to_surface(points):
    """Where the light entering the surface came from, for a world point."""
    t = (SURFACE - points[..., 1]) / (-LIGHT_DIR[1])
    return points - t[..., None] * LIGHT_DIR[None, None, :]


# --------------------------------------------------------------------------
# backdrop
# --------------------------------------------------------------------------

def render_backdrop(w=240, h=184):
    """Trace the tank and light it, returning a float RGB image."""
    f = focal(w)
    fwd = TGT - CAM
    fwd = fwd / np.linalg.norm(fwd)
    right = np.cross(fwd, np.array([0.0, 1.0, 0.0]))
    right = right / np.linalg.norm(right)
    up = np.cross(right, fwd)

    px = np.arange(w) + 0.5
    py = np.arange(h) + 0.5
    nx = (px - w * 0.5) / f
    ny = -(py - h * 0.5) / f
    dirs = (fwd[None, None, :]
            + nx[None, :, None] * right[None, None, :]
            + ny[:, None, None] * up[None, None, :])
    dirs /= np.linalg.norm(dirs, axis=2, keepdims=True)

    def plane(axis, value):
        d = dirs[..., axis]
        t = np.full((h, w), np.inf)
        ok = np.abs(d) > 1e-9
        t[ok] = (value - CAM[axis]) / d[ok]
        return t

    def hit(t, bounds):
        ok = np.isfinite(t) & (t > 1e-4)
        t2 = np.where(ok, t, np.inf)
        p = CAM[None, None, :] + np.where(np.isfinite(t2), t2, 0.0)[..., None] * dirs
        inside = ok.copy()
        for a, lo, hi in bounds:
            inside &= (p[..., a] >= lo) & (p[..., a] <= hi)
        return np.where(inside, t2, np.inf)

    t_floor = hit(plane(1, BY0), [(0, -BX, BX), (2, BZ0, BZ1)])
    t_back = hit(plane(2, BZ1), [(0, -BX, BX), (1, BY0, RIM)])
    t_left = hit(plane(0, -BX), [(1, BY0, RIM), (2, BZ0, BZ1)])
    t_right = hit(plane(0, BX), [(1, BY0, RIM), (2, BZ0, BZ1)])
    t_surf = hit(plane(1, SURFACE), [(0, -BX, BX), (2, BZ0, BZ1)])
    t_room = hit(plane(1, ROOM_FLOOR), [(2, -3.0, BZ0)])

    stack = np.stack([t_floor, t_back, t_left, t_right, t_surf, t_room], axis=0)
    tmin = stack.min(axis=0)
    surf_id = np.argmin(stack, axis=0)
    hit_any = np.isfinite(tmin)
    tmin_safe = np.where(hit_any, tmin, 0.0)

    P = CAM[None, None, :] + tmin_safe[..., None] * dirs
    normal = np.zeros_like(P)
    normal[..., 1] = np.where(surf_id == 0, 1.0, 0.0)
    normal[..., 2] = np.where(surf_id == 1, -1.0, 0.0)
    normal[..., 0] = np.where(surf_id == 2, 1.0, 0.0)
    normal[..., 0] = np.where(surf_id == 3, -1.0, normal[..., 0])
    normal[..., 1] = np.where(surf_id == 4, -1.0, 0.0)
    normal[..., 1] = np.where(surf_id == 5, 1.0, normal[..., 1])

    floor = surf_id == 0
    back = surf_id == 1
    left = surf_id == 2
    right = surf_id == 3
    surf = surf_id == 4
    room = surf_id == 5

    # --- dappled light -------------------------------------------------------
    S = project_to_surface(P)
    pool = pool_field(S[..., 0], S[..., 2])
    inside_mouth = (smoothstep(BX, BX * 0.80, np.abs(S[..., 0]))
                    * smoothstep(BZ0 - 0.06, BZ0 + 0.06, S[..., 2])
                    * smoothstep(BZ1 + 0.06, BZ1 - 0.06, S[..., 2]))

    # The back wall sees the same dapple, smeared by scattering in the
    # water. It stays open and clean so the fish read clearly against it.
    wall_pool = pool_field(S[..., 0] * 1.5, S[..., 2] * 0.7)
    wall_pool = np.where(back | left | right, wall_pool, pool)

    transmit = np.clip(pool * inside_mouth, 0.0, 1.0)
    # The substrate is broadly lit: the dapple modulates it rather than
    # switching it off, so the sand never breaks into hard black spots.
    transmit = np.where(floor, 0.34 + 0.66 * transmit, transmit)
    # The back wall keeps only a light touch of the pattern.
    transmit = np.where(back, 0.52 + 0.48 * wall_pool * inside_mouth, transmit)
    # Diffuse uses the direction toward the lamp, not the travel direction.
    ndl = np.clip(normal @ LIGHT_TO, 0.0, 1.0)

    ambient = np.array([0.012, 0.024, 0.030])[None, None, :]
    key = np.array([1.00, 0.93, 0.78]) * 2.05
    irr = ambient + key[None, None, :] * (ndl * transmit)[..., None]
    # Light scattered up off the substrate lifts the vertical walls.
    irr += (wall_pool * inside_mouth * (1.0 - ndl) * 0.34)[..., None] \
        * np.array([0.38, 0.70, 0.80])[None, None, :]

    # --- water absorption along the view path --------------------------------
    dz = dirs[..., 2]
    dz_safe = np.where(np.abs(dz) > 1e-9, dz, 1.0)
    t_enter = np.where(np.abs(dz) > 1e-9, (BZ0 - CAM[2]) / dz_safe, 0.0)
    path = np.clip(tmin_safe - np.maximum(t_enter, 0.0), 0.0, None)
    path = np.where(hit_any & (surf_id != 5), path, 0.0)
    trans = np.exp(-path[..., None] * ABSORB[None, None, :])
    water_col = np.array([0.020, 0.062, 0.078])

    # --- albedos -------------------------------------------------------------
    alb = np.zeros((h, w, 3))
    gx = P[..., 0] * 30.0
    gz = P[..., 2] * 30.0
    grain = value_noise(gx, gz, 21)
    pebble = smoothstep(0.70, 0.90, value_noise(gx * 0.45 + 3.0, gz * 0.45 - 2.0, 33))
    sand = np.array([0.72, 0.65, 0.54]) * (0.84 + 0.26 * grain[..., None])
    sand = sand * (1.0 - 0.16 * pebble[..., None])
    alb[floor] = sand[floor]

    grad = smoothstep(BY0, RIM, P[..., 1])
    # The back wall stays clean and luminous so the fish read against it.
    alb[back] = (np.array([0.17, 0.26, 0.30])
                 + grad[..., None] * np.array([0.10, 0.17, 0.20]))[back]

    side = np.array([0.05, 0.09, 0.12]) + grad[..., None] * np.array([0.06, 0.11, 0.13])
    alb[left] = side[left]
    alb[right] = side[right]

    alb[surf] = np.broadcast_to(np.array([0.20, 0.32, 0.36]), (int(surf.sum()), 3))
    alb[room] = np.broadcast_to(np.array([0.035, 0.038, 0.044]), (int(room.sum()), 3))

    colour = alb * irr * trans + water_col[None, None, :] * (1.0 - trans) * 0.8

    # Caustic filaments crawling over the substrate. Kept subtle: the dapple
# already carries the pattern, and doubling it up clips the sand to white.
    net = caustic_net(P[..., 0] * 3.0, P[..., 2] * 3.0)
    colour += (net * floor * transmit * 0.16)[..., None] * np.array([1.0, 0.95, 0.84])[None, None, :]
    # Shadowed sand keeps its own warm tone instead of turning into cold
    # grey, which is what makes the dapple read as light rather than stains.
    shadow_floor = np.array([0.22, 0.19, 0.15])[None, None, :]
    colour += (floor * (1.0 - transmit) * 0.85)[..., None] * shadow_floor

    # --- volumetric shafts ----------------------------------------------------
    steps = 20
    shaft = np.zeros((h, w))
    for i in range(steps):
        frac = (i + 0.5) / steps
        tm = tmin_safe * frac
        pm = CAM[None, None, :] + tm[..., None] * dirs
        in_water = (hit_any & (pm[..., 1] > BY0) & (pm[..., 1] < SURFACE)
                    & (np.abs(pm[..., 0]) < BX) & (pm[..., 2] > BZ0) & (pm[..., 2] < BZ1))
        sm = project_to_surface(pm)
        c = pool_field(sm[..., 0], sm[..., 2])
        mouth = (smoothstep(BX, BX * 0.80, np.abs(sm[..., 0]))
                 * smoothstep(BZ0 - 0.06, BZ0 + 0.06, sm[..., 2])
                 * smoothstep(BZ1 + 0.06, BZ1 - 0.06, sm[..., 2]))
        atten = np.exp(-np.clip(tm, 0, None) * 0.22)
        shaft += np.where(in_water, c * mouth * atten, 0.0) / steps
    colour += (shaft * 1.15)[..., None] * np.array([0.46, 0.76, 0.92])[None, None, :]

    # --- the underside of the water surface ---------------------------------
    to_lamp = LAMP[None, None, :] - P
    to_lamp = to_lamp / np.maximum(np.linalg.norm(to_lamp, axis=2, keepdims=True), 1e-6)
    refl = dirs - 2.0 * np.sum(dirs * np.array([0.0, 1.0, 0.0]), axis=2)[..., None] \
        * np.array([0.0, 1.0, 0.0])[None, None, :]
    spec = np.clip(np.sum(refl * to_lamp, axis=2), 0.0, 1.0) ** 70.0
    ripple = 0.45 + 0.55 * fbm(P[..., 0] * 11.0, P[..., 2] * 11.0, 2, 91)
    colour += (spec * ripple * 1.6 * surf)[..., None] \
        * np.array([1.0, 0.96, 0.86])[None, None, :]
    # Ripples break the surface into facets instead of one flat slab.
    facet = 0.78 + 0.44 * fbm(P[..., 0] * 24.0, P[..., 2] * 24.0, 2, 137)
    colour *= np.where(surf, facet, 1.0)[..., None]

    # --- the dark room --------------------------------------------------------
    bg = np.zeros((h, w, 3))
    grad_bg = np.linspace(0.0, 1.0, h)[:, None, None]
    bg += (1.0 - grad_bg) * np.array([0.020, 0.028, 0.042])[None, None, :]
    bg += grad_bg * np.array([0.005, 0.006, 0.010])[None, None, :]
    lx, ly = project(LAMP[None, :], w, h, f)
    r = np.sqrt((px[None, :] - float(lx[0])) ** 2 + (py[:, None] - float(ly[0])) ** 2)
    bg += np.exp(-(r / 52.0) ** 1.5)[..., None] * np.array([0.20, 0.17, 0.12])[None, None, :]
    out = np.where(hit_any[..., None], colour, bg)

    # The room floor outside the tank stays almost black.
    out = np.where(room[..., None], out * 0.22, out)

    # --- glass edges of the tank box ----------------------------------------
    # The near vertical corners and the top rim are what make the box read
    # as a three dimensional glass case rather than a flat rectangle.
    def edge_mask(a, b, width=0.9):
        """Distance to the projected segment a-b, in pixels."""
        ax, ay = project(np.array(a), w, h, f)
        bx, by = project(np.array(b), w, h, f)
        ax, ay, bx, by = float(ax), float(ay), float(bx), float(by)
        dx, dy = bx - ax, by - ay
        denom = dx * dx + dy * dy
        t = 0.0 if denom < 1e-6 else np.clip(((px[None, :] - ax) * dx + (py[:, None] - ay) * dy) / denom, 0.0, 1.0)
        cx = ax + t * dx
        cy = ay + t * dy
        d = np.sqrt((px[None, :] - cx) ** 2 + (py[:, None] - cy) ** 2)
        return d < width

    glass = np.zeros((h, w), dtype=bool)
    glass |= edge_mask((-BX, BY0, BZ0), (-BX, RIM, BZ0))       # near left corner
    glass |= edge_mask((BX, BY0, BZ0), (BX, RIM, BZ0))         # near right corner
    glass |= edge_mask((-BX, RIM, BZ0), (BX, RIM, BZ0))        # top rim of the front pane
    glass |= edge_mask((-BX, BY0, BZ0), (BX, BY0, BZ0))        # bottom of the front pane
    out += glass[..., None] * np.array([0.42, 0.66, 0.82])[None, None, :] * 0.75

    # The water line inside the tank catches the lamp.
    water_line = edge_mask((-BX, SURFACE, BZ0), (BX, SURFACE, BZ0), 0.7)
    out += water_line[..., None] * np.array([0.60, 0.86, 0.96])[None, None, :] * 0.55

    streak = np.exp(-((px[None, :] - w * 0.24) / 13.0) ** 2) \
        * np.exp(-((py[:, None] - h * 0.30) / 70.0) ** 2)
    out += (streak * 0.035)[..., None] * np.array([0.5, 0.75, 0.9])[None, None, :]

    vy = (py[:, None] - h * 0.5) / (h * 0.5)
    vx = (px[None, :] - w * 0.5) / (w * 0.5)
    out *= (1.0 - 0.38 * np.clip(vy ** 2 + vx ** 2, 0.0, 1.0))[..., None]

    return np.clip(out, 0.0, 1.0)


# --------------------------------------------------------------------------
# species
# --------------------------------------------------------------------------

SPECIES = [
    {
        "name": "parrot",
        "cw": 34, "ch": 20,
        "body": (1.00, 0.26, 0.06),
        "belly": (1.00, 0.68, 0.22),
        "fin": (0.97, 0.18, 0.05),
        "outline": (0.19, 0.025, 0.012),
        "body_len": 20, "hw": 6.0, "tail_len": 9.0,
        "amp": 0.155, "bend": 0.28,
        "anchor": (0.13, 0.19, 0.16),
    },
    {
        "name": "tang",
        "cw": 26, "ch": 16,
        "body": (0.10, 0.38, 1.00),
        "belly": (0.48, 0.74, 1.00),
        "fin": (1.00, 0.78, 0.06),
        "outline": (0.012, 0.040, 0.17),
        "body_len": 15, "hw": 4.6, "tail_len": 7.0,
        "amp": 0.150, "bend": 0.26,
        "anchor": (-0.22, 0.31, 0.42),
    },
    {
        "name": "discus",
        "cw": 20, "ch": 12,
        "body": (0.72, 0.11, 0.80),
        "belly": (0.20, 0.80, 0.88),
        "fin": (0.95, 0.26, 0.86),
        "outline": (0.12, 0.012, 0.15),
        "body_len": 11, "hw": 3.6, "tail_len": 6.0,
        "amp": 0.140, "bend": 0.24,
        "anchor": (0.21, 0.42, 0.64),
    },
]

PROFILE = [(0.00, 0.12), (0.10, 0.58), (0.22, 0.92), (0.38, 1.00),
           (0.55, 0.92), (0.72, 0.66), (0.86, 0.36), (1.00, 0.17)]


def _profile(u):
    xs = np.array([p[0] for p in PROFILE])
    ys = np.array([p[1] for p in PROFILE])
    return np.interp(u, xs, ys)


def render_fish(spec, pose, frame, n_frames, flip=False):
    """Render one fish pose at device resolution."""
    cw, ch = spec["cw"], spec["ch"]
    L = float(spec["body_len"])
    hwm = float(spec["hw"])

    x_head = 3.0
    x_tail = x_head + L
    cols = np.arange(cw)
    rows = np.arange(ch)
    u = np.clip((cols - x_head) / L, 0.0, 1.0)

    phase = 2.0 * math.pi * frame / n_frames
    if pose == "swim":
        wave = np.sin(2.0 * math.pi * (u / 1.28) - phase) * (u ** 1.7)
        spine = spec["amp"] * L * wave
    else:
        deepen = 0.40 + 0.60 * math.sin(math.pi * (frame + 0.5) / n_frames)
        spine = spec["bend"] * L * (u ** 1.9) * deepen
    spine = np.where(u > 0.02, spine, 0.0)

    hw = hwm * _profile(u)
    ymid = ch * 0.5
    spine_y = ymid + spine

    body = np.zeros((ch, cw), dtype=bool)
    for i in range(cw):
        if hw[i] <= 0.5:
            continue
        body[:, i] = np.abs((rows + 0.5) - spine_y[i]) <= hw[i]
    body &= (cols[None, :] >= x_head - 1.0) & (cols[None, :] <= x_tail + 0.5)

    slope = np.gradient(spine) if len(spine) > 1 else np.zeros_like(spine)
    theta = math.atan(slope[-1]) if pose == "swim" else math.atan(spec["bend"] * 1.9)
    tail = np.zeros((ch, cw), dtype=bool)
    tl = float(spec["tail_len"])
    bx, by = x_tail, float(spine_y[-1])
    base_hw = hwm * 0.80
    pts = []
    for px_, py_ in [(0.0, -base_hw * 0.85), (0.80, -base_hw * 2.35),
                     (0.46, 0.0), (0.80, base_hw * 2.35), (0.0, base_hw * 0.85)]:
        rx, ry = px_ * tl, py_
        pts.append((bx + rx * math.cos(theta) - ry * math.sin(theta),
                    by + rx * math.sin(theta) + ry * math.cos(theta)))
    fill_polygon(tail, pts)

    dorsal = np.zeros((ch, cw), dtype=bool)
    dpts = []
    for t in np.linspace(0.20, 0.76, 8):
        x = x_head + t * L
        i = int(np.clip(x, 0, cw - 1))
        hgt = hwm * 0.68 * max(0.0, math.sin(math.pi * (t - 0.20) / 0.56)) ** 0.6
        dpts.append((x, spine_y[i] - hw[i] - hgt))
    for t in np.linspace(0.76, 0.20, 8):
        x = x_head + t * L
        i = int(np.clip(x, 0, cw - 1))
        dpts.append((x, spine_y[i] - hw[i] + 1.0))
    fill_polygon(dorsal, dpts)

    anal = np.zeros((ch, cw), dtype=bool)
    apts = []
    for t in np.linspace(0.56, 0.90, 6):
        x = x_head + t * L
        i = int(np.clip(x, 0, cw - 1))
        hgt = hwm * 0.50 * max(0.0, math.sin(math.pi * (t - 0.56) / 0.34)) ** 0.6
        apts.append((x, spine_y[i] + hw[i] - 1.0))
    for t in np.linspace(0.90, 0.56, 6):
        x = x_head + t * L
        i = int(np.clip(x, 0, cw - 1))
        apts.append((x, spine_y[i] + hw[i] + hgt))
    fill_polygon(anal, apts)

    pect = np.zeros((ch, cw), dtype=bool)
    px0 = x_head + 0.30 * L
    pi = int(np.clip(px0, 0, cw - 1))
    py0 = spine_y[pi] + hwm * 0.10
    ang = -0.5 + 0.9 * math.sin(phase)
    pr = hwm * 0.74
    ppts = []
    for a in np.linspace(0.0, 2 * math.pi, 14):
        ppts.append((px0 + pr * 0.60 * math.cos(a),
                     py0 + pr * math.sin(a) * 0.52 + pr * 0.32 * math.sin(ang)))
    fill_polygon(pect, ppts)

    solid = body | tail | dorsal | anal | pect
    outline = dilate(solid) & ~solid

    v = np.zeros((ch, cw))
    for i in range(cw):
        if hw[i] > 0.5:
            v[:, i] = (rows + 0.5 - spine_y[i]) / hw[i]
    v = np.clip(v, -1.0, 1.0)
    nz = np.sqrt(np.maximum(0.0, 1.0 - v * v))
    ndl = np.clip(v * LIGHT_TO[1] + nz * (-LIGHT_TO[2]), 0.0, 1.0)

    base = np.array(spec["body"])
    belly = np.array(spec["belly"])
    fin = np.array(spec["fin"])

    shade = 0.52 + 0.48 * (1.0 - np.clip(v, 0.0, 1.0))
    body_col = base[None, None, :] * shade[..., None]
    belly_mix = smoothstep(-0.10, -0.95, v)
    body_col = body_col * (1 - belly_mix)[..., None] + belly[None, None, :] * belly_mix[..., None]
    gloss = smoothstep(0.10, 0.48, v) * smoothstep(0.95, 0.52, v)
    body_col += (gloss * 0.42)[..., None] * np.array([1.0, 0.97, 0.90])[None, None, :]

    light_amt = (0.26 + 1.05 * ndl)[..., None]
    out = np.zeros((ch, cw, 3))
    out[body] = body_col[body] * light_amt[body]

    fin_col = fin[None, None, :] * (0.52 + 0.48 * (1.0 - np.clip(v, 0.0, 1.0)))[..., None]
    out[tail] = fin_col[tail] * 0.92
    out[dorsal] = fin_col[dorsal] * 1.05
    out[anal] = fin_col[anal] * 0.82
    out[pect] = fin_col[pect] * 0.68

    alpha = solid.astype(np.float64)
    out[outline] = np.array(spec["outline"])[None, None, :]
    alpha[outline] = 1.0

    ex = x_head + 0.15 * L
    ei = int(np.clip(ex, 0, cw - 1))
    ey = spine_y[ei] - hwm * 0.28
    er = max(1.1, hwm * 0.30)
    d2 = (cols[None, :] - ex) ** 2 + (rows[:, None] - ey) ** 2
    eye = d2 <= er * er
    out[eye] = np.array([0.03, 0.03, 0.05])[None, None, :]
    alpha[eye] = 1.0
    glint = ((cols[None, :] - ex + er * 0.32) ** 2
             + (rows[:, None] - ey - er * 0.32) ** 2) <= (er * 0.32) ** 2
    out[glint] = np.array([1.0, 0.99, 0.94])[None, None, :]

    mouth = np.zeros((ch, cw), dtype=bool)
    mouth[:, :] = np.abs(cols[None, :] - (x_head - 0.4)) < 0.9
    mouth &= np.abs(rows[:, None] - (spine_y[0] + hwm * 0.06)) < hwm * 0.26
    out[mouth] = np.array(spec["outline"])[None, None, :]
    alpha[mouth] = 1.0

    # Distant fish pick up the colour of the water between them and the lens.
    depth = spec["anchor"][2] - CAM[2]
    tint = np.exp(-depth * ABSORB[None, None, :] * 0.55)
    out *= tint

    if flip:
        out = out[:, ::-1]
        alpha = alpha[:, ::-1]

    return np.clip(out, 0.0, 1.0), alpha


def render_plant(w=24, h=58, seed=0, anchor=(0.0, 0.0, 0.02)):
    """Foreground plant: lit tips, dark roots, dappled across the leaves."""
    mask = np.zeros((h, w), dtype=bool)
    tone = np.zeros((h, w))
    rng = np.random.default_rng(seed)
    for b in range(9):
        base_x = w * (0.08 + 0.84 * rng.random())
        height = h * (0.50 + 0.50 * rng.random())
        lean = (rng.random() - 0.5) * w * 0.95
        sway = (rng.random() - 0.5) * w * 0.40
        width = max(1.4, w * (0.050 + 0.040 * rng.random()))
        pts_a, pts_b = [], []
        steps = 30
        for i in range(steps + 1):
            t = i / steps
            x = base_x + lean * t ** 1.7 + sway * math.sin(t * 3.0 + b) * t
            y = h - height * t
            wdt = width * (1.0 - 0.88 * t ** 1.5)
            pts_a.append((x, y - wdt))
            pts_b.append((x, y + wdt))
        fill_polygon(mask, pts_a + pts_b[::-1])
        for i in range(steps + 1):
            t = i / steps
            x = base_x + lean * t ** 1.7 + sway * math.sin(t * 3.0 + b) * t
            y = h - height * t
            wdt = width * (1.0 - 0.88 * t ** 1.5)
            lo = max(0, int(y - wdt))
            hi = min(h - 1, int(y + wdt))
            tone[lo:hi + 1, max(0, int(x - wdt)):min(w - 1, int(x + wdt)) + 1] = t
    edge = dilate(mask) & ~mask
    tone = tone / 40.0

    cols = np.arange(w)
    rows = np.arange(h)
    P = np.empty((h, w, 3))
    P[..., 0] = anchor[0] + np.broadcast_to(((cols + 0.5) / w - 0.5)[None, :], (h, w)) * 0.18
    P[..., 1] = anchor[1] + np.broadcast_to(((0.5 - (rows + 0.5) / h)[:, None]), (h, w)) * 0.18
    P[..., 2] = anchor[2]
    S = project_to_surface(P)
    dap = pool_field(S[..., 0], S[..., 2])

    green = np.array([0.04, 0.30, 0.12])
    bright = np.array([0.26, 1.00, 0.34])
    col = green[None, None, :] * (1 - tone)[..., None] + bright[None, None, :] * tone[..., None]
    col *= (0.26 + 1.00 * dap)[..., None]
    col[edge] = np.array([0.010, 0.075, 0.030])[None, None, :]

    alpha = mask.astype(np.float64)
    alpha[edge] = 1.0
    return np.clip(col, 0.0, 1.0), alpha


# --------------------------------------------------------------------------
# device mockup
# --------------------------------------------------------------------------

def load_glyphs():
    """Parse the firmware bitmap font so the mockup is pixel exact."""
    path = os.path.join(HERE, "main", "box0_font.h")
    glyphs = {}
    with open(path, "r", encoding="utf-8") as fh:
        text = fh.read()
    for m in re.finditer(r"\{0x([0-9a-f]{4}), \{(.*?)\}\}", text, re.S):
        cp = int(m.group(1), 16)
        vals = [int(v, 16) for v in re.findall(r"0x([0-9a-f]{2})", m.group(2))]
        glyphs[cp] = vals
    return glyphs


def draw_text(img, glyphs, text, x, y, rgb):
    """Draw firmware text (16x20 cells) onto an RGB numpy image."""
    for i, ch in enumerate(text):
        cp = ord(ch)
        if cp not in glyphs:
            continue
        vals = glyphs[cp]
        for row in range(20):
            bits = (vals[row * 2] << 8) | vals[row * 2 + 1]
            for col in range(16):
                if bits & (1 << (15 - col)):
                    yy, xx = y + row, x + i * 16 + col
                    if 0 <= yy < img.shape[0] and 0 <= xx < img.shape[1]:
                        img[yy, xx] = rgb


def unpack_rgb565(v):
    r = (v >> 11) & 0x1F
    g = (v >> 5) & 0x3F
    b = v & 0x1F
    return np.array([r / 31.0, g / 63.0, b / 31.0])


def _blit(dst, sprite, alpha, x0, y0):
    h, w = alpha.shape
    for y in range(h):
        yy = y0 + y
        if yy < 0 or yy >= dst.shape[0]:
            continue
        for x in range(w):
            xx = x0 + x
            if xx < 0 or xx >= dst.shape[1]:
                continue
            a = alpha[y, x]
            if a <= 0.002:
                continue
            dst[yy, xx] = dst[yy, xx] * (1 - a) + sprite[y, x] * a


def compose_screen(backdrop, layers, glyphs):
    """Compose the 240x240 device screen the way box0_ui.c does."""
    W, H = 240, 240
    screen = np.zeros((H, W, 3))
    screen[:, :] = unpack_rgb565(0x0843)
    screen[0:26, :] = unpack_rgb565(0x0865)
    screen[25, :] = unpack_rgb565(0x2965)
    screen[28:28 + backdrop.shape[0], :] = backdrop

    for sprite, alpha, x0, y0 in layers:
        _blit(screen, sprite, alpha, x0, y0)

    draw_text(screen, glyphs, "鱼缸", 88, 32, unpack_rgb565(0xbfff))
    draw_text(screen, glyphs, "投喂 0", 18, 205, unpack_rgb565(0xffe0))
    draw_text(screen, glyphs, "中键投喂", 120, 205, unpack_rgb565(0xffe0))

    for i in range(4):
        cx = 93 + 18 * i
        width = 18 if i == 3 else 7
        col = unpack_rgb565(0x05ff if i == 3 else 0x6b4d)
        x0 = cx - width // 2
        rad = width / 2.0
        for x in range(x0, x0 + width):
            for y in range(231, 236):
                if (x - cx) ** 2 + (y - 233) ** 2 <= rad ** 2:
                    screen[y, x] = col
    return screen


def save_png(arr, path, scale=1):
    img = Image.fromarray((np.clip(arr, 0, 1) * 255 + 0.5).astype(np.uint8))
    if scale != 1:
        img = img.resize((img.width * scale, img.height * scale), Image.NEAREST)
    img.save(path)
    return path


def main():
    os.makedirs(PREVIEW, exist_ok=True)

    backdrop = render_backdrop(240, 184)
    bd_pix = posterise_dither(backdrop, levels=12, saturation=1.14)
    save_png(bd_pix, os.path.join(ASSETS, "tank_backdrop.png"))
    save_png(bd_pix, os.path.join(PREVIEW, "backdrop_x3.png"), scale=3)

    # sprite sheet: swim cycle then turn cycle, per species
    cell_w = max(spec["cw"] for spec in SPECIES) + 6
    cell_h = max(spec["ch"] for spec in SPECIES) + 6
    zoom = 8
    sheet = Image.new("RGBA", (cell_w * 4 * zoom, cell_h * 6 * zoom), (8, 11, 16, 255))
    for si, spec in enumerate(SPECIES):
        for row, (pose, nframes) in enumerate((("swim", 4), ("turn", 3))):
            for fno in range(nframes):
                col, alpha = render_fish(spec, pose, fno, nframes)
                rgb = posterise_dither(col, levels=10, saturation=1.20)
                rgba = np.concatenate([rgb, alpha[..., None]], axis=2)
                img = Image.fromarray((np.clip(rgba, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA")
                img = img.resize((img.width * zoom, img.height * zoom), Image.NEAREST)
                sheet.alpha_composite(img, (fno * cell_w * zoom, (si * 2 + row) * cell_h * zoom))
    sheet.save(os.path.join(PREVIEW, "fish_sheet.png"))

    # magnified single fish, for judging sprite quality up close
    for si, spec in enumerate(SPECIES):
        strip = Image.new("RGBA", (spec["cw"] * 4 * 10, spec["ch"] * 10), (10, 14, 20, 255))
        for fno in range(4):
            col, alpha = render_fish(spec, "swim", fno, 4)
            rgb = posterise_dither(col, levels=10, saturation=1.20)
            rgba = np.concatenate([rgb, alpha[..., None]], axis=2)
            img = Image.fromarray((np.clip(rgba, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA")
            img = img.resize((img.width * 10, img.height * 10), Image.NEAREST)
            strip.alpha_composite(img, (fno * spec["cw"] * 10, 0))
        strip.save(os.path.join(PREVIEW, "fish_%s_zoom.png" % spec["name"]))

    # device mockup
    glyphs = load_glyphs()
    layers = []
    for spec in SPECIES:
        col, alpha = render_fish(spec, "swim", 1, 4)
        rgb = posterise_dither(col, levels=10, saturation=1.20)
        ax, ay, az = spec["anchor"]
        sxp, syp = project(np.array([ax, ay, az]), 240, 240, focal(240))
        layers.append((rgb, alpha, int(round(float(sxp) - spec["cw"] / 2)),
                       int(round(float(syp) - spec["ch"] / 2))))
    for anchor, seed in (((-0.40, 0.0, 0.04), 3), ((0.40, 0.0, 0.04), 9)):
        col, alpha = render_plant(24, 58, seed=seed, anchor=anchor)
        rgb = posterise_dither(col, levels=10, saturation=1.14)
        # Place the plant by projecting its root into the tank.
        sxp, syp = project(np.array(anchor), 240, 240, focal(240))
        x0 = int(round(float(sxp) - 24 / 2))
        y0 = int(round(float(syp))) - 58
        layers.append((rgb, alpha, x0, y0))
    screen = compose_screen(bd_pix, layers, glyphs)
    save_png(screen, os.path.join(PREVIEW, "screen_x3.png"), scale=3)
    save_png(screen, os.path.join(PREVIEW, "screen_x1.png"))

    # old versus new
    old_path = os.path.join(ASSETS, "fish_tank_preview.png")
    if os.path.exists(old_path):
        old = Image.open(old_path).convert("RGB")
        new = Image.open(os.path.join(PREVIEW, "screen_x1.png")).convert("RGB")
        cmp_img = Image.new("RGB", (484, 244), (6, 8, 12))
        cmp_img.paste(old, (0, 2))
        cmp_img.paste(new, (244, 2))
        cmp_img = cmp_img.resize((484 * 2, 244 * 2), Image.NEAREST)
        cmp_img.save(os.path.join(PREVIEW, "compare_old_new.png"))

    print("backdrop 240x184 RGB565      : %6d B" % (240 * 184 * 2))
    total = 240 * 184 * 2
    for si, spec in enumerate(SPECIES):
        per = spec["cw"] * spec["ch"] * 4
        n = (4 + 3) * 2
        total += per * n
        print("fish %d %2dx%2d ARGB8888 x%-2d : %6d B" % (si, spec["cw"], spec["ch"], n, per * n))
    plants = 2 * 20 * 48 * 4
    total += plants
    print("plants 20x48 ARGB8888 x2     : %6d B" % plants)
    print("TOTAL                        : %6d B (%.1f KB)" % (total, total / 1024.0))
    print("free in the 1MiB partition   : ~44000 B")
    print("previews written to", PREVIEW)


if __name__ == "__main__":
    main()
