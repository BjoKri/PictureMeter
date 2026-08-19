#!/usr/bin/env python3
"""Generate a two-piece case for the KUONGSHUN ESP32-CAM V2.0.

Revision 3 uses the user's measured component positions and heights. A physical
fit test showed that the PCB is 6.3 mm longer than the 40.5 mm stated by Elkim,
giving an actual outline of 46.8 x 27.0 mm. All units are millimetres.
"""

from __future__ import annotations

import math
import struct
from pathlib import Path


OUT = Path(__file__).resolve().parent

# Measured / published module envelope.
PCB_LENGTH = 46.8
PCB_WIDTH = 27.0
TOTAL_MODULE_HEIGHT = 13.7
PIN_TO_PCB_UNDERSIDE = 10.1

# Case geometry.
PCB_MARGIN = 2.5
OUTER_X = PCB_LENGTH + 2 * PCB_MARGIN
OUTER_Y = PCB_WIDTH + 2 * PCB_MARGIN
FLOOR = 2.0
WALL = 2.0
PIN_CLEARANCE = 0.6
BASE_HEIGHT = 17.0
LID_THICKNESS = 2.0
LIP_DEPTH = 2.0
STANDOFF_TOP = FLOOR + PIN_CLEARANCE + PIN_TO_PCB_UNDERSIDE
ASSEMBLED_HEIGHT = BASE_HEIGHT + LID_THICKNESS

# Coordinates use the antenna end as -X, USB-C end as +X and the LED-side
# long edge as +Y. PCB origin inside the case is (2.5, 2.5).
PCB_X0 = PCB_MARGIN
PCB_Y0 = PCB_MARGIN

# User measurements are to the nearest component edge from the USB-C/top end.
# Lens: diameter 7.0, 5.9 from top, centred across the 27 mm board.
LENS_DIAMETER = 7.0
LENS_CENTER_FROM_USB = 5.9 + LENS_DIAMETER / 2
LENS_CX = PCB_X0 + PCB_LENGTH - LENS_CENTER_FROM_USB
LENS_CY = PCB_Y0 + PCB_WIDTH / 2
LENS_OPENING_DIAMETER = 8.2

# LED: 4.5 along the board length, 3.4 across it; gaps 7.0 from the
# USB-C/top end and 1.2 from the nearest long side.
LED_LENGTH = 4.5
LED_WIDTH = 3.4
LED_CENTER_FROM_USB = 7.0 + LED_LENGTH / 2
LED_CENTER_FROM_SIDE = 1.2 + LED_WIDTH / 2
LED_CX = PCB_X0 + PCB_LENGTH - LED_CENTER_FROM_USB
LED_CY = PCB_Y0 + PCB_WIDTH - LED_CENTER_FROM_SIDE
LED_OPENING_X = 5.3
LED_OPENING_Y = 4.2


def mesh_union_of_boxes(boxes):
    """Return an exterior triangle mesh for the union of axis-aligned boxes."""
    xs = sorted({v for b in boxes for v in (b[0], b[1])})
    ys = sorted({v for b in boxes for v in (b[2], b[3])})
    zs = sorted({v for b in boxes for v in (b[4], b[5])})

    occupied = set()
    for ix in range(len(xs) - 1):
        cx = (xs[ix] + xs[ix + 1]) / 2
        for iy in range(len(ys) - 1):
            cy = (ys[iy] + ys[iy + 1]) / 2
            for iz in range(len(zs) - 1):
                cz = (zs[iz] + zs[iz + 1]) / 2
                if any(
                    x0 < cx < x1 and y0 < cy < y1 and z0 < cz < z1
                    for x0, x1, y0, y1, z0, z1 in boxes
                ):
                    occupied.add((ix, iy, iz))

    triangles = []

    def quad(a, b, c, d):
        triangles.append((a, b, c))
        triangles.append((a, c, d))

    for ix, iy, iz in occupied:
        x0, x1 = xs[ix], xs[ix + 1]
        y0, y1 = ys[iy], ys[iy + 1]
        z0, z1 = zs[iz], zs[iz + 1]

        if (ix - 1, iy, iz) not in occupied:  # -X
            quad((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0))
        if (ix + 1, iy, iz) not in occupied:  # +X
            quad((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1))
        if (ix, iy - 1, iz) not in occupied:  # -Y
            quad((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1))
        if (ix, iy + 1, iz) not in occupied:  # +Y
            quad((x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0))
        if (ix, iy, iz - 1) not in occupied:  # -Z
            quad((x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0))
        if (ix, iy, iz + 1) not in occupied:  # +Z
            quad((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))

    return triangles


