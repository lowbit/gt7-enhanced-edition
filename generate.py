# SPDX-License-Identifier: GPL-3.0-only
"""Prepare reproducible, embedded assets for GT7 Enhanced Edition."""
import base64
import gzip
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

HERE = Path(__file__).resolve().parent
BUILD = HERE / 'build'
# The features, in the order of the enum in src/config.h.
PATCH_SOURCES = [
    'offline_mode', 'quick_store_rotation', 'unlock_power_pack', 'unlock_vehicle_dlcs', 'wheel_offset_custom',
    'race_info_display', 'opening_movie_skip', 'clock_fix', 'music_jingle_filter', 'free_photo_camera',
    'downshift_any_speed',
]

def cstring(value):
    return json.dumps(value, ensure_ascii=True).replace('?', r'\?')


REMOVED_RACE_GROUPS = {
    'throttle_position_bar', 'odometer', 'tyre_wear_indicators', 'track_wetness_label',
    'auto_drive_indicator_3', 'auto_drive_indicator', 'auto_drive_indicator_2',
    'left_indicator', 'right_indicator', 'overtake_indicator', 'suspension_display',
    'start_lights', 'race_flag', 'yellow_flag', 'green_flag', 'full_course_yellow',
    'wrong_way_warning', 'pit_lane_indicator', 'slow_down_penalty', 'countdown',
    'laps_to_go_warning', 'whole_race_display', 'whole_hud_container',
    'whole_hud_container_6',
}


def generate_race_menu_groups():
    BUILD.mkdir(exist_ok=True)
    groups = json.loads((HERE / 'data/race_menu_groups.json').read_text(encoding='utf-8'))
    out = ['/* Generated from data/race_menu_groups.json. */']
    total = 0
    entries = []
    catalog = []
    for index, (label, root, items) in enumerate(groups):
        aliases = {
            'Speed / rev-limit / gear / transmission panel': 'race_indicator',
            'MFD navigation dots (bumper cam)': 'mfd_navigation_dots_bumper',
        }
        identifier = aliases.get(label, re.sub(
            r'[^a-z0-9]+', '_', re.sub(r'\((?!\d+\))[^)]*\)', '', label).lower()
        ).strip('_'))
        if identifier in REMOVED_RACE_GROUPS:
            continue
        keys = [item[1:] if item.startswith('/') else f'{root}/{item}' if item else root
                for item in items]
        total += len(set(keys))
        out.append(f'static const char *const race_menu_keys_{index}[] = {{')
        out.extend(f'    {cstring(key)},' for key in dict.fromkeys(keys))
        out.append('};')
        entries.append({'identifier': identifier, 'displayName': label, 'enabled': True})
        keys = f'race_menu_keys_{index}'
        catalog.append(f'    {{{cstring(identifier)}, {cstring(label)}, {keys}, sizeof({keys}) / sizeof({keys}[0])}},')
    out.extend(['static const RaceMenuGroup race_menu_groups[] = {', *catalog, '};'])
    if len({entry['identifier'] for entry in entries}) != len(entries):
        raise ValueError('Duplicate Race Info Display identifier')
    layout = {'raceInfoDisplay': {
        'visible': [entry for entry in entries if entry['identifier'] != 'ungrouped'],
        'hidden': [entry for entry in entries if entry['identifier'] == 'ungrouped'],
    }}
    out.append('static const char race_menu_default_json[] =')
    out.extend(f'    {cstring(line + chr(10))}' for line in json.dumps(layout, indent=2).splitlines())
    out[-1] += ';'
    out.append(f'#define RACE_MENU_CATALOG_KEYS {total}u')
    (BUILD / 'race_menu.json').write_text(json.dumps(layout), encoding='utf-8')  # for tools/mock_api.js
    (BUILD / 'race_menu_groups.h').write_text('\n'.join(out) + '\n', encoding='utf-8')

