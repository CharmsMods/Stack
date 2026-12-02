"""Check a Burst native Bayer DNG against an independent camera RAW at bright edges.

Requires Python with numpy, opencv-python, tifffile, and rawpy. The region is in
original held-out sensor coordinates (x y width height), before display rotation.
Geometry and the common exposure multiplier use green only. Red/blue measurements
are never interpolated. The output is sampled at their registered locations.
"""

import argparse
import contextlib
import hashlib
import json
from pathlib import Path

import cv2
import numpy as np
import rawpy
import tifffile


def save_figure(path, green, residuals):
    from PIL import Image, ImageDraw, ImageFilter

    luminance = np.log1p(100 * np.maximum(green, 0))
    luminance = np.uint8(np.clip(luminance / max(float(np.quantile(luminance, 0.995)), 0.01), 0, 1) * 255)
    base = Image.fromarray(luminance).convert("RGB")
    panels = [("Held-out green (log display)", base)]
    for channel, delta in residuals.items():
        # Dilate only the overlay in this overview so single CFA sites remain
        # legible when reduced. Numerical results always use individual sites.
        rgb = np.asarray(base).copy() // 3
        for sign, color in [(1, [255, 143, 52]), (-1, [69, 185, 255])]:
            with np.errstate(invalid="ignore"):
                strength = np.nan_to_num(np.clip(sign * delta / 0.02, 0, 1))
            alpha = Image.fromarray(np.uint8(strength * 255)).filter(ImageFilter.MaxFilter(3))
            mix = np.asarray(alpha)[..., None] / 255.0
            rgb = np.uint8(rgb * (1 - mix) + np.array(color) * mix)
        panels.append((channel + " residual", Image.fromarray(rgb)))
    width = min(460, base.width)
    height = round(width * base.height / base.width)
    out = Image.new("RGB", (len(panels) * width, height + 62), "#17191b")
    draw = ImageDraw.Draw(out)
    for i, (title, panel) in enumerate(panels):
        draw.text((i * width + 8, 8), title, fill="white")
        out.paste(panel.resize((width, height), Image.Resampling.LANCZOS), (i * width, 26))
    draw.text(
        (8, height + 34),
        "Orange = prediction brighter; blue = darker. Saturates at +/-2% of sensor range. Gray = background.",
        fill="white",
    )
    out.save(path)


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def robust_feature_image(values):
    log = np.log2(np.maximum(values, 0.0002))
    return cv2.createCLAHE(clipLimit=2).apply(np.uint8(np.clip((log + 13) * 16, 0, 255)))


def global_alignment(truth, predicted):
    sift = cv2.SIFT_create(nfeatures=2600)
    features = [sift.detectAndCompute(robust_feature_image(a), None) for a in (truth, predicted)]
    if any(d is None for _, d in features):
        raise ValueError("Insufficient green texture for registration")
    matches = cv2.BFMatcher().knnMatch(features[0][1], features[1][1], k=2)
    good = [pair[0] for pair in matches if len(pair) == 2 and pair[0].distance < 0.75 * pair[1].distance]
    if len(good) < 20:
        raise ValueError("Too few independent green correspondences")
    a = np.float32([features[0][0][m.queryIdx].pt for m in good])
    b = np.float32([features[1][0][m.trainIdx].pt for m in good])
    m, inliers = cv2.estimateAffinePartial2D(a, b, method=cv2.RANSAC, ransacReprojThreshold=1.5)
    if m is None or inliers.sum() < 20:
        raise ValueError("Unreliable global green registration")
    return m, int(inliers.sum())


