#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build data/maps.json, the World Circuits maps of the web page.

    python3 tools/maps.py <folder with ne_110m_land.json and ne_50m_land.json>

The two files are Natural Earth land polygons as GeoJSON (public domain, naturalearthdata.com). The dots sit at a track's real
coordinates; made-up tracks and the name plates sit about where the game's own maps have them.
All sizes are in pixels of the page's 1920 x 1080 stage."""
import json
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FULL = (-228, 60, 2148, 1080)  # the stage is up to 228 wider on both sides
MAP_W, MAP_TOP = 840, 62  # the plates below are given on a map 840 wide that starts at y 62

# Track as in data/world_circuits.json: name, country, latitude, longitude, plate x, plate y
EUROPE = {
    "Brands Hatch": ("Brands Hatch", "UK", 51.36, .26, 318, 95),
    "Goodwood Motor Circuit": ("Goodwood", "UK", 50.86, -.76, 180, 130),
    "Circuit de Spa-Francorchamps": ("Spa-Francorchamps", "Belgium", 50.44, 5.97, 470, 97),
    "Nürburgring": ("Nürburgring", "Germany", 50.33, 6.94, 500, 136),
    "Circuit de la Sarthe": ("Circuit de la Sarthe", "France", 47.95, .21, 150, 186),
    "Alsace": ("Alsace", "France", 48.1, 7.2, 345, 166),
    "Deep Forest Raceway": ("Deep Forest Raceway", "Switzerland", 47.1, 7.6, 525, 176),
    "Eiger Nordwand": ("Eiger Nordwand", "Switzerland", 46.58, 8.0, 350, 203),
    "Red Bull Ring": ("Red Bull Ring", "Austria", 47.22, 14.76, 690, 206),
    "Autodrome Lago Maggiore": ("Lago Maggiore", "Italy", 45.95, 8.6, 335, 240),
    "Autodromo Nazionale Monza": ("Monza", "Italy", 45.62, 9.28, 520, 243),
    "Circuit de Sainte-Croix": ("Sainte-Croix", "France", 43.7, 5.4, 232, 268),
    "Dragon Trail": ("Dragon Trail", "Croatia", 43.4, 16.4, 710, 282),
    "Circuit de Barcelona-Catalunya": ("Barcelona-Catalunya", "Spain", 41.57, 2.26, 110, 300),
    "Sardegna": ("Sardegna", "Italy", 40.5, 8.6, 520, 330),
    "Yas Marina Circuit": ("Yas Marina", "Abu Dhabi", 24.47, 54.6, 780, 352),
}
AMERICAS = {
    "Blue Moon Bay Speedway": ("Blue Moon Bay Speedway", "USA", 39.6, -123.6, 150, 96),
    "Lake Louise": ("Lake Louise", "Canada", 51.4, -116.2, 350, 72),
    "WeatherTech Raceway Laguna Seca": ("Laguna Seca", "USA", 36.58, -121.75, 140, 140),
    "Trial Mountain Circuit": ("Trial Mountain Circuit", "USA", 38.6, -119.6, 330, 150),
    "Colorado Springs": ("Colorado Springs", "USA", 38.8, -104.8, 470, 112),
    "Watkins Glen International": ("Watkins Glen", "USA", 42.34, -76.93, 700, 140),
    "Circuit Gilles-Villeneuve": ("Gilles-Villeneuve", "Canada", 45.5, -73.53, 690, 84),
    "Michelin Raceway Road Atlanta": ("Road Atlanta", "USA", 34.15, -83.82, 640, 186),
    "Grand Valley": ("Grand Valley", "USA", 36.2, -121.6, 140, 208),
    "Willow Springs International Raceway": ("Willow Springs", "USA", 34.87, -118.26, 360, 206),
    "Northern Isle Speedway": ("Northern Isle Speedway", "USA", 35.3, -93.5, 610, 240),
    "Special Stage Route X": ("Special Stage Route X", "USA", 32.8, -115.6, 215, 262),
    "Fishermans Ranch": ("Fishermans Ranch", "USA", 31.5, -109.5, 440, 296),
    "Daytona International Speedway": ("Daytona", "USA", 29.19, -81.07, 715, 296),
    "Autódromo de Interlagos": ("Interlagos", "Brazil", -23.7, -46.7, 185, 335),
}
ASIA = {
    "High Speed Ring": ("High Speed Ring", "Japan", 43.2, 142.6, 672, 92),
    "Kyoto Driving Park": ("Kyoto Driving Park", "Japan", 35.3, 135.5, 370, 200),
    "Broad Bean Raceway": ("Broad Bean Raceway", "Japan", 35.0, 135.2, 360, 245),
    "Tsukuba Circuit": ("Tsukuba Circuit", "Japan", 36.15, 139.92, 590, 205),
    "Tokyo Expressway": ("Tokyo Expressway", "Japan", 35.65, 139.75, 592, 250),
    "Fuji International Speedway": ("Fuji Speedway", "Japan", 35.37, 138.93, 530, 300),
    "Suzuka Circuit": ("Suzuka Circuit", "Japan", 34.84, 136.54, 330, 322),
    "Autopolis International Racing Course": ("Autopolis", "Japan", 33.04, 131.03, 130, 318),
    "Mount Panorama Circuit": ("Mount Panorama", "Australia", -33.45, 149.55, 700, 290),
}
# latitude, longitude and the place on the 840 wide map: what the projection of each map is fitted to
FIT_EUROPE = [(47.95, .21, 255, 168), (41.57, 2.26, 231, 289), (47.22, 14.76, 588, 203), (43.4, 16.4, 645, 283),
              (40.5, 8.6, 423, 333), (51.36, .26, 285, 126), (50.33, 6.94, 420, 138), (45.62, 9.28, 445, 217)]