def write_binary_stl(path: Path, triangles, name: str):
    header = name.encode("ascii", "replace")[:80].ljust(80, b"\0")
    with path.open("wb") as f:
        f.write(header)
        f.write(struct.pack("<I", len(triangles)))
        for a, b, c in triangles:
            ux, uy, uz = (b[i] - a[i] for i in range(3))
            vx, vy, vz = (c[i] - a[i] for i in range(3))
            nx = uy * vz - uz * vy
            ny = uz * vx - ux * vz
            nz = ux * vy - uy * vx
            length = math.sqrt(nx * nx + ny * ny + nz * nz) or 1.0
            normal = (nx / length, ny / length, nz / length)
            f.write(struct.pack("<12fH", *normal, *a, *b, *c, 0))


def translate(triangles, dx=0.0, dy=0.0, dz=0.0):
    return [
        tuple((x + dx, y + dy, z + dz) for x, y, z in tri)
        for tri in triangles
    ]


def bounds(triangles):
    points = [p for tri in triangles for p in tri]
    return tuple(
        (min(p[i] for p in points), max(p[i] for p in points)) for i in range(3)
    )


def edge_report(triangles):
    counts = {}
    for tri in triangles:
        for i in range(3):
            a, b = tri[i], tri[(i + 1) % 3]
            key = tuple(sorted((a, b)))
            counts[key] = counts.get(key, 0) + 1
    boundary = sum(v == 1 for v in counts.values())
    nonmanifold = sum(v > 2 for v in counts.values())
    return boundary, nonmanifold


def base_mesh():
    # Tool-access holes below BOOT and RESET. Locations are mapped from the
    # supplied rear photo; the openings are intentionally generous.
    button_openings = (
        (OUTER_X - 6.5, OUTER_X - WALL, 6.3, 9.9),
        (OUTER_X - 6.5, OUTER_X - WALL, 22.3, 26.0),
    )
    xs = sorted({0.0, OUTER_X, *(v for o in button_openings for v in o[:2])})
    ys = sorted({0.0, OUTER_Y, *(v for o in button_openings for v in o[2:])})
    boxes = []
    for x0, x1 in zip(xs, xs[1:]):
        for y0, y1 in zip(ys, ys[1:]):
            cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
            if not any(
                ox0 < cx < ox1 and oy0 < cy < oy1
                for ox0, ox1, oy0, oy1 in button_openings
            ):
                boxes.append((x0, x1, y0, y1, 0, FLOOR))

    # Perimeter walls. The +X wall has a 12 x 6.5 mm USB-C opening.
    inner_x = OUTER_X - WALL
    boxes.extend(
        [
            (0, WALL, 0, OUTER_Y, 0, BASE_HEIGHT),
            (0, OUTER_X, 0, WALL, 0, BASE_HEIGHT),
            (0, OUTER_X, OUTER_Y - WALL, OUTER_Y, 0, BASE_HEIGHT),
            (inner_x, OUTER_X, 0, 10.0, 0, BASE_HEIGHT),
            (inner_x, OUTER_X, 22.0, OUTER_Y, 0, BASE_HEIGHT),
            (inner_x, OUTER_X, 10.0, 22.0, 0, 8.5),
            (inner_x, OUTER_X, 10.0, 22.0, 15.0, BASE_HEIGHT),
        ]
    )

    # Four standoffs beneath the PCB holes. The 2.1 mm square pilot openings
    # suit short M2 self-tapping screws and avoid unsupported circular bridges.
    hole_offset = 1.75
    centers = (
        (PCB_X0 + hole_offset, PCB_Y0 + hole_offset),
        (PCB_X0 + PCB_LENGTH - hole_offset, PCB_Y0 + hole_offset),
        (PCB_X0 + hole_offset, PCB_Y0 + PCB_WIDTH - hole_offset),
        (PCB_X0 + PCB_LENGTH - hole_offset, PCB_Y0 + PCB_WIDTH - hole_offset),
    )
    outer = 2.2
    inner = 1.05
    for cx, cy in centers:
        boxes.extend(
            [
                (cx - outer, cx - inner, cy - outer, cy + outer, FLOOR, STANDOFF_TOP),
                (cx + inner, cx + outer, cy - outer, cy + outer, FLOOR, STANDOFF_TOP),
                (cx - inner, cx + inner, cy - outer, cy - inner, FLOOR, STANDOFF_TOP),
                (cx - inner, cx + inner, cy + inner, cy + outer, FLOOR, STANDOFF_TOP),
            ]
        )
    return mesh_union_of_boxes(boxes)


