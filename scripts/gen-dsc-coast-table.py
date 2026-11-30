#!/usr/bin/env python3
# gen-dsc-coast-table.py — builds android/app/src/main/cpp/vibe_dsc_coast_table.h (the DSC COAST STATIONS map layer's
# table, vibe_dsc_coast.h) from the IMO GMDSS MASTER PLAN, GMDSS.1/Circ.22 (30 July 2018): Annex 3 "List of MF DSC coast
# stations for Sea Area A2" and Annex 4 "List of HF DSC coast stations for Sea Areas A3 and A4" — the coast stations' own
# administrations' published entries (names, MMSIs, positions). Facts only.
#
#   curl -L -o circ22.pdf "https://wwwcdn.imo.org/localresources/en/OurWork/Safety/Documents/Documents%20relevant%20to%20SAR/GMDSS.1-CIRC.22%20GMDSS%20Master%20Plan.pdf"
#   pdftotext -layout circ22.pdf circ22.txt
#   python3 scripts/gen-dsc-coast-table.py circ22.txt > android/app/src/main/cpp/vibe_dsc_coast_table.h
#
# ★ ONE ROW PER MMSI. The position is the DSC TRANSMITTER where the plan names one ("Trijueque (Tx)" for Spain's HF,
#   "Varde (Tx)" for Lyngby), else the HF entry, else the MF Main station, else its first listed site — `site` says which.
# ★ The plan's layout wraps long names over two lines; those, and its few evident typos (a Pacific US station given
#   east longitude), are set by hand in FIX below, each with the plan's own words. A position the plan gives wrongly and
#   that cannot be read back unambiguously (New Orleans 089°75', Turbo 006°50'W) is LEFT OUT — the station is then
#   "heard, not placed" on the map, never placed by guess.
import json, re, sys
L = open(sys.argv[1], encoding='utf-8').read().split('\n')
a3 = next(i for i, l in enumerate(L) if 'LIST OF MF DSC COAST STATIONS FOR SEA AREA A2' in l and i > 100)
a4 = next(i for i, l in enumerate(L) if 'LIST OF HF DSC COAST STATIONS FOR SEA AREAS A3 AND A4' in l and i > 100)
a5 = next(i for i, l in enumerate(L) if re.match(r'\s+ANNEX 5\s*$', l) and i > a4)
pos = re.compile(r"(\d{1,2})\s*°\s*(\d{1,2})?\s*'?\s*\.?\s*(\d+)?\s*([NS])\s+(\d{1,3})\s*°?\s*(\d{1,2})?\s*'?\s*\.?\s*(\d+)?\s*'?\s*([EW])")
rows = []
for i in range(a3, a5):
    l = L[i]
    m = re.search(r'\b(00\d{7})\b', l)
    if not m: continue
    band = 'MF' if i < a4 else 'HF'
    p = pos.search(l, m.end())
    lat = lon = None
    if p:
        d, mi, fr, ns, D, MI, FR, ew = p.groups()
        def deg(d, mi, fr):
            v = int(d) + (int(mi) if mi else 0) / 60.0
            if fr: v += float('0.' + fr) / 60.0
            return v
        lat = deg(d, mi, fr) * (-1 if ns == 'S' else 1)
        lon = deg(D, MI, FR) * (-1 if ew == 'W' else 1)
        if not (abs(lat) <= 90 and abs(lon) <= 180) or int(mi or 0) >= 60 or int(MI or 0) >= 60: lat = lon = None
    head = l[:m.start()]
    # columns: area, country, [type], name — the name is the last run of text before the MMSI
    parts = [x for x in re.split(r'\s{2,}', head.strip()) if x]
    typ = next((x for x in parts if x in ('Main', 'Monitor', 'Back-up', '-')), '')
    name = parts[-1] if parts and parts[-1] not in ('Main', 'Monitor', 'Back-up', '-') and not re.fullmatch(r'[IVX]+', parts[-1]) else ''
    country = parts[1] if len(parts) > 1 and re.fullmatch(r'[IVX]+', parts[0]) else ''
    if name == country: name = ''
    # a wrapped name: the column above/below holds text where the name sits
    col = l.find(name) if name else (l.find(typ) + len(typ) + 2 if typ else m.start() - 22)
    extra = []
    for j in (i - 1, i + 1):
        t = L[j][max(0, col - 2):m.start() - 1].strip() if j < len(L) else ''
        if t and not re.search(r'\d{3}|Operational|RCC|MRCC|JRCC', t) and len(t) < 30: extra.append((j, t))
    rows.append({'band': band, 'mmsi': m.group(1), 'country': country, 'type': typ, 'name': name, 'extra': extra, 'lat': lat, 'lon': lon, 'line': i + 1})

