"""Verify that recovery rejects ambiguous and partially observed normal splits."""
from pathlib import Path
from types import SimpleNamespace
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from model_companions import Surface, recovered_corners


def check():
    points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
    flat = (0.0, 0.0, 1.0)
    split = (2**-15, 0.0, 1.0)
    target_triangles = [(i, 0, i) for i in (0, 1, 2, 0, 2, 3)]
    target_surface = Surface(0, [], [target_triangles])
    target = SimpleNamespace(positions=points, normals=[flat], surfaces=[target_surface])
    # Donor coordinates are translated and both triangles are reordered.
    donor = SimpleNamespace(positions=[(x+2, y, z) for x, y, z in points], normals=[flat, split])
    first = [(2, 0), (1, 0), (0, 0)]
    second = [(3, 0), (0, 1), (2, 0)]
    link = {"scale": 1, "rotation": [[1, 0, 0], [0, 1, 0], [0, 0, 1]],
            "translation": [-2, 0, 0], "donorSurfaces": [0]}
    donor.surfaces = [Surface(0, [], [second + first])]
    assert recovered_corners(target, target_surface, donor, link) == {0: flat, 3: split}
    donor.surfaces = [Surface(0, [], [first])]
    assert recovered_corners(target, target_surface, donor, link) == {}
    donor.surfaces = [Surface(0, [], [first + second + [(3, 0), (0, 0), (2, 0)]])]
    assert recovered_corners(target, target_surface, donor, link) == {}
    donor.surfaces = [Surface(0, [], [first + second])]
    donor.normals[1] = (2**-14, 0.0, 1.0)
    assert recovered_corners(target, target_surface, donor, link) == {}


if __name__ == "__main__":
    check()