def _stepped_circle_coordinates(center, radius, step=0.25):
    count = math.ceil((2 * radius) / step)
    start = center - radius
    return [round(start + i * (2 * radius / count), 6) for i in range(count + 1)]


def lid_mesh():
    # A 0.25 mm stepped approximation prints as a round 8.2 mm lens opening
    # with a typical 0.4 mm nozzle, while keeping the STL watertight without
    # external boolean-mesh dependencies.
    radius = LENS_OPENING_DIAMETER / 2
    circle_xs = _stepped_circle_coordinates(LENS_CX, radius)
    circle_ys = _stepped_circle_coordinates(LENS_CY, radius)
    led_x0 = LED_CX - LED_OPENING_X / 2
    led_x1 = LED_CX + LED_OPENING_X / 2
    led_y0 = LED_CY - LED_OPENING_Y / 2
    led_y1 = LED_CY + LED_OPENING_Y / 2

    # Lip coordinates are included in the global grid so all shared surfaces
    # are triangulated consistently by mesh_union_of_boxes.
    lip_x0, lip_x1 = WALL + 0.25, OUTER_X - WALL - 0.25
    lip_y0, lip_y1 = WALL + 0.25, OUTER_Y - WALL - 0.25
    lip_t = 1.2
    xs = sorted(
        {
            0.0,
            OUTER_X,
            led_x0,
            led_x1,
            lip_x0,
            lip_x0 + lip_t,
            lip_x1 - lip_t,
            lip_x1,
            *circle_xs,
        }
    )
    ys = sorted(
        {
            0.0,
            OUTER_Y,
            led_y0,
            led_y1,
            lip_y0,
            lip_y0 + lip_t,
            lip_y1 - lip_t,
            lip_y1,
            9.75,
            22.25,
            *circle_ys,
        }
    )

    boxes = []
    for x0, x1 in zip(xs, xs[1:]):
        for y0, y1 in zip(ys, ys[1:]):
            cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
            in_lens = (cx - LENS_CX) ** 2 + (cy - LENS_CY) ** 2 < radius**2
            in_led = led_x0 < cx < led_x1 and led_y0 < cy < led_y1
            if not in_lens and not in_led:
                boxes.append((x0, x1, y0, y1, 0, LID_THICKNESS))

    # Two-millimetre press-fit lip. The USB-C side is split so the lip cannot
    # touch the connector. With the case assembled, the lip stays above the PCB.
    lip_z1 = LID_THICKNESS + LIP_DEPTH
    boxes.extend(
        [
            (lip_x0, lip_x0 + lip_t, lip_y0, lip_y1, LID_THICKNESS, lip_z1),
            (lip_x1 - lip_t, lip_x1, lip_y0, 9.75, LID_THICKNESS, lip_z1),
            (lip_x1 - lip_t, lip_x1, 22.25, lip_y1, LID_THICKNESS, lip_z1),
            (lip_x0, lip_x1, lip_y0, lip_y0 + lip_t, LID_THICKNESS, lip_z1),
            (lip_x0, lip_x1, lip_y1 - lip_t, lip_y1, LID_THICKNESS, lip_z1),
        ]
    )
    return mesh_union_of_boxes(boxes)