def dm(d, m, ns):   # degrees + decimal minutes
    return round((d + m / 60.0) * (-1 if ns in 'SW' else 1), 4)
# mmsi: (name, site, lat, lon) — None keeps the parsed value; lat 'none' = not placed
FIX = {
    '002570300': ('Rogaland Radio', 'Vigre', None, None),
    '002570700': ('Bodø Radio', 'Bodøsjøen', None, None),
    '002610210': ('Witowo Radio', 'Barzowice (Tx/Rx)', dm(54, 28.42, 'N'), dm(16, 30.32, 'E')),
    '002734412': ('Vladivostok', 'Cape Kamenskiy', None, None),
    '002733737': ('Petropavlovsk-Kamchatskiy', None, None, None),
    '003061000': ('Curaçao Radio', 'Ronde Klip (Tx)', None, None),
    '003100001': ('Bermuda Harbour Radio', '', None, None),
    '003669994': ('Sector Guam', '', None, None),
    '003669990': ('San Francisco', None, None, dm(122, 44, 'W')),   # the plan: 122°44'.00E
    '003669899': ('Kodiak', None, None, dm(152, 34, 'W')),          # the plan: 152°34'.00E
    '003669993': ('Honolulu', None, None, dm(158, 9, 'W')),         # the plan: 158°09'.00E
    '003669998': ('New Orleans', '', 'none', None),                 # the plan: 089°75'.00W (no such minute)
    '004225100': ('Khomeini Radio', '', None, None),
    '004225300': ('Bandar Abbas Radio', '', None, None),
    '004250001': ('Um Qasr', '', dm(30, 1.541, 'N'), dm(47, 56.473, 'E')),
    '004310001': ('Tokyo Coast Guard Radio', '', None, None),
    '004401001': ('Incheon Coast Guard Station', '', None, None),
    '004401002': ('Korea Coast Guard East Regional HQ', '', None, None),
    '004401003': ('Korea Coast Guard West Regional HQ', '', None, None),
    '004401004': ('Korea Coast Guard South Regional HQ', '', None, None),
    '004401005': ('Jeju Coast Guard Station', '', None, None),
    '004773500': ('Hong Kong Marine Rescue Radio', "Cape D'Aguilar", None, None),
    '005120010': ('Taupo Maritime Radio', '', None, None),
    '005741010': ('Mong Cai/XVM Radio', '', None, None),
    '005741030': ('Hon Gai/XVQ Radio', '', None, None),
    '005741040': ('Hai Phong/XVG Radio', '', None, None),
    '005741050': ('Hai Phong/XVG Radio', '', None, None),
    '005741070': ('Ben Thuy/XVB Radio', '', None, None),
    '005742005': ('Vung Tau/XVR Radio', '', None, None),
    '005742080': ('Nha Trang/XVN Radio', '', None, None),
    '005743030': ('Ho Chi Minh Ville/XVS Radio', '', None, None),
    '005743080': ('Kien Giang/XVK Radio', '', None, None),
    '006010001': ('Cape Town Radio', '', None, None),
    '007010001': ('Buenos Aires PNA Radio', '', None, None),
    '002470001': ('Roma Radio', None, None, None),
    '002470002': ('Palermo Radio', None, None, None),
    '002442000': ('Netherlands Coastguard Radio', None, None, None),
    '002241022': ('La Coruña CCR (Spain)', None, None, None),
    '006170000': ('São Vicente Radio (D4A)', 'Ribeira de Vinha', None, None),
    '007300101': (None, '', dm(3, 48.513, 'N'), dm(77, 10.777, 'W')),
    '007300201': (None, '', dm(1, 49.318, 'N'), dm(78, 43.77, 'W')),
    '007300301': (None, '', dm(11, 2.38, 'N'), dm(74, 49.24, 'W')),
    '007300401': (None, '', dm(11, 15.0, 'N'), dm(74, 13.83, 'W')),
    '007300501': (None, '', dm(10, 18.74, 'N'), dm(75, 34.64, 'W')),
    '007300801': ('Turbo', '', 'none', None),                       # the plan: 006°50'.34W (inland Africa)
    '007300901': (None, '', dm(9, 24.37, 'N'), dm(75, 41.34, 'W')),
    '007354757': (None, '', round(-(0 + 44 / 60 + 50.2 / 3600), 4), round(-(90 + 18 / 60 + 44.8 / 3600), 4)),
}
DROP = {'002392000'}
# ★ Heard on Stuart's RX888 (11-30) and not in the 2018 plan: from the ITU's own coast-station list (MARS, List IV,
#   mmsapp.itu.int/mmsapp/coaststation — "NORWEGIAN COASTAL RADIO, SOUTH", MMSI 002570000, its HF DSC rows at 58°39'00"N
#   005°36'00"E, the Rogaland site). Each EXTRA row names its source here.
EXTRA = [
    {'mmsi': '002570000', 'name': 'Norwegian Coastal Radio South', 'site': 'Rogaland', 'lat': dm(58, 39, 'N'), 'lon': dm(5, 36, 'E'), 'hf': True},
]   # a row the layout split from its name

