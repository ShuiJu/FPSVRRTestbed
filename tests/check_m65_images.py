"""Quantify M6.5 4x screenshot pairs and inspect the shipped meshes (NumPy, Pillow)."""

import argparse
import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image


def winding(path):
    data = path.read_bytes()
    if data[:8] != b"VRRMESH1":
        raise ValueError(f"Not a vrrmesh: {path}")
    nv, ni = struct.unpack_from("<II", data, 8)
    vertices = np.frombuffer(data, "<f4", nv * 8, 48).reshape(-1, 8).astype(float)
    tris = np.frombuffer(data, "<u4", ni, 48 + nv * 32).reshape(-1, 3)
    p = vertices[tris, :3]
    cross = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    normals = vertices[tris, 3:6].sum(axis=1)
    agreement = (cross * normals).sum(axis=1)
    area = np.linalg.norm(cross, axis=1)
    _, weld = np.unique(vertices[:, :3], return_inverse=True, axis=0)
    t = weld[tris]
    directed = np.column_stack((t.flatten(), np.roll(t, -1, axis=1).flatten()))
    directed = directed[directed[:, 0] != directed[:, 1]]
    _, edge, count = np.unique(np.sort(directed, axis=1), return_inverse=True, return_counts=True, axis=0)
    balance = np.bincount(edge, weights=np.sign(directed[:, 1] - directed[:, 0]))
    # Near fixed target, zero yaw/pitch. D3D viewport inverts Y and a positive
    # signed area in downward-Y screen coordinates means clockwise.
    view = p * (1.55 / 1.65) + [-1.7, -1.65, 5.0]
    facing = (normals * -view.mean(axis=1)).sum(axis=1)
    facing /= np.maximum(1e-12, np.linalg.norm(normals, axis=1) * np.linalg.norm(view.mean(axis=1), axis=1))
    front = (p.mean(axis=1)[:, 2] <= np.quantile(vertices[:, 2], .25)) & (facing > .6)
    reference = int(np.argmax(np.where(front, area, -1)))
    if not front[reference]:
        raise ValueError(f"Missing front-facing reference: {path}")
    screen = view[reference, :, :2] / view[reference, :, 2, None] * [1, -1]
    a, b = screen[1:] - screen[0]
    return dict(triangles=len(tris), normal_positive=int((agreement > 0).sum()),
                normal_negative=int((agreement < 0).sum()),
                opposite_area_pct=float(100 * area[agreement < 0].sum() / area.sum()),
                welded_boundary_edges=int((count == 1).sum()),
                welded_manifold_edges_same_direction=int(((count == 2) & (balance != 0)).sum()),
                welded_nonmanifold_edges=int((count > 2).sum()),
                exterior_reference_triangle=reference, clockwise=bool(a[0] * b[1] > a[1] * b[0]))


def inspect(directory, assets):
    def image(stem):
        with Image.open(directory / f"{stem}.png") as png:
            return np.asarray(png.convert("RGB"), dtype=np.int16)

    def compare(stem):
        n, b = (image(f"{stem}_{mode}_id").any(axis=2) for mode in ("none", "back"))
        roi = n | b
        color_delta = np.abs(image(stem + "_none") - image(stem + "_back")).max(axis=2)
        changed = int((roi & (color_delta > 1)).sum())
        holes = int((n & ~b).sum())
        pixels = int(roi.sum())
        percent = 100 * changed / pixels
        return dict(roi=pixels, changed=changed, gt1_lsb_pct=percent, silhouette_lost=holes,
                    silhouette_added=int((b & ~n).sum()), pixel_gate=holes == 0 and percent <= .01)

    result = {"assets": {}, "visibility": {}}
    for team, mesh in (("ct", "ct_sas"), ("t", "t_phoenix")):
        poses = {pose: compare(f"m65_{team}" + ("" if pose == "base" else f"_{pose}"))
                 for pose in ("base", "door", "side", "left", "right", "door_legacy")}
        result["assets"][team] = dict(winding=winding(assets / f"{mesh}.vrrmesh"), poses=poses,
                                      pixel_gate=all(p["pixel_gate"] for p in poses.values()))
    for pose in ("door", "side", "left", "right"):
        stem = f"m65_{pose}"
        mask = "m65_mask" if pose == "door" else stem + "_id"
        current, legacy = image(mask), image(mask + "_legacy")
        far = legacy[:, :, 0] > legacy[:, :, 1]
        far_current = current[:, :, 0] > current[:, :, 1]
        delta = np.abs(image(stem) - image(stem + "_legacy")).max(axis=2) > 1
        y, x = np.where(far)
        h, w = far.shape
        result["visibility"][pose] = dict(experiment_far_pixels=int(far_current.sum()),
            legacy_far_pixels=int(far.sum()), color_gt1_lsb_pixels=int(delta.sum()),
            changed_outside_legacy_far=int((delta & ~far).sum()),
            near_mid_mask_changed=int((current[:, :, 1] != legacy[:, :, 1]).sum()),
            legacy_far_bbox_xyxy=[int(x.min()), int(y.min()), int(x.max()), int(y.max())] if x.size else None,
            far_confined_to_center_gap=bool(np.all(abs(x - w / 2) < w * .006)
                                          and np.all(abs(y - h / 2) < h * .01)) if x.size else None)
    visibility = result["visibility"]
    result["visibility_gate"] = (visibility["door"]["far_confined_to_center_gap"] and
        all(not (v["experiment_far_pixels"] or v["changed_outside_legacy_far"] or v["near_mid_mask_changed"])
            for v in visibility.values()))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--assets", type=Path, default=Path(__file__).resolve().parents[1] / "assets/agents")
    args = parser.parse_args()
    result = inspect(args.directory, args.assets)
    print(json.dumps(result, indent=2))  # independent CT/T failures are expected to retain NONE
    return 0 if result["visibility_gate"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