def render_preview(base, lid):
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.patches import Circle, Rectangle
    from mpl_toolkits.mplot3d.art3d import Poly3DCollection

    fig = plt.figure(figsize=(14, 6), dpi=160)
    ax = fig.add_subplot(121, projection="3d")
    shift = OUTER_X + 8
    lid_shifted = translate(lid, dx=shift)
    ax.add_collection3d(
        Poly3DCollection(
            base,
            facecolor="#356e9d",
            edgecolor="#18384f",
            linewidth=0.03,
            alpha=0.96,
        )
    )
    ax.add_collection3d(
        Poly3DCollection(
            lid_shifted,
            facecolor="#e28c36",
            edgecolor="#6f3c13",
            linewidth=0.02,
            alpha=0.96,
        )
    )
    ax.set_xlim(-2, 2 * OUTER_X + 10)
    ax.set_ylim(-2, OUTER_Y + 4)
    ax.set_zlim(0, 21)
    ax.set_box_aspect((2 * OUTER_X + 12, OUTER_Y + 6, 28))
    ax.view_init(elev=30, azim=-58)
    ax.set_title("KUONGSHUN ESP32-CAM V2.0 case — revision 3")
    ax.set_xlabel("mm")
    ax.set_ylabel("mm")
    ax.set_zlabel("mm")

    ax2 = fig.add_subplot(122)
    ax2.add_patch(
        Rectangle((0, 0), OUTER_X, OUTER_Y, facecolor="#e28c36", edgecolor="#6f3c13", linewidth=1.5)
    )
    ax2.add_patch(
        Rectangle(
            (PCB_X0, PCB_Y0),
            PCB_LENGTH,
            PCB_WIDTH,
            fill=False,
            edgecolor="#18384f",
            linestyle="--",
            linewidth=1.2,
            label=f"{PCB_LENGTH:.1f} x {PCB_WIDTH:.0f} mm PCB",
        )
    )
    ax2.add_patch(
        Circle(
            (LENS_CX, LENS_CY),
            LENS_OPENING_DIAMETER / 2,
            facecolor="white",
            edgecolor="#6f3c13",
            linewidth=1.2,
        )
    )
    ax2.add_patch(
        Rectangle(
            (LED_CX - LED_OPENING_X / 2, LED_CY - LED_OPENING_Y / 2),
            LED_OPENING_X,
            LED_OPENING_Y,
            facecolor="white",
            edgecolor="#6f3c13",
            linewidth=1.2,
        )
    )
    ax2.annotate(
        "Lens opening\n8.2 mm diameter",
        xy=(LENS_CX, LENS_CY),
        xytext=(14, 10),
        arrowprops={"arrowstyle": "->", "color": "#18384f"},
        color="#18384f",
        fontsize=9,
    )
    ax2.annotate(
        "LED opening\n5.3 x 4.2 mm",
        xy=(LED_CX, LED_CY),
        xytext=(16, 29.5),
        arrowprops={"arrowstyle": "->", "color": "#18384f"},
        color="#18384f",
        fontsize=9,
    )
    ax2.annotate(
        "USB-C end",
        xy=(OUTER_X, OUTER_Y / 2),
        xytext=(OUTER_X - 11, OUTER_Y / 2),
        arrowprops={"arrowstyle": "->", "color": "#18384f"},
        ha="right",
        va="center",
        color="#18384f",
        fontsize=9,
    )
    ax2.set_xlim(-1, OUTER_X + 1)
    ax2.set_ylim(-1, OUTER_Y + 1)
    ax2.set_aspect("equal")
    ax2.set_title("Lid, viewed from outside")
    ax2.set_xlabel("mm")
    ax2.set_ylabel("mm")
    ax2.legend(loc="lower left", frameon=False, fontsize=9)
    fig.tight_layout()
    fig.savefig(OUT / "preview.png", bbox_inches="tight")
    plt.close(fig)


def main():
    base = base_mesh()
    lid = lid_mesh()
    combined = base + translate(lid, dx=OUTER_X + 8)

    write_binary_stl(
        OUT / "kuongshun_esp32cam_v2_base.stl",
        base,
        "KUONGSHUN ESP32CAM V2 rev3 base",
    )
    write_binary_stl(
        OUT / "kuongshun_esp32cam_v2_lid.stl",
        lid,
        "KUONGSHUN ESP32CAM V2 rev3 lid",
    )
    write_binary_stl(
        OUT / "kuongshun_esp32cam_v2_print_together.stl",
        combined,
        "KUONGSHUN ESP32CAM V2 rev3 base and lid",
    )
    render_preview(base, lid)

    print(
        f"input: pcb={PCB_LENGTH}x{PCB_WIDTH}, module_height={TOTAL_MODULE_HEIGHT}, "
        f"pin_height={PIN_TO_PCB_UNDERSIDE}"
    )
    print(
        f"case: outside={OUTER_X}x{OUTER_Y}x{ASSEMBLED_HEIGHT}, "
        f"standoff_top={STANDOFF_TOP}, top_clearance="
        f"{BASE_HEIGHT - (FLOOR + PIN_CLEARANCE + TOTAL_MODULE_HEIGHT):.1f}"
    )
    print(
        f"openings: lens_center=({LENS_CX:.2f},{LENS_CY:.2f}) "
        f"diameter={LENS_OPENING_DIAMETER}, led_center=({LED_CX:.2f},{LED_CY:.2f}) "
        f"size={LED_OPENING_X}x{LED_OPENING_Y}"
    )
    for name, mesh in (("base", base), ("lid", lid), ("combined", combined)):
        boundary, nonmanifold = edge_report(mesh)
        print(
            f"{name}: triangles={len(mesh)}, bounds={bounds(mesh)}, "
            f"boundary_edges={boundary}, nonmanifold_edges={nonmanifold}"
        )


if __name__ == "__main__":
    main()
