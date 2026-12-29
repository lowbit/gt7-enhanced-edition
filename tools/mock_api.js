#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/* The payload's web server with made-up data, to work on the page and test it without a PS5.

       python3 generate.py --page && python3 generate.py --race-menu && node tools/mock_api.js [port]

   http://localhost:<port>/ is the page as a phone or PC sees it, http://127.0.0.1:<port>/ as the PS5 does.
   POST /mock with JSON {"path.in.state": value} changes what it answers, e.g. {"status.gameRunning": 1}. */
'use strict';
const fs = require('fs'), http = require('http'), path = require('path');
const root = path.resolve(__dirname, '..'), read = f => JSON.parse(fs.readFileSync(path.join(root, f), 'utf8'));
const balance = read('data/balance.json'), prizes = read('data/event_names.json');

const FEATURES = ['offline_mode', 'quick_store_rotation', 'unlock_power_pack', 'unlock_vehicle_dlcs', 'wheel_offset_custom', 'race_info_display', 'opening_movie_skip', 'clock_fix', 'music_jingle_filter', 'free_photo_camera', 'downshift_any_speed'];
// valid_config in src/config.c
const NUMBERS = {preset: [0, 5], units: [0, 1], language: [-1, 26], country: [-1, read('data/countries.json').length - 1], speed: [0, 1], mass: [0, 1], power: [0, 2], torque: [0, 2], temperature: [1, 2], autostart: [0, 1], aspect: [-1, 8], important: [0, 1], career_check: [0, 1]};
// The game's own star tickets.
const TICKETS = {
    1: {values: [2000, 5000, 10000, 100000, 1, 0, 0, 0, -1, -1, 0, 0], rates: [40, 27, 19, 1, 3, 0, 0, 10, 0, 0, 0, 0]},
    2: {values: [5000, 10000, 30000, 100000, 1, 0, 0, 0, -1, -1, 0, 0], rates: [40, 35, 9, 1, 5, 0, 0, 10, 0, 0, 0, 0]},
    3: {values: [5000, 10000, 100000, 500000, 1, 2, 0, 0, 1, -1, 0, 0], rates: [40, 35, 4, 1, 7, 3, 0, 5, 5, 0, 0, 0]},
    4: {values: [10000, 30000, 500000, 1000000, 1, 2, 3, -1, 1, 2, 1, 1], rates: [28, 20, 4, 1, 8, 5, 1, 0, 10, 10, 10, 3]},
    5: {values: [0, 100000, 500000, 1000000, 0, 2, 3, -1, -1, 2, 1, 1], rates: [0, 36, 13, 1, 0, 20, 7, 0, 0, 10, 8, 5]},
    6: {values: [0, 500000, 1000000, 0, 0, 0, 3, -1, -1, -1, 0, 0], rates: [0, 40, 20, 0, 0, 0, 40, 0, 0, 0, 0, 0]},
};
/* What src/career_jobs.c and src/career_import.c take, on the bytes as they are sent: tests/form_cases.txt holds both to the same answers.
   field: undefined when the key is not there, null when the value is refused. */
function field(form, key, size) {
    const given = form.split('&').filter(x => x.indexOf(key + '=') === 0)[0];
    if (given === undefined) return undefined;
    const value = given.slice(key.length + 1).replace(/\+/g, ' ').replace(/%([0-9a-f]{2})|%/gi, (all, hex) => hex ? String.fromCharCode(parseInt(hex, 16)) : '\0');
    return value.length < size && /^[A-Za-z0-9.:_-]+$/.test(value) ? value : null;
}
const isUid = x => /^[0-9a-f]{1,16}$/i.test(x || ''), isFile = x => /^[A-Za-z0-9_-][A-Za-z0-9._-]{0,63}$/.test(x || ''), isSource = x => ['live', 'bu', 'kept'].indexOf(x) >= 0 || /^(add|mine):/.test(x || '') && isFile(x.slice(x.indexOf(':') + 1));
const zip = t => [].concat(...t.values.map((v, i) => [v, t.rates[i]]));

function career(cars, playHours) { return {cars, playSeconds: playHours * 3600, earned: cars * 251000, spent: cars * 240000, drivenKm: playHours * 114}; }
// A backup of GT7Patcher (kind empty) does not say what it holds. holds: known to the mock only.
function backup(uid, n, date, kind, c, note) { return {id: `${uid}-PPSA01317-${n}`, date, kind, note: note || '', career: kind ? c : null, holds: c, files: [{name: 'sdimg_gt7offline', size: 67108864}]}; }