def object_patch_lines(path):
    """Read ordered .patch.SEQUENCE.ADDRESS sections from an ELF64 object."""
    blob = path.read_bytes()
    assert blob[:6] == b'\x7fELF\x02\x01'
    section_offset = struct.unpack_from('<Q', blob, 0x28)[0]
    section_size, section_count, names_index = struct.unpack_from('<HHH', blob, 0x3a)
    assert section_size == 64 and section_count and names_index < section_count
    sections = [struct.unpack_from('<IIQQQQIIQQ', blob, section_offset + i * section_size)
                for i in range(section_count)]
    names_header = sections[names_index]
    names = blob[names_header[4]:names_header[4] + names_header[5]]
    result = []
    for section in sections:
        end = names.find(b'\0', section[0])
        name = names[section[0]:end].decode('ascii')
        assert not name.startswith('.rela.patch'), f'{path}: nothing links a patch, so no address may be left open'
        match = re.fullmatch(r'\.patch\.(\d{4})\.([0-9a-f]{8})', name)
        if match:
            offset, size = section[4], section[5]
            result.append((int(match.group(1)), int(match.group(2), 16), blob[offset:offset + size]))
    result.sort()
    assert len({sequence for sequence, _, _ in result}) == len(result)
    assert result
    return [(address, data) for _, address, data in result]

def main():
    BUILD.mkdir(exist_ok=True)
    manifest_path = HERE / 'patches/manifest.json'
    metas = json.loads(manifest_path.read_text(encoding='utf-8'))
    assert [m['source'] for m in metas] == PATCH_SOURCES
    assert all(not any(c in m[k] for c in '\"\\\r\n') for m in metas for k in ['name', 'note'])
    header = ['/* Generated by generate.py; do not edit. */']
    header += ['static const char *patch_names[]={' + ','.join(cstring(m['name']) for m in metas) + '};']
    header += ['static const char *patch_notes[]={' + ','.join(cstring(m['note']) for m in metas) + '};']
    header += ['static const char *patch_sources[]={' + ','.join(cstring(m['source']) for m in metas) + '};']
    header += ['']
    counts = []
    definitions = []
    for feature_index, meta in enumerate(metas):
        stem = meta['source']
        if meta.get('runtime'):
            counts.append(0)
            definitions.append([])
            continue
        lines = object_patch_lines(BUILD / f'{stem}.o')
        counts.append(len(lines))
        definitions.append([])
        for line_index, (address, data) in enumerate(lines):
            symbol = f'patch_{feature_index}_{line_index}'
            header.append(f'static const unsigned char {symbol}[]={{')
            for offset in range(0, len(data), 16):
                header.append('    ' + ','.join(f'0x{byte:02x}' for byte in data[offset:offset + 16]) + ',')
            header.append('};')
            definitions[-1].append((address, len(data), symbol))
        header.append('')
    header += ['static const PatchDefinition patch_definitions[]={']
    for feature_index, definitions_for_feature in enumerate(definitions):
        if not definitions_for_feature:
            continue
        for address, _, symbol in definitions_for_feature:
            header.append(f'    {{0x{address:08x}u, {symbol}, sizeof({symbol})}},')
    header += ['};', 'static const unsigned patch_counts[]={' + ','.join(map(str, counts)) + '};']
    offsets = [0]
    for count in counts:
        offsets.append(offsets[-1] + count)
    header.append('static const unsigned patch_offsets[]={' + ','.join(map(str, offsets)) + '};')
    sites = json.loads((HERE / 'data/clean_sites.json').read_text())
    known = {(int(address, 16), length) for address, length, _ in sites}
    missing = [hex(address) for definition in definitions for address, length, _ in definition if (address, length) not in known]
    assert not missing, f'run tools/clean_sites.py: no checksum for {missing[:5]}'
    # The code the game is given for a flag, in the order of the saved setting.
    countries = json.loads(text('data/countries.json'))
    assert all(re.fullmatch('[A-Z]{2}', code) for code, _ in countries)
    header.append('static const char country_codes[][3]={' + ','.join(f'"{code}"' for code, _ in countries) + '};')
    header.append('static const struct {uint32_t address, length; uint64_t checksum;} clean_sites[]={')
    header += [f'    {{0x{address}u,{length},0x{checksum}u}},' for address, length, checksum in sites]
    header.append('};')
    (BUILD / 'assets.h').write_text('\n'.join(header) + '\n', encoding='utf-8')

    assets = {'patch_manifest_sha256': hashlib.sha256(manifest_path.read_bytes()).hexdigest(),
              'patch_names': [m['name'] for m in metas], 'line_counts': counts,
              'patch_sources': {f'patches/{stem}.S': hashlib.sha256((HERE / 'patches' / f'{stem}.S').read_bytes()).hexdigest()
                                for stem in (m['source'] for m in metas if not m.get('runtime'))},
              'engine': 'GT7-only in-process launch engine; no child ELFs'}
    (BUILD / 'assets.json').write_text(json.dumps(assets, indent=2) + '\n')
    generate_icon()