FIT_AMERICAS = [(36.4, -121.8, 215, 204), (38.8, -104.8, 435, 168), (34.15, -83.82, 690, 212), (29.19, -81.07, 758, 278),
                (42.34, -76.93, 765, 100), (34.87, -118.26, 266, 240), (51.4, -116.2, 312, 48)]
FIT_ASIA = [(34.84, 136.54, 367, 292), (33.04, 131.03, 125, 343), (35.37, 138.93, 468, 290), (36.15, 139.92, 514, 258),
            (43.2, 142.6, 720, 72)]


def mercator(lat):
    return math.degrees(math.log(math.tan(math.pi / 4 + math.radians(lat) / 2)))


def stage(x, y):
    return x * 1920 / MAP_W, 150 + (y - MAP_TOP) * 2.02


def fitted(points):
    """Least squares affine from longitude and mercator latitude to the given places."""
    rows = [[lon, mercator(lat), 1] for lat, lon, _, _ in points]
    square = [[sum(r[i] * r[j] for r in rows) for j in range(3)] for i in range(3)]
    found = []
    for axis in (2, 3):
        m = [square[i][:] + [sum(r[i] * p[axis] for r, p in zip(rows, points))] for i in range(3)]
        for i in range(3):
            pivot = max(range(i, 3), key=lambda r: abs(m[r][i]))
            m[i], m[pivot] = m[pivot], m[i]
            for r in range(3):
                if r != i:
                    f = m[r][i] / m[i][i]
                    m[r] = [a - f * b for a, b in zip(m[r], m[i])]
        found.append([m[i][3] / m[i][i] for i in range(3)])
    return lambda lat, lon: stage(*(t[0] * lon + t[1] * mercator(lat) + t[2] for t in found))


def centred(lon0, lat0, scale, x0, y0):
    return lambda lat, lon: (x0 + (lon - lon0) * scale, y0 - (mercator(lat) - mercator(lat0)) * scale)