def grid_sample(image, matrix, x, y, offset):
    # x/y are CFA-cell coordinates. A site's physical center depends on its parity.
    dx, dy = offset
    sx = matrix[0, 0] * (x + dx) + matrix[0, 1] * (y + dy) + matrix[0, 2] - dx
    sy = matrix[1, 0] * (x + dx) + matrix[1, 1] * (y + dy) + matrix[1, 2] - dy
    # Regions come from strided Bayer views. Materialize only the requested
    # neighborhood rather than copying an entire channel for every local fit.
    x0 = max(0, int(np.floor(sx.min())))
    x1 = min(image.shape[1], int(np.ceil(sx.max())) + 2)
    y0 = max(0, int(np.floor(sy.min())))
    y1 = min(image.shape[0], int(np.ceil(sy.max())) + 2)
    if x1 <= x0 or y1 <= y0:
        return np.full(sx.shape, np.nan, np.float32)
    return cv2.remap(
        image[y0:y1, x0:x1].astype("f4", copy=False),
        (sx - x0).astype("f4"),
        (sy - y0).astype("f4"),
        cv2.INTER_LINEAR,
        borderMode=cv2.BORDER_CONSTANT,
        borderValue=float("nan"),
    )


def correlation(a, b):
    av = a - a.mean()
    bv = b - b.mean()
    return float(np.sum(av * bv) / max(float(np.linalg.norm(av) * np.linalg.norm(bv)), 1e-9))