const NOTHING = {result: 'none', user: '00000000', load: '0', online: '0', import: '0', refused: ''};

function newState() {
    // marks: backups from before an import that is still in place. revision: of the Balance settings. lose: the next save job loses its answer ('after') or never arrives ('before').
    // scan: what was known before the last change, until the saves are read again.
    const uid = '1a2b3c4d', kinds = ['auto', 'import', 'manual', 'auto', 'auto', 'auto', 'kept', 'manual', 'damaged', 'auto', 'auto', ''];
    return {
        drop: false, failJob: '', refuse: '', slow: 1, startGame: true, startStage: 'saved patches applied', hookReports: true, looksLate: false, cut: [], marks: [], made: 0, revision: 1000, lose: '', scan: null,
        status: {version: '1.2.0', title: 'PPSA01317', token: 'a'.repeat(32), engineRunning: true, engineActive: true, gameRunning: 0, message: 'Ready.',
            launch: {requests: 0, pid: 0, stage: 'waiting for a launch request', failed: ''},
            hook: {state: 'in', address: '0x567868c0', locked: true, repairs: 0, problem: ''},
            config: {patches: ['offline_mode', 'opening_movie_skip', 'clock_fix'], preset: 0, units: 0, language: -1, country: -1, speed: 0, mass: 0, power: 2, torque: 2, temperature: 1, autostart: 1, aspect: -1, important: 1, career_check: 1},
            features: [], freeCamera: {available: false, normalMultiplier: null, fastMultiplier: null, verticalMultiplier: null}},
        // state, percent, error as src/cleaner.c has them. cleanEnds: how a cleaning ends when it is not done. cleanOpen: GT7 cannot be closed.
        cleaner: {state: 'idle', percent: 0, shadowmount: 1, inPlace: false, blocked: '', error: '', note: '', files: []}, cleanEnds: null, cleanOpen: false,
        flags: {rates: true, events: true, roulette: true}, own: {rates: {}, events: {}, roulette: {}}, modsPosts: 0,
        start: {import_next: [], new_career: [], last: NOTHING, anyway: '', without: ''}, given: '', away: false, kept: '', icon: true,
        hud: read('build/race_menu.json').raceInfoDisplay,
        career: {gameRunning: false, scanned: true, scanning: false, job: null, auto: {running: false, checked: '2026-12-23 11:20', error: ''}, foreground: uid, users: [
            {uid, name: 'player_one', offline: {found: true, usable: true, date: '2026-12-23 11:19', from: 'save', career: career(14, 9), error: '', unreadSeconds: 0}, lastImport: '',
                sources: [{key: 'live', label: 'Online save on this console', date: '2026-09-30 21:04', hasCareer: true, broken: false, salvaged: false, career: career(312, 214), missing: '', tooNew: '', newer: '', error: ''},
                    {key: 'mine:old_copy', label: 'File you added: old_copy', date: '2026-08-02 10:00', hasCareer: true, broken: false, salvaged: true, career: career(290, 190), missing: '', tooNew: '', newer: 'GAMECTX', error: ''}],
                backups: kinds.map((k, i) => backup(uid, i, `2026-12-${23 - Math.floor(i / 2)} ${20 - i}:32:00`, k, k === 'damaged' ? null : career(14 - i, 9)))},
            {uid: '5e6f7a8b', name: 'player_two', offline: {found: false, usable: false, date: '', from: '', career: null, error: '', unreadSeconds: 0}, sources: [], lastImport: '', backups: []}]},
    };
}