by = {}
for r in rows: by.setdefault(r['mmsi'], []).append(r)
def tx(r): return bool(re.search(r'\bT[xX]\b|\(T[xX]\)|transmission|Tx/Rx', r['name']))
out = []
for m, rs in sorted(by.items()):
    if m in DROP: continue
    placed = [r for r in rs if r['lat'] is not None]
    order = ([r for r in placed if r['band'] == 'HF' and tx(r)] + [r for r in placed if r['band'] == 'HF']
             + [r for r in placed if r['band'] == 'MF' and tx(r)] + [r for r in placed if r['band'] == 'MF' and r['type'] == 'Main'] + placed)
    site = order[0] if order else None
    main = (next((r for r in rs if r['type'] == 'Main' and r['name']), None) or next((r for r in rs if r['band'] == 'HF' and r['name']), None)
            or next((r for r in rs if r['name']), rs[0]))
    o = {'mmsi': m, 'name': main['name'], 'site': site['name'] if site else '', 'lat': site['lat'] if site else None, 'lon': site['lon'] if site else None,
         'hf': any(r['band'] == 'HF' for r in rs)}
    if o['site'] == o['name']: o['site'] = ''
    f = FIX.get(m)
    if f:
        if f[0] is not None: o['name'] = f[0]
        if f[1] is not None: o['site'] = f[1]
        if f[2] == 'none': o['lat'] = o['lon'] = None
        else:
            if f[2] is not None: o['lat'] = f[2]
            if f[3] is not None: o['lon'] = f[3]
    if not o['name']: sys.exit('no name for ' + m)
    out.append(o)

out = sorted(out + [e for e in EXTRA if e['mmsi'] not in {o['mmsi'] for o in out}], key=lambda o: o['mmsi'])
def c(s): return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'
print('// vibe_dsc_coast_table.h — GENERATED by scripts/gen-dsc-coast-table.py: do not edit by hand (edit FIX there).')
print('// THE DSC COAST STATIONS (vibe_dsc_coast.h): every MF and HF DSC coast station in the IMO GMDSS MASTER PLAN,')
print('// GMDSS.1/Circ.22 (30 July 2018), Annex 3 (MF DSC, Sea Area A2) and Annex 4 (HF DSC, Sea Areas A3/A4) — the')
print('// administrations\' own published entries: name, MMSI, position (the DSC transmitter site where the plan names one).')
print('// + EXTRA rows from the ITU coast-station list (MARS, List IV), each with its source in the generator.')
print('// Facts only. A station the plan gives no readable position for has lat = lon = NAN ("heard, not placed").')
print(f'// {len(out)} stations, {sum(1 for o in out if o["lat"] is not None)} placed.')
print('#pragma once')
print('#include <cmath>')
print('#include <cstddef>\n')
print('namespace vibe {\nnamespace dsccoast {\n')
print('static constexpr const char* kSource = "IMO GMDSS Master Plan, GMDSS.1/Circ.22 (2018), Annexes 3 and 4; ITU List IV (MARS)";')
print('struct Station { const char* mmsi; const char* name; const char* site; double lat, lon; bool hf; };')
print('inline const Station* table(size_t& n) {\n    static const Station t[] = {')
for o in out:
    la = f'{o["lat"]:.4f}' if o['lat'] is not None else 'NAN'
    lo = f'{o["lon"]:.4f}' if o['lon'] is not None else 'NAN'
    print(f'        {{ "{o["mmsi"]}", {c(o["name"])}, {c(o["site"])}, {la}, {lo}, {"true" if o["hf"] else "false"} }},')
print('    };\n    n = sizeof t / sizeof t[0];\n    return t;\n}\n')
print('} // namespace dsccoast\n} // namespace vibe')