def generate_icon():
    png = (HERE / 'assets/icon0.png').read_bytes()
    assert png[:8] == b'\x89PNG\r\n\x1a\n'
    (BUILD/'icon0.png').write_bytes(png)
    param = json.dumps({'applicationCategoryType':66048,'titleId':'GTPS00001',
        'deeplinkUri':'http://127.0.0.1:7210/', 'localizedParameters':{'defaultLanguage':'en-US','en-US':{'titleName':'GT7 Enhanced Edition'}}})
    (BUILD/'icon.h').write_text('static const unsigned char icon_param[]='+cstring(param)+';\nstatic const unsigned char icon_png[]={'+','.join(map(str,png))+'};\n')

def generate_log_lines():
    """The texts src/engine.c writes to startup.log as they are, for the report (src/report.c). # is a number."""
    BUILD.mkdir(exist_ok=True)
    source = text('src/engine.c')
    lines = re.findall(r'\bengine_log\("([^"\\]*)"\)', source)
    lines += [line + ': # (#)' for line in re.findall(r'\bengine_log_result\("([^"\\]*)",', source)]
    assert lines
    dealers = re.findall(r'"(Dealers: [^"\\]*)"', text('src/dealers.c'))
    calls = len(re.findall(r'\bengine_log(?:_result)?\("', source))
    assert dealers and len(lines) == calls
    lines += dealers
    assert not any(c in line.replace(': # (#)', '') for line in lines for c in '#~%')
    (BUILD / 'log_lines.h').write_text('/* Generated from src/engine.c. */\nstatic const char *const log_lines[] = {\n' +
                                       ''.join(f'    {cstring(line)},\n' for line in sorted(set(lines))) + '};\n', encoding='utf-8')