def register_green(cg, pg, region_xywh, green_offset, stride, raw_shape):
    left, top, width, height = region_xywh
    if (
        width <= 0
        or height <= 0
        or left < 0
        or top < 0
        or left + width > raw_shape[1]
        or top + height > raw_shape[0]
        or any(i % 2 for i in region_xywh)
    ):
        raise ValueError("Region must be inside the image with even Bayer coordinates and dimensions")
    try:
        coarse, n = global_alignment(cg, pg)
        seed = "global green feature matches"
    except ValueError:
        # A fog lamp can have almost no corners. Seed translation from this
        # neighborhood; the same two independent local checks still apply.
        margin = 24
        s = 2 * stride
        crop = np.s_[
            max(0, top // s - margin) : (top + height) // s + margin,
            max(0, left // s - margin) : (left + width) // s + margin,
        ]
        a, b = [robust_feature_image(z[crop]).astype("f4") for z in (cg, pg)]
        shift, confidence = cv2.phaseCorrelate(a, b, cv2.createHanningWindow(a.shape[::-1], cv2.CV_32F))
        if confidence < 0.08 or np.linalg.norm(shift) > min(a.shape) / 3:
            raise ValueError("Ambiguous green phase-correlation seed for the specified region")
        coarse = np.float64([[1, 0, shift[0]], [0, 1, shift[1]]])
        n = 0
        seed = "local green phase correlation"
    yy, xx = np.indices(cg.shape, dtype="f4")
    mapped = grid_sample(pg, coarse, xx, yy, (0, 0))
    refgrad = cv2.magnitude(cv2.Sobel(cg, -1, 1, 0) / 8, cv2.Sobel(cg, -1, 0, 1) / 8)
    flat = (cg > 0.012) & (cg < 0.6) & (refgrad < cg * 0.05) & (mapped > 1e-5) & np.isfinite(mapped)
    region = (
        (xx >= left / (2 * stride))
        & (xx < (left + width) / (2 * stride))
        & (yy >= top / (2 * stride))
        & (yy < (top + height) / (2 * stride))
    )
    ratios = cg[flat & ~region] / mapped[flat & ~region]
    gain_basis = "flat green outside the target region"
    if ratios.size < 200:
        # In a night scene the only usable highlight may lie inside the ROI.
        # Fit low-gradient green shoulders and exclude edges from calibration.
        # Blur only the fitting samples to reduce read noise.
        filt = cv2.GaussianBlur(cg, (0, 0), 1)
        aligned_green = cv2.GaussianBlur(mapped, (0, 0), 1)
        smooth_grad = cv2.magnitude(cv2.Sobel(filt, -1, 1, 0) / 8, cv2.Sobel(filt, -1, 0, 1) / 8)
        flat = (filt > 0.003) & (filt < 0.60) & (smooth_grad < 0.035 * filt) & (aligned_green > 1e-5)
        ratios = filt[flat] / aligned_green[flat]
        gain_basis = "low-gradient green including shoulders"
    if ratios.size < 200:
        raise ValueError("Insufficient reliable green samples for exposure")
    scale = float(np.median(ratios))
    quartiles = np.quantile(ratios, [0.25, 0.75])
    if quartiles[1] > np.sqrt(2) * quartiles[0] or not np.isfinite(scale):
        raise ValueError(
            "Exposure ratios vary by more than half a stop across the middle half of the samples"
        )
    matrix = coarse.copy()
    matrix[:, 2] *= stride
    # Coarse fit used physical coordinates of the first green plane as its origin.
    offset = np.array(green_offset)
    matrix[:, 2] += offset - matrix[:, :2] @ offset
    return (
        matrix,
        scale,
        {
            "alignmentSeed": seed,
            "globalGreenInliers": n,
            "exposureFitSites": len(ratios),
            "greenExposureGain": scale,
            "exposureFitBasis": gain_basis,
            "exposureRatioQuartiles": quartiles.tolist(),
        },
    )


def local_translation(base, prediction, margin):
    if not np.isfinite(prediction).all():
        return None
    # Fit log green structure in both directions to reject ambiguous shifts.
    a, b = [np.log(np.maximum(im, 0.001)) for im in (base, prediction)]
    criteria = (cv2.TERM_CRITERIA_COUNT | cv2.TERM_CRITERIA_EPS, 40, 0.0005)

    def fit(target, source):
        return cv2.findTransformECC(
            target, source, np.eye(2, 3, dtype="f4"), cv2.MOTION_TRANSLATION, criteria
        )[1]

    try:
        forward, reverse = fit(a, b), fit(b, a)
    except cv2.error:
        return None
    if np.linalg.norm(forward[:, 2]) > margin - 2 or np.linalg.norm(forward[:, 2] + reverse[:, 2]) > 0.30:
        return None
    return forward


def prediction_planes(args, peer):
    if peer:
        mosaic = peer.raw_image_visible
        channels = peer.raw_pattern.ravel()
        cfa = bytes("RGB".index(chr(peer.color_desc[c])) for c in channels)
        black = np.array(peer.black_level_per_channel)[channels]
        white = np.array(peer.camera_white_level_per_channel or [peer.white_level] * 4)[channels]
    else:
        with tifffile.TiffFile(args.dng) as tif:
            page = tif.pages[0]
            if int(page.photometric) != 32803 or page.ndim != 2:
                raise ValueError("A native camera CFA DNG is required")
            cfa = bytes(page.tags[33422].value)
            white = np.full(4, float(page.tags[50717].value))
            if any(page.tags[50714].value[::2]):
                raise ValueError("Expected zero black in the calibrated Burst DNG")
        black = np.zeros(4)
        mosaic = tifffile.memmap(args.dng, mode="r")

    return mosaic, cfa, black, white


def score(args, held, peer):
    mosaic, cfa, black, white = prediction_planes(args, peer)

    def normalized_prediction(values, i):
        return (values - float(black[i])) / float(white[i] - black[i])

    ref = held.raw_image_visible
    if ref.shape != mosaic.shape:
        raise ValueError("Held-out RAW and exported Bayer raster must have matching dimensions")
    pattern = held.raw_pattern
    colors = [chr(held.color_desc[i]) for i in pattern.flat]
    if bytes("RGB".index(c) for c in colors) != cfa or sorted(colors) != list("BGGR"):
        raise ValueError("Matching Bayer phases in sensor orientation are required")
    greens = [i for i, c in enumerate(colors) if c == "G"]
    blacks = np.asarray(held.black_level_per_channel)[pattern.ravel()]
    whites = np.asarray(held.camera_white_level_per_channel or [held.white_level] * 4)[pattern.ravel()]

    def normalize(v, i):
        return (v.astype("f4") - int(blacks[i])) / float(whites[i] - blacks[i])

    planes = [mosaic[i // 2 :: 2, i % 2 :: 2] for i in range(4)]
    obs = [ref[i // 2 :: 2, i % 2 :: 2] for i in range(4)]
    # A sample of one green phase every eight sensor pixels supports exposure
    # and coarse alignment. The other green phase independently checks local fit.
    g, check = greens
    stride = 4
    cg = normalize(obs[g][::stride, ::stride], g)
    pg = normalized_prediction(planes[g][::stride, ::stride].astype("f4"), g)
    green_offset = (g % 2 / 2, g // 2 / 2)
    matrix, scale, diagnostics = register_green(cg, pg, args.region, green_offset, stride, ref.shape)
    left, top, width, height = args.region
    h, w = height // 2, width // 2
    yy, xx = np.indices((h, w), dtype="f4")
    xx += left // 2
    yy += top // 2
    truth = [
        normalize(o[top // 2 : (top + height) // 2, left // 2 : (left + width) // 2], i)
        for i, o in enumerate(obs)
    ]
    projected_green = normalized_prediction(grid_sample(planes[g], matrix, xx, yy, green_offset), g) * scale
    edgesig = cv2.GaussianBlur(truth[g], (0, 0), 1.0)
    gradient = cv2.magnitude(cv2.Sobel(edgesig, -1, 1, 0) / 8, cv2.Sobel(edgesig, -1, 0, 1) / 8)
    edge = (edgesig > 0.015) & (gradient > np.maximum(0.001, 0.035 * edgesig))
    geom = np.zeros((h, w), bool)
    aligned = [np.full((h, w), np.nan, np.float32) for _ in range(4)]
    blocks, accepted = 0, 0
    tile, pad = 48, 12
    for y in range(pad, h - pad - tile + 1, tile):
        for x in range(pad, w - pad - tile + 1, tile):
            interior = np.s_[y : y + tile, x : x + tile]
            if np.count_nonzero(edge[interior]) < 8:
                continue
            blocks += 1
            area = np.s_[y - pad : y + tile + pad, x - pad : x + tile + pad]
            base = truth[g][area]
            pred = projected_green[area]
            warp = local_translation(base, pred, pad)
            if warp is None:
                continue
            cy, cx = np.indices((tile, tile), dtype="f4")
            cx += x + warp[0, 2]
            cy += y + warp[1, 2]
            # Compose the two geometric fits before resampling each output
            # sensor plane so red/blue predictions incur just one interpolation.
            pred = [
                normalized_prediction(
                    grid_sample(plane, matrix, cx + left // 2, cy + top // 2, (i % 2 / 2, i // 2 / 2)), i
                )
                * scale
                for i, plane in enumerate(planes)
            ]
            valid = (
                (truth[check][interior] > 0.003)
                & (truth[check][interior] < 0.94)
                & np.isfinite(pred[check])
            )
            if valid.sum() < 100:
                continue
            a = np.log(np.maximum(truth[check][interior][valid], 0.001))
            b = np.log(np.maximum(pred[check][valid], 0.001))
            if correlation(a, b) < 0.93:
                continue
            accepted += 1
            geom[interior] = True
            for i in range(4):
                aligned[i][interior] = pred[i]
    stats = {}
    residuals = {}
    for name, i in ((c, colors.index(c)) for c in "RB"):
        v = truth[i]
        eligible = geom & edge
        # Score only direct, unclipped measurements above a conservative black floor.
        mask = eligible & (v >= 0.005) & (v < 0.94) & np.isfinite(aligned[i])
        residuals[name] = np.where(mask, aligned[i] - v, np.nan)
        if mask.sum() < 20:
            stats[name] = {"sites": int(mask.sum()), "insufficient": True}
            continue
        d = (aligned[i] - v)[mask]
        stats[name] = {
            "sites": int(mask.sum()),
            "clippedOrNearWhite": int((eligible & (v >= 0.94)).sum()),
            "belowFloor": int((eligible & (v < 0.005)).sum()),
            "medianAbsolute": float(np.median(abs(d))),
            "p95Absolute": float(np.quantile(abs(d), 0.95)),
            "medianSigned": float(np.median(d)),
            "fractionAboveOnePercent": float((np.abs(d) > 0.01).mean()),
        }
        # Fixed held-out sensor coordinates identify the strongest discrepancy
        # for inspection; the p95 above is more robust than any one site.
        ry, rx = np.unravel_index(np.argmax(np.where(mask, np.abs(aligned[i] - v), -1)), v.shape)
        stats[name]["worst"] = {
            "xy": [int(left + 2 * rx + i % 2), int(top + 2 * ry + i // 2)],
            "predicted": float(aligned[i][ry, rx]),
            "observed": float(v[ry, rx]),
        }
    if args.figure:
        save_figure(args.figure, truth[g], residuals)
    if args.samples:
        np.savez_compressed(args.samples, **residuals)
    # The red and blue sites are neighbors in one Bayer cell. Ranking local
    # medians highlights coherent color disagreement while suppressing a lone
    # bad site. Never treat this as a direct same-pixel RGB measurement.
    red_blue = residuals["R"] - residuals["B"]
    valid_green = geom & edge & (truth[check] >= 0.005) & (truth[check] < 0.94)
    green_error = np.abs(aligned[check][valid_green] - truth[check][valid_green])
    regions = []
    for y in range(pad, h - pad - tile + 1, tile):
        for x in range(pad, w - pad - tile + 1, tile):
            chunk = red_blue[y : y + tile, x : x + tile]
            d = chunk[np.isfinite(chunk)]
            if d.size >= 24:
                regions.append(
                    {
                        "sensorXY": [left + 2 * x, top + 2 * y],
                        "size": 2 * tile,
                        "cells": int(d.size),
                        "medianRminusBError": float(np.median(d)),
                    }
                )
    regions.sort(key=lambda r: abs(r["medianRminusBError"]), reverse=True)
    return {
        "region": args.region,
        "reference": args.held_out.name,
        "product": str(args.dng or args.single_raw),
        "rawBlack": blacks.tolist(),
        "rawWhite": whites.tolist(),
        "predictionWhite": white.tolist(),
        **diagnostics,
        "edgeSites": int(edge.sum()),
        "greenValidatedEdgeSites": int((edge & geom).sum()),
        "assessedBlocks": blocks,
        "acceptedBlocks": accepted,
        "checkGreenSites": int(green_error.size),
        "checkGreenMedianAndP95Absolute": np.quantile(green_error, [0.5, 0.95]).tolist()
        if green_error.size
        else None,
        "channels": stats,
        "largestCoherentColorResiduals": regions[:3],
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("manifest", "held-out", "report"):
        parser.add_argument("--" + arg, type=Path, required=True)
    prediction = parser.add_mutually_exclusive_group(required=True)
    prediction.add_argument("--dng", type=Path, help="Native CFA product from the supplied merge manifest")
    prediction.add_argument(
        "--single-raw", type=Path, help="Separate camera RAW for a repeatability control"
    )
    parser.add_argument("--region", nargs=4, type=int, required=True, metavar=("X", "Y", "W", "H"))
    parser.add_argument("--figure", type=Path)
    parser.add_argument(
        "--samples", type=Path, help="Optional .npz of signed errors for matched-site comparisons"
    )
    args = parser.parse_args()
    sources = [Path(f) for f in json.loads(args.manifest.read_text(encoding="utf-8-sig"))["files"]]
    digest = sha(args.held_out)
    independent = sources + ([args.single_raw] if args.single_raw else [])
    if not sources or any(
        f.name.casefold() == args.held_out.name.casefold()
        or (f.stat().st_size == args.held_out.stat().st_size and sha(f) == digest)
        for f in independent
    ):
        raise ValueError("The held-out observation must be independent of every merge input")
    cv2.setNumThreads(1)
    cv2.setRNGSeed(1)
    peer = rawpy.imread(str(args.single_raw)) if args.single_raw else contextlib.nullcontext()
    with peer as comparison, rawpy.imread(str(args.held_out)) as held:
        result = score(args, held, comparison)
    result.update(heldOutSha256=digest, declaredMergeInputs=[f.name for f in sources])
    args.report.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result["channels"]))