def land(folder, name, project, box, tolerance, span):
    """The land in span (lon, lat, lon, lat) as one SVG path with whole, relative steps."""
    x0, y0, x1, y1 = box
    out = []
    for feature in json.loads((folder / f"{name}.json").read_text(encoding="utf-8"))["features"]:
        g = feature["geometry"]
        for ring in (p[0] for p in (g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]])):
            if not any(span[0] <= lon <= span[2] and span[1] <= lat <= span[3] for lon, lat in ring):
                continue
            points = []
            for lon, lat in ring:
                x, y = project(max(-80, min(83, lat)), lon)
                x, y = round(max(x0 - 60, min(x1 + 60, x))), round(max(y0 - 60, min(y1 + 60, y)))
                if not points or abs(x - points[-1][0]) + abs(y - points[-1][1]) > tolerance:
                    points.append((x, y))
            if len(points) > 3:
                steps = [f"{b[0] - a[0]} {b[1] - a[1]}" for a, b in zip(points, points[1:])]
                out.append(f"M{points[0][0]} {points[0][1]}l" + " ".join(steps).replace(" -", "-") + "z")
    return "".join(out)


def tracks(places, project, own, races, prizes):
    out = []
    for key, (name, country, lat, lon, px, py) in places.items():
        found = []
        for race, e in races.items():
            if re.split(r" - | \(", e["track"])[0] == key:
                layout = e["track"][len(key):].strip(" -").strip("()") or "Full course"
                found.append([int(race), e["name"], layout, e["pp"] or 0, round(e["minutes"] or 0)])
        assert found, key
        found.sort(key=lambda r: (prizes[str(r[0])], r[0]))
        x, y = own.get(key, project)(lat, lon)
        lx, ly = stage(px, py)
        out.append([name, country, round(x), round(y), round(lx), round(ly), found])
    return out


def main():
    folder = Path(sys.argv[1])
    races = json.loads((ROOT / "data/world_circuits.json").read_text(encoding="utf-8"))["events"]
    balance = json.loads((ROOT / "data/balance.json").read_text(encoding="utf-8"))["events"]
    prizes = {k: balance.get(k, e["prize"]) for k, e in races.items()}
    europe, americas, asia = fitted(FIT_EUROPE), fitted(FIT_AMERICAS), fitted(FIT_ASIA)
    brazil, australia, emirates = centred(-46.7, -23.7, 9, 300, 690), centred(149.5, -33.4, 11, 1790, 650), centred(54.6, 24.5, 9, 1610, 735)

    def inset(x, y, w, h, project, name, span):
        return [x, y, w, h, land(folder, name, project, (x, y, x + w, y + h), 2, span)]

    def region(key, title, places, project, own, span, insets):
        return {"key": key, "name": title, "land": land(folder, "ne_50m_land", project, FULL, 3, span),
                "insets": insets, "tracks": tracks(places, project, own, races, prizes)}

    maps = {
        "world": land(folder, "ne_110m_land", lambda lat, lon: (960 + lon * 5.15, 640 - mercator(lat) * 5.15), FULL, 3, (-180, -60, 180, 84)),
        "regions": [
            region("am", "Americas", AMERICAS, americas, {"Autódromo de Interlagos": brazil}, (-140, 10, -52, 65),
                   [inset(0, 540, 560, 300, brazil, "ne_110m_land", (-82, -56, -34, 12))]),
            region("eu", "Europe-Middle East", EUROPE, europe, {"Yas Marina Circuit": emirates}, (-20, 28, 40, 66),
                   [inset(1460, 640, 460, 160, emirates, "ne_50m_land", (30, 8, 75, 42))]),
            region("as", "Asia-Oceania", ASIA, asia, {"Mount Panorama Circuit": australia}, (118, 26, 158, 56),
                   [inset(1440, 500, 480, 340, australia, "ne_110m_land", (112, -44, 154, -10))]),
        ],
    }
    placed = [r[0] for region_ in maps["regions"] for t in region_["tracks"] for r in t[6]]
    assert sorted(placed) == sorted(map(int, races)), "every race needs one place on a map"
    (ROOT / "data/maps.json").write_text(json.dumps(maps, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8", newline="\n")
    print(len(placed), "races on", sum(len(r["tracks"]) for r in maps["regions"]), "tracks")


if __name__ == "__main__":
    main()