def generate_clean_program():
    """The checksums of the clean game's program for src/program.c."""
    BUILD.mkdir(exist_ok=True)
    clean = json.loads(text('data/clean_blocks.json'))
    assert clean['block'] == 0x10000
    out, parts = ['/* Generated from data/clean_blocks.json. */', '#include "../src/program.h"'], []
    for i, part in enumerate(clean['segments']):
        crc = base64.b64decode(part['crc'])
        assert len(crc) == 4 * -(-part['size'] // clean['block'])
        out.append(f'static const uint32_t part_{i}[] = {{' + ','.join(f'0x{x:x}u' for x, in struct.iter_unpack('<I', crc)) + '};')
        parts.append(f'{{{part["address"]:#x}u, {part["size"]:#x}u, part_{i}}}')
    out.append('static const ProgramPart parts[] = {' + ', '.join(parts) + '};')
    out.append('static const unsigned original[] = {' + ', '.join(map(str, clean['original'])) + '};')
    out.append(f'const CleanProgram clean_program = {{{len(parts)}, parts, {len(clean["original"])}, original}};')
    (BUILD / 'clean_program.c').write_text('\n'.join(out) + '\n', encoding='utf-8')


def generate_clean_files():
    """What data/cleaner.json knows, for src/cleaner.c. Files below sce_sys are the system's, not the program: it leaves them alone."""
    BUILD.mkdir(exist_ok=True)
    manifest = json.loads(text('data/cleaner.json'))
    data = {f['path']: [i | {'records': i.get('records', f['inputs'][0].get('records'))} for i in f['inputs'] if not i.get('packer')]
            for f in manifest['files'] if not f['path'].startswith('sce_sys/')}
    files = sorted((f for f in manifest['files'] if data.get(f['path'])), key=lambda f: (f['path'] == 'eboot.bin', f['path']))
    assert files and files[-1]['path'] == 'eboot.bin'
    digest = lambda value: '{' + ','.join(f'0x{byte:02x}' for byte in bytes.fromhex(value)) + '}'
    out, table = ['/* Generated from data/cleaner.json. */', '#include "../src/cleaner.h"'], []
    for n, file in enumerate(files):
        inputs = []
        for i, old in enumerate(data[file['path']]):
            blob, records = b'', []
            for at, value in old['records']:
                piece = bytes.fromhex(value)
                assert at + len(piece) <= file['size']
                records.append(f'{{{at},{len(piece)},{len(blob)}}}')
                blob += piece
            out.append(f'static const CleanRecord records_{n}_{i}[] = {{' + ','.join(records) + '};')
            out.append(f'static const uint8_t data_{n}_{i}[] = {{' + ','.join(map(str, blob)) + '};')
            inputs.append(f'{{{old["size"]}, {old["shift"]}, {digest(old["sha256"])}, records_{n}_{i}, {len(records)}, data_{n}_{i}}}')
        out.append(f'static const CleanInput inputs_{n}[] = {{' + ', '.join(inputs) + '};')
        table.append(f'    {{{cstring(file["path"])}, {file["size"]}, {digest(file["sha256"])}, inputs_{n}, {len(inputs)}}},')
    out += ['const CleanFile clean_files[] = {', *table, '};', f'const unsigned clean_file_count = {len(files)};', f'const char clean_files_title[] = {cstring(manifest["titleId"])};', f'_Static_assert({len(files)} <= CLEAN_FILES_MOST, "too many files");']
    (BUILD / 'clean_files.c').write_text('\n'.join(out) + '\n', encoding='utf-8')


def text(path):
    return (HERE / path).read_text(encoding='utf-8')


def squeeze(source):
    """Drop comments on lines of their own and the indentation. Nothing in web/ has text that spans lines."""
    lines = (line.strip() for line in re.sub(r'^ */\*.*?\*/ *$', '', source, flags=re.S | re.M).splitlines())
    return '\n'.join(line for line in lines if line and not line.startswith('// '))


SCRIPTS = ['base', 'parts', 'api', 'input', 'saves', 'balance', 'settings', 'hud', 'report', 'cleaner', 'help', 'home', 'main']


def generate_page():
    """The web page and the key test, each one file, as gzip data for src/config.c."""
    BUILD.mkdir(exist_ok=True)
    cleaner = json.loads(text('data/cleaner.json'))
    assert cleaner['version'] == 1 and len(cleaner['files']) == 14
    names = json.loads(text('data/event_names.json'))
    assert names and all(len(v) == 3 for v in names.values())
    maps = json.loads(text('data/maps.json'))
    placed = [race[0] for region in maps['regions'] for track in region['tracks'] for race in track[6]]
    assert sorted(placed) == sorted(map(int, names)), 'run tools/maps.py: every race needs a place on a map'
    fonts = ''.join("@font-face{font-family:TW;font-weight:%d;src:url(data:font/woff2;base64,%s) format('woff2')}" %
                    (w, base64.b64encode((HERE / f'web/fonts/tw-{w}.woff2').read_bytes()).decode()) for w in (300, 400, 600))
    flags = 'data:image/png;base64,' + base64.b64encode((HERE / 'web/flags.png').read_bytes()).decode()
    data = {'event-names': names, 'balance': json.loads(text('data/balance.json')), 'maps': maps, 'countries': json.loads(text('data/countries.json')), 'clean-manifest': cleaner,
            'clean-blocks': json.loads(text('data/clean_blocks.json'))}
    embedded = [f'<script id="{key}" type="application/json">{json.dumps(value, ensure_ascii=False, separators=(",", ":"))}</script>'
                for key, value in data.items()]
    embedded.append('<script id="clean-worker" type="text/plain">' + text('web/cleaner-worker.js') + '</script>')
    page = text('web/index.html')
    for mark, part in {'/* STYLE */': fonts + squeeze(text('web/style.css') + text('web/phone.css')).replace('FLAGS', flags), '<!-- DATA -->': '\n'.join(embedded),
                       '/* SCRIPT */': "'use strict';\n" + '\n'.join(squeeze(text(f'web/js/{name}.js')) for name in SCRIPTS)}.items():
        assert page.count(mark) == 1, mark
        page = page.replace(mark, part)
    out = ['/* Generated by generate.py; do not edit. */']
    for name, body in {'index': page, 'keys': text('web/keys.html')}.items():
        (BUILD / f'{name}.html').write_text(body, encoding='utf-8', newline='\n')
        packed = gzip.compress(body.encode('utf-8'), 9, mtime=0)
        out.append(f'static const unsigned char page_{name}[]={{' + ','.join(map(str, packed)) + '};')
        print(f'{name}.html: {len(body.encode("utf-8"))} bytes, {len(packed)} packed')
    (BUILD / 'page.h').write_text('\n'.join(out) + '\n', encoding='utf-8')


def generate_balance():
    """The Balance preset (data/balance.json, from tools/balance.py) as C data for src/mods.c."""
    preset = json.loads((HERE / 'data/balance.json').read_text(encoding='utf-8'))
    assert preset['version'] == 1
    names = json.loads((HERE / 'data/event_names.json').read_text(encoding='utf-8'))
    assert preset['events'].keys() <= names.keys()
    races = sorted((int(k), prize, preset['events'].get(k, prize)) for k, (_, _, prize) in names.items())
    assert all(0 < game <= fair <= 1000000000 for _, game, fair in races)
    out = ['/* Generated by generate.py from data/balance.json; do not edit. */',
           'static const struct {const char *mode; double rate;} balance_rates[]={' +
           ','.join(f'{{"{m}",{r}}}' for m, r in preset['rates'].items()) + '};',
           '/* Every World Circuits race: id, the game\'s 1st prize, Balance\'s. */',
           'static const uint32_t balance_races[][3]={' + ','.join(f'{{{k}u,{g}u,{f}u}}' for k, g, f in races) + '};',
           'static const int32_t balance_tickets[][25]={']
    for ticket, t in sorted(preset['roulette'].items(), key=lambda kv: int(kv[0])):
        assert len(t['values']) == len(t['rates']) == 12 and sum(t['rates']) == 100
        out.append('    {' + ','.join(map(str, [int(ticket)] + t['values'] + t['rates'])) + '},')
    out.append('};')
    (BUILD / 'balance.h').write_text('\n'.join(out) + '\n', encoding='utf-8')


if __name__ == '__main__':
    if sys.argv[1:] == ['--race-menu']:
        generate_race_menu_groups()
    elif sys.argv[1:] == ['--log-lines']:
        generate_log_lines()
    elif sys.argv[1:] == ['--clean-program']:
        generate_clean_program()
    elif sys.argv[1:] == ['--clean-files']:
        generate_clean_files()
    elif sys.argv[1:] == ['--page']:
        generate_page()
    elif sys.argv[1:] == ['--balance']:
        generate_balance()
    else:
        main()