function mods(s) {
    const ids = Object.keys(balance.roulette).map(Number);
    return {revision: s.revision, balance: s.flags, state: s.status.gameRunning === 1 ? 'Active.' : 'Waiting for GT7.', pid: 0,
        rates: ['CustomRace', 'ArcadeSingle', 'TimeAttack', 'DriftTrial'].map(name => ({name, yours: s.own.rates[name] || 0, game: name === 'TimeAttack' ? 1 : .6, balance: balance.rates[name] || 0, max: 3, current: null})),
        events: {hook: s.status.gameRunning === 1 ? 'Active.' : 'Not in place yet.', active: s.status.gameRunning === 1, loads: 0, changed: 0, yours: s.own.events, recent: []},
        roulette: {state: '', tickets: ids.map(id => {
            const b = balance.roulette[id], free = b.rates.findIndex((r, i) => i < 4 && r > 0), t = {id, level: Math.min(id, 6), kind: 0, game: zip(TICKETS[id]),
                max: zip({values: b.values.map((v, i) => i < 4 ? v * 2 : v), rates: b.rates.map((r, i) => i === free ? 100 : Math.min(100, r * 2))})};
            if (s.own.roulette[id]) t.yours = zip(s.own.roulette[id]);
            return t;
        })}, cut: s.cut};
}

// The steps of clean() in src/cleaner.c.
function runCleaner(s) {
    const c = s.cleaner, files = [['libSieRdNNabla.prx', 31952768, 'clean'], ['logiWheel.prx', 334481, 'old'], ['eboot.bin', 110575987, 'old']].map(f => ({path: f[0], kind: f[2], size: f[1], sha256: 'ab'.repeat(32)}));
    Object.assign(c, {state: 'copying', percent: 0, error: '', note: '', files: []});
    const next = () => {
        if (c.state === 'copying') {
            s.status.gameRunning = s.status.gameRunning && !s.cleanOpen ? 0 : 1;
            if (!s.status.gameRunning || s.cleanOpen) c.state = 'reading';
            return void setTimeout(next, 400 * s.slow);
        }
        if (c.state === 'waiting') { if (s.status.gameRunning) return void setTimeout(next, 50); Object.assign(c, {state: 'placing', inPlace: true}); return void setTimeout(next, 200 * s.slow); }
        if (c.state === 'placing') { c.state = 'done'; return; }
        c.percent += 20;
        if (c.percent === 40) {
            c.files = files;
            if (s.cleanEnds) return void Object.assign(c, s.cleanEnds);
            c.state = 'restoring';
        }
        if (c.percent === 100) c.state = 'waiting';
        setTimeout(next, 150 * s.slow);
    };
    setTimeout(next, 150 * s.slow);
}

function runJob(s, kind, uid, steps, end) {
    const job = {id: (s.career.job ? s.career.job.id : 0) + 1, kind, dry: false, uid, state: 'waiting', step: 0, steps: 0, percent: 0, name: '', result: null, error: ''};
    s.career.job = job;
    const next = () => {
        if (s.failJob && job.step === 3) { Object.assign(job, {state: 'failed', error: s.failJob}); return; }
        if (job.step && job.step === job.steps) {
            const before = seen(s);
            try { Object.assign(job, {result: end(), state: 'done', percent: 100}); } catch (e) { Object.assign(job, {state: 'failed', error: e.message}); }
            outdated(s, before);
            return;
        }
        Object.assign(job, {state: 'running', step: job.step + 1, steps: steps.length, name: steps[job.step], percent: Math.floor(job.step * 100 / steps.length)});
        setTimeout(next, 120 * s.slow);
    };
    setTimeout(next, 120 * s.slow);
    return job;
}
// What a scan finds: the saves as they are. Until the next one has ended the payload still tells of the last one.
const seen = s => s.scan || JSON.parse(JSON.stringify(s.career.users.map(u => [u.uid, {offline: u.offline, sources: u.sources}])));
function outdated(s, before) {
    s.scan = before;
    const read = () => { if (s.scan !== before) return; if (s.status.gameRunning) setTimeout(read, 300); else s.scan = null; };
    setTimeout(read, 400 * s.slow);
}
// As go_back in career_import.c. driver: offline play wrote into that online save.
function wayBack(u) {
    const get = k => u.sources.filter(x => x.key === k && x.hasCareer && !x.missing && !x.salvaged && !x.error)[0], live = get('live'), kept = get('kept');
    if (!u.sources.some(x => x.key === 'live')) return kept ? 'start' : '';
    const way = !live ? kept ? 'kept' : '' : !kept ? 'live' : JSON.stringify(live.career) !== JSON.stringify(kept.career) ? 'ask' : live.driver ? 'kept' : 'live';
    return !u.offline.found && (way === 'live' || way === 'ask') ? 'done' : way;
}
// The reply of GET /api/career. same: the backup holds what is in the save.
function saves(s) {
    const known = new Map(s.scan || []), c = s.career;
    return Object.assign({}, c, {scanned: c.scanned && !s.scan, scanning: c.scanning || (!!s.scan && !s.status.gameRunning), users: c.users.map(u => {
        const now = Object.assign({}, u, known.get(u.uid)), o = now.offline;
        return Object.assign(now, {goBack: wayBack(now), gone: !u.offline.found && !!u.expected, restoring: u.restoring || '', backups: u.backups.map(b => { const x = Object.assign({same: !!(o.usable && b.career && JSON.stringify(o.career) === JSON.stringify(b.career))}, b); delete x.holds; return x; })});
    })});
}
const MOVE = ['Checking the saves', 'Backing up the offline save', 'Reading the online save', 'Writing the new save', 'Checking the new save', 'Putting the new save in place'];

function create() {
    let s = newState();
    const addBackup = (u, kind, note) => { const b = backup(u.uid, 'n' + ++s.made, '2026-12-23 12:00:00', kind, u.offline.usable ? u.offline.career : null, note); u.backups.unshift(b); return b.id; };
    const lastImport = u => { const b = u.backups.filter(x => s.marks.indexOf(x.id) >= 0)[0]; u.lastImport = b ? b.id : ''; };
    // As career_start_save_replaced: the refusal and the permission were for the save before, and so was what the automatic backup said.
    const replaced = (u, c) => {
        u.offline = Object.assign({}, u.offline, {usable: true, from: 'save', career: c, error: '', unreadSeconds: 0});
        s.career.auto.error = '';
        if (s.start.anyway === u.uid) s.start.anyway = s.start.without = '';
        if (s.start.last.user === u.uid && /failed/.test(s.start.last.result)) s.start.last = NOTHING;
    };
    const startCheck = () => ({enabled: !!s.status.config.career_check && s.status.config.patches.indexOf('offline_mode') >= 0, import_next: s.start.import_next, new_career: s.start.new_career, last: s.start.last, anyway: s.start.anyway, without: s.start.without});
    const forget = id => ['import_next', 'new_career'].forEach(k => { s.start[k] = id ? s.start[k].filter(x => x !== id) : []; });
    function mock(set) {
        for (const k in set) {
            if (k === 'reset') { s = newState(); continue; }
            const l = k.split('.'), f = l.pop();
            l.reduce((o, x) => o[x], s)[f] = set[k];
            if (l[0] === 'career') s.scan = null;
        }
        return s;
    }
    function answer(req, url, body, reply) {
        const p = url.pathname, post = req.method === 'POST', query = req.url.split('?')[1] || '', form = post && p !== '/api/career/upload' ? body.toString('latin1') : query, get = (key, size) => field(form, key, size), text = (code, t) => reply(code, 'text/plain', t), json = o => reply(200, 'application/json', JSON.stringify(o));
        if (p === '/mock') return json(mock(JSON.parse(body.toString())));
        if (s.drop) return req.socket.destroy();
        if (p === '/' || p === '/keys') return reply(200, 'text/html; charset=utf-8', fs.readFileSync(path.join(root, 'build', p === '/' ? 'index.html' : 'keys.html')));
        if (req.url.length > 127) return text(400, 'Invalid request');
        if (post) {
            if (req.headers['x-gt7-token'] !== s.status.token) return text(403, 'Reload this page.');
            if (s.refuse) return text(500, s.refuse);
        }
        const u = s.career.users.filter(x => x.uid === (get('uid', 20) || (get('id', 80) || '').split('-')[0]))[0], b = u && u.backups.filter(x => x.id === get('id', 80))[0];
        const works = s.career.job && (s.career.job.state === 'running' || s.career.job.state === 'waiting');
        switch (req.method + ' ' + p) {
        case 'GET /api/status': return json(s.status);
        case 'POST /api/config': {
            // parse_config in src/config.c: only the commas are decoded, all or nothing is taken.
            const next = {};
            for (const x of form.split('&')) {
                const at = x.indexOf('='), k = x.slice(0, at), v = x.slice(at + 1).replace(/%2C/gi, ','), l = v ? v.split(',') : [], n = NUMBERS[k];
                if (at < 0 || k in next || (k === 'patches' ? l.some(y => FEATURES.indexOf(y) < 0) : !n || !/^-?\d+$/.test(v) || v < n[0] || v > n[1])) return text(400, 'Invalid settings.');
                next[k] = n ? Number(v) : FEATURES.filter(y => l.indexOf(y) >= 0);
            }
            Object.assign(s.status.config, next);
            return json(s.status);
        }
        case 'POST /api/start':
            if (s.status.gameRunning) return text(409, 'Fully close GT7 before starting the engine.');
            // Why it does not start, as start_engine in src/main.c finds it.
            if (s.status.hook.problem) return text(409, s.status.hook.problem);
            if (s.away) return text(409, 'The engine cannot be reached right now. Try again in a moment.');
            s.status.engineRunning = s.status.engineActive = true;
            return json(s.status);
        case 'POST /api/engine/stop': s.status.engineRunning = s.status.engineActive = false; return json(s.status);
        case 'POST /api/game/start':
            if (s.status.gameRunning) return text(409, 'GT7 is already running.');
            if (!s.status.engineRunning) return text(409, 'Start the patch engine before launching GT7.');
            if (!s.startGame) return text(409, 'GT7 did not appear after the launch request.');
            s.status.gameRunning = 1;
            s.career.gameRunning = true;
            // Not reported (yet): what the start before said is gone (forget_other_start in src/engine.c).
            s.status.launch = s.hookReports ? {requests: s.status.launch.requests + 1, pid: 123, stage: s.startStage, failed: ''} : {requests: s.status.launch.requests, pid: 0, stage: 'waiting for a launch request', failed: ''};
            // The permission belongs to this start; when it stops at another part, the next one covers both.
            s.given = s.start.without;
            s.start.anyway = s.start.without = '';
            // The payload looks into the new GT7 a second or two later; until then it tells of the start before.
            if (!s.looksLate) s.start.last = NOTHING;
            return json(s.status);
        case 'GET /api/report': {
            if (req.headers['x-gt7-token'] !== s.status.token) return text(403, 'Reload this page.');
            const l = s.status.launch;
            return text(200, `GT7 Enhanced Edition report 1\nVersion: ${s.status.version}\nFirmware: 13.00\nGame: ${s.status.title} 01.710.000\nGT7 is running: ${s.status.gameRunning ? 'yes' : 'no'}\nHook: in, locked, callback found 1 times, pointer 1 times\neboot.bin in a backports folder: none\nOther GT7 payloads: none; other payloads: 4\n\nLast start: ${l.stage} (${l.requests} since the payload was loaded)\n${l.failed ? `Reason: ${l.failed}\n` : ''}Address: 0x400000\nPlaces: 760 checked, 752 fit, 8 do not fit\n- Offline Mode: 632 of 640 fit, not: 0x8ce14c 0x8ce18d\nTurned on: ${s.status.config.patches.join(' ')}\n\nLog, last lines (3 more lines are not shown here):\n${'Resolve: boot fields invalid\nBridge: writing and verifying code\n'.repeat(15)}`);
        }
        case 'GET /api/cleaner':
            if (s.status.gameRunning && /done/.test(s.cleaner.state)) s.cleaner.state = 'idle';
            return json(s.cleaner);
        case 'POST /api/cleaner/start':
            if (s.cleaner.blocked) return text(409, s.cleaner.blocked);
            if (s.status.gameRunning) return text(409, 'Close GT7 first. It is started for a moment and closed again by itself.');
            if (s.cleaner.shadowmount !== 1) return text(409, 'ShadowMountPlus is not running. The clean files need it: load it, or clean the files on a PC.');
            if (['copying', 'reading', 'restoring', 'waiting', 'placing', 'undoing'].indexOf(s.cleaner.state) >= 0) return text(409, 'The game files are being worked on already.');
            runCleaner(s);
            return json(s.cleaner);
        case 'POST /api/cleaner/undo':
            if (s.status.gameRunning) return text(409, 'GT7 is running. Close it first.');
            Object.assign(s.cleaner, {state: 'undoing', percent: 0, error: '', note: ''});
            setTimeout(() => Object.assign(s.cleaner, {state: 'undone', inPlace: false}), 300 * s.slow);
            return json(s.cleaner);
        case 'GET /api/start-check': return json(startCheck());
        case 'POST /api/start-check/ask-again':
        case 'POST /api/start-check/new-career': {
            const id = (/^user=([0-9a-f]{8})$/i.exec(form) || [])[1] || '', again = p.endsWith('again');
            if (!again && s.status.gameRunning) return text(409, 'GT7 is running. Close it first.');
            if (!Number('0x' + id) && !(again && !body.length)) return text(400, 'Unknown user.');
            forget(id.toLowerCase());
            if (!again) s.start.new_career.push(id.toLowerCase());
            return json(startCheck());
        }
        case 'POST /api/payload/stop':
            if (body.length && body.toString() !== 'icon=remove') return text(400, 'Unexpected request body');
            if (body.length) s.icon = false;
            json(s.status);
            s.drop = true;
            return;
        case 'POST /api/shortcut/reinstall': s.icon = true; return json(s.status);
        case 'POST /api/live/free-camera': {
            const n = (/^normal=(\d+)&fast=(\d+)&vertical=(\d+)&expectedNormal=(\d+)&expectedFast=(\d+)&expectedVertical=(\d+)$/.exec(form) || []).slice(1).map(Number);
            if (s.status.config.patches.indexOf('free_photo_camera') < 0) return text(409, 'Turn Free camera in replays on first.');
            if (n.length !== 6 || n.some((v, i) => v < [6, 12, 1][i % 3] || v > 1000)) return text(400, 'Use normal 6-1000x, fast 12-1000x and vertical 1-1000x with the current camera sample.');
            ['normal', 'fast', 'vertical'].forEach((k, i) => { s.status.freeCamera[k + 'Multiplier'] = n[i]; });
            return json(s.status);
        }
        case 'GET /api/live/hud/config': return json({raceInfoDisplay: s.hud});
        case 'POST /api/live/hud/visibility': {
            const m = /^\{"identifier":"([^"]+)","enabled":(true|false)\}$/.exec(body.toString()), item = m && s.hud.visible.filter(x => x.identifier === m[1])[0];
            if (s.status.config.patches.indexOf('race_info_display') < 0) return text(409, 'Turn Race Display on first.');
            if (!item) return text(400, 'Unknown item.');
            item.enabled = m[2] === 'true';
            return text(200, 'Saved');
        }
        case 'GET /api/mods': return json(mods(s));
        case 'POST /api/mods': {
            const m = JSON.parse(body.toString());
            if (m.revision !== s.revision) return text(409, 'The Balance settings were changed on another page.');
            s.modsPosts++;
            s.revision++;
            s.flags = {rates: m.balance_rates, events: m.balance_events, roulette: m.balance_roulette};
            for (const id in m.events) if (!prizes[id] || m.events[id] !== Math.round(m.events[id])) return text(400, 'Bad race ' + id);
            for (const id in m.roulette) if (m.roulette[id].rates.some((r, i) => r > 0 && i < 7 && m.roulette[id].values[i] < 1)) return text(400, 'Odds without a prize on ticket ' + id);
            for (const id in m.roulette) if (m.roulette[id].rates.reduce((a, x) => a + x, 0) !== 100) return text(400, 'Odds of ticket ' + id);
            s.own = {rates: m.rates || {}, events: m.events || {}, roulette: m.roulette || {}};
            return json(mods(s));
        }
        case 'GET /api/career':
            if (query === 'rescan=1') outdated(s, seen(s));
            return json(saves(s));
        case 'GET /api/career/job': return json(s.career.job);
        case 'GET /api/career/download': {
            const file = get('file', 72);
            if (!b || !isFile(file) || !b.files.some(x => x.name === file)) return text(404, 'Not found');
            return reply(200, 'application/octet-stream', 'made up', {'Content-Disposition': `attachment; filename="${file}"`});
        }
        }
        if (p.indexOf('/api/career/') === 0 && p !== '/api/career/upload' && body.length > 255) return text(400, 'Invalid request');
        if (/^\/api\/career\/(move|restore|backup|start-anyway|import-at-start|go-back)$/.test(p)) {
            const lose = s.lose;
            s.lose = '';
            if (lose === 'before') return req.socket.destroy();
            if (lose === 'after') reply = () => req.socket.destroy();
            const what = p.slice(12), source = get('source', 80), dry = get('dry', 4), from = u && u.sources.filter(x => x.key === source)[0];
            const off = u && u.offline, live = u && u.sources.filter(x => x.key === 'live')[0], stop = t => { throw Error(t); };
            if (what === 'restore' && !b) return text(400, 'Unknown backup.');
            if (!u) return text(400, 'Unknown user.');
            if (what === 'move' && !isSource(source)) return text(400, 'Unknown user or online save.');
            if (what === 'move' && [undefined, '0', '1'].indexOf(dry) < 0) return text(400, 'Invalid request');
            const held = u.backups.filter(x => x.id === source)[0];
            if (what === 'go-back' && !held && source !== 'live' && source !== 'kept') return text(400, 'Unknown user or online save.');
            if (s.status.gameRunning) return text(409, 'GT7 is running. Close it first.');
            if (works) return text(409, 'Another save job is still running.');
            const holdsCareer = x => { if (!x.hasCareer) stop(x.error ? `The online save cannot be read: ${x.error}.` : what === 'move' ? 'This online save holds no career.' : 'The online save on this console holds no career.'); };
            if (what === 'move') return json(runJob(s, 'move', u.uid, MOVE, () => {
                if (!off.found) stop('This user has no offline save yet. Start GT7 once with Offline Mode on, get to the world map, close it and try again.');
                if (!off.usable) stop(`The offline save ${off.usable === null ? 'could not be read right now' : 'is damaged'}: ${off.error}. Nothing was changed.`);
                if (!from) stop('That online save is not there any more.');
                holdsCareer(from);
                if (from.missing) stop(`This online save is not complete: ${from.missing} missing. Nothing was changed.`);
                if (from.tooNew && !from.fit) stop(`This online save is from a newer version of GT7 than 1.71, and this part of it cannot be converted: ${from.tooNew}. Nothing was changed.`);
                if (from.newer) stop(`This online save is from a newer version of GT7 than the offline save (${from.newer}). Nothing was changed. After an import of an older save, start GT7 once, go to the world map and close it.`);
                s.marks.push(addBackup(u, 'import', 'Before the online career was moved in'));
                lastImport(u);
                replaced(u, from.career);
                return {dry: false, carried: 33, salvaged: from.salvaged, bytes: 1, backup: u.lastImport, dropped: 'BATCHQUE, BROADCAS', kept: 'DATALOGGER, LRDTINV, LRTTINV, PPRECIV' + s.kept, fit: from.fit || null};
            }));
            if (what === 'backup') return json(runJob(s, 'backup', u.uid, ['Checking the save', 'Backing up the offline save'], () => {
                if (!off.found) stop('This user has no offline save yet.');
                return {backup: addBackup(u, 'manual', 'Made by hand'), readable: off.usable === true, damaged: off.usable === false};
            }));
            if (what === 'start-anyway') return json(runJob(s, what, u.uid, ['Checking the save', 'Backing up the offline save'], () => {
                const without = s.start.last.user === u.uid && s.start.last.refused;
                if (!without) stop('The last start of GT7 did not end because of a part of this save.');
                if (off.usable === null) stop(`The backup could not be checked: ${off.error}. Nothing was changed.`);
                s.start.anyway = u.uid;
                s.start.without = [s.given, without].filter(Boolean).join(', ');
                return {backup: addBackup(u, 'kept', 'Before GT7 was started without ' + without), without};
            }));
            if (what === 'import-at-start') return json(runJob(s, what, u.uid, ['Checking the online save', 'Reading the online save'], () => {
                if (off.found) stop('This user has an offline career already. Import into that one.');
                if (!live) stop('This user has no online save on this console.');
                holdsCareer(live);
                if (live.missing) stop(`This online save is not complete: ${live.missing} missing.`);
                forget(u.uid);
                s.start.import_next.push(u.uid);
                return {};
            }));
            if (what === 'go-back') {
                return json(runJob(s, what, u.uid, ['Checking the saves', 'Backing up the saves', 'Putting the online save back', 'Taking the offline career out'], () => {
                    if (!live) stop('There is no online save on this PS5 right now, and only GT7 can make one. Start GT7 once, close it and go back then. Nothing was changed.');
                    const back = held ? held.online : from;
                    if (!back) stop('That online save is not there any more.');
                    holdsCareer(back);
                    const replace = back !== live && !(!live.driver && JSON.stringify(live.career) === JSON.stringify(back.career));
                    if (!off.found && !replace) stop('The online save is in place already, and there is no offline career.');
                    const id = addBackup(u, 'kept', off.found ? 'Before going back to the online save' : 'The online save before another one took its place'), b = u.backups[0];
                    if (!off.found) Object.assign(b, {files: [], career: null, holds: null});
                    if (replace) {
                        b.files.push({name: 'sdimg_sce_sdmemory', size: 39059456});
                        b.online = live;
                        u.sources = [Object.assign({driver: false}, back, {key: 'live', label: 'Online save on this console'})].concat(u.sources.filter(x => x.key !== 'live' && x.key !== 'bu'));
                    }
                    forget(u.uid);
                    u.expected = false;
                    u.restoring = '';
                    u.offline = {found: false, usable: false, date: '', from: '', career: null, error: '', unreadSeconds: 0};
                    return {backup: id, replaced: replace};
                }));
            }
            return json(runJob(s, 'restore', u.uid, ['Checking the save', 'Checking the backup', 'Backing up the offline save', 'Putting the backup in place'], () => {
                if (!b.holds) stop('This backup is damaged: it is damaged (cut in a record). Nothing was changed.');
                if (!b.files.some(f => f.name === 'sdimg_gt7offline')) stop('This backup holds no offline save.');
                if (!off.found) { u.restoring = b.id; return {backup: '', waiting: true}; }
                u.restoring = '';
                // As backup_unmark_replaced: the imports since this backup are undone.
                u.backups.slice(0, u.backups.indexOf(b) + 1).forEach(x => { s.marks = s.marks.filter(id => id !== x.id); });
                lastImport(u);
                const id = addBackup(u, 'restore', 'Before the backup was restored');
                Object.assign(off, {found: true, date: '2026-12-23 12:00'});
                replaced(u, b.holds);
                return {backup: id, waiting: false};
            }));
        }
        if (p === '/api/career/let-go' || p === '/api/career/cancel-restore') {
            if (!u) return text(400, 'Unknown user.');
            if (works) return text(409, 'The saves are being worked on. Try again in a moment.');
            u.restoring = '';
            if (p.endsWith('let-go')) u.expected = false;
            return json({});
        }
        if (p === '/api/career/delete' || p === '/api/career/remove-added') {
            const name = get('name', 72), owner = get('uid', 20);
            if (p.endsWith('delete') ? !b : !isFile(name) || owner !== undefined && !u) return text(400, p.endsWith('delete') ? 'Unknown backup.' : 'Unknown file.');
            if (works) return text(409, 'The saves are being worked on. Try again in a moment.');
            if (p.endsWith('delete')) { u.backups = u.backups.filter(x => x !== b); lastImport(u); if (u.restoring === b.id) u.restoring = ''; return json({}); }
            const key = (u ? 'mine:' : 'add:') + name, before = seen(s), of = u ? [u] : s.career.users;
            if (!of.some(x => x.sources.some(y => y.key === key))) return text(409, 'The file could not be removed.');
            of.forEach(x => { x.sources = x.sources.filter(y => y.key !== key); });
            outdated(s, before);
            return json({});
        }
        if (p === '/api/career/upload') {
            // The file belongs to the player it is added for, without one to everybody.
            const name = get('name', 72), owner = get('uid', 20), before = seen(s);
            if (!body.length || !isFile(name) || owner !== undefined && !u) return text(400, 'Unknown player, or a file name with more than letters, digits, dots, dashes and underscores.');
            const key = (u ? 'mine:' : 'add:') + name;
            (u ? [u] : s.career.users).forEach(x => x.sources = x.sources.filter(y => y.key !== key).concat({key, label: (u ? 'File you added: ' : 'File without a player: ') + name, date: '2026-12-23 12:00', hasCareer: false, broken: false, salvaged: false, career: null, missing: '', tooNew: '', newer: '', error: 'the console could not open this save (a save from another console cannot be opened)'}));
            outdated(s, before);
            return json({});
        }
        text(404, 'Not found');
    }
    const server = http.createServer((req, res) => {
        const parts = [];
        req.on('data', d => parts.push(d));
        req.on('end', () => answer(req, new URL(req.url, 'http://x'), Buffer.concat(parts), (code, type, body, extra) => {
            res.writeHead(code, Object.assign({'Content-Type': type, 'Cache-Control': 'no-store', Connection: 'close'}, extra));
            res.end(body);
        }));
    });
    server.mock = mock;
    return server;
}
if (require.main === module) { const port = Number(process.argv[2] || 7210); create().listen(port, () => console.log(`http://localhost:${port}/`)); }
module.exports = {create};
