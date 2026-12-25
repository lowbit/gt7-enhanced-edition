// SPDX-License-Identifier: GPL-3.0-only
// What the payload knows (tools/mock_api.js has an example of every reply), and saving changes.
const D = {status: null, mods: null, career: null, start: null, hud: null, cleaner: null, lost: false, stopped: false};
const DLC_TIED = ['race_info_display', 'wheel_offset_custom'];

/* ---------- requests, one at a time ---------- */
let line = Promise.resolve();
function call(path, body, type) {
    const run = async () => {
        // With the text: an answer that is cut in the middle is as lost as none.
        const send = () => {
            const abort = new AbortController(), timer = setTimeout(() => abort.abort(), 15000);
            const headers = {'X-GT7-Token': D.status ? D.status.token : ''};
            if (body != null) headers['Content-Type'] = type || 'application/x-www-form-urlencoded';
            return fetch(path, {method: body == null ? 'GET' : 'POST', headers, body, cache: 'no-store', keepalive: body != null, signal: abort.signal})
                .then(async r => ({ok: r.ok, status: r.status, text: await r.text()}))
                .finally(() => clearTimeout(timer));
        };
        let r;
        try {
            // The server answers one request at a time and may turn one away: reading is tried twice.
            r = await (body == null ? send().catch(() => new Promise(go => setTimeout(go, 300)).then(send)) : send());
            // The payload was started again: it has a new token.
            if (r.status === 403) { D.status = await (await fetch('/api/status', {cache: 'no-store'})).json(); r = await send(); }
        } catch (e) { const f = Error('There is no connection to GT7 Enhanced Edition.'); f.lost = true; throw f; }
        if (!r.ok) { const f = Error(r.text || 'Error ' + r.status); f.code = r.status; throw f; }
        try { return JSON.parse(r.text); } catch (e) { return r.text; }
    };
    return (line = line.then(run, run));
}
const form = o => Object.keys(o).map(k => k + '=' + encodeURIComponent(o[k])).join('&');

/* ---------- saving ----------
   Changes are shown at once, collected for a moment, then sent. While one is on its way older answers of the payload are ignored. */
function showSaved(state, text) {
    const s = $('saved');
    clearTimeout(showSaved.timer);
    s.textContent = state === 'saving' ? 'Saving' : state === 'saved' ? '✓ Saved' : text;
    s.classList.toggle('bad', state === 'failed');
    s.classList.add('y');
    if (state !== 'saving') showSaved.timer = setTimeout(() => s.classList.remove('y'), state === 'saved' ? 1800 : 8000);
}
const savers = [];
function saver(send, reload) {
    const s = {waiting: false, sending: false, timer: 0};
    s.idle = () => !s.waiting && !s.sending;
    s.later = () => { s.waiting = true; showSaved('saving'); clearTimeout(s.timer); s.timer = setTimeout(s.now, 350); };
    s.now = async () => {
        if (!s.waiting || s.sending) return;
        clearTimeout(s.timer);
        s.waiting = false;
        s.sending = true;
        try {
            await send(() => !s.waiting);
            s.sending = false;
            if (!s.waiting && savers.every(x => x.idle())) showSaved('saved');
        } catch (e) {
            s.sending = false;
            showSaved('failed', 'Not saved');
            note('This was not saved. ' + e.message);
            if (!s.waiting) await reload().catch(() => {});
        }
        refresh();
        if (s.waiting) s.now();
    };
    savers.push(s);
    return s;
}
addEventListener('pagehide', () => savers.forEach(s => s.now()));

let changes = {};
const configSaver = saver(async current => {
    const body = form(changes);
    changes = {};
    const reply = await call('/api/config', body);
    startAt = 0;
    if (current()) takeStatus(reply);
}, () => call('/api/status').then(takeStatus));
function config(set) {
    Object.assign(D.status.config, set);
    for (const k in set) changes[k] = Array.isArray(set[k]) ? set[k].join(',') : set[k];
    configSaver.later();
}
const patch = id => D.status.config.patches.indexOf(id) >= 0;
function setPatches(on, off) {
    const p = D.status.config.patches.filter(id => (off || []).indexOf(id) < 0);
    config({patches: p.concat(on.filter(id => p.indexOf(id) < 0))});
}

/* ---------- balance ----------
   own: what the user changed. rates {mode: rate}, events {id: prize}, tickets {id: {values, rates}}. */
let own = {rates: {}, events: {}, tickets: {}};
let taken = null; // {balance, rates, events, tickets} as the payload had them last
const split = a => ({values: a.filter((x, i) => i % 2 === 0), rates: a.filter((x, i) => i % 2)});
function settingsOf(m) {
    const s = {balance: Object.assign({}, m.balance), rates: {}, events: Object.assign({}, m.events.yours), tickets: {}};
    m.rates.forEach(r => { if (r.yours) s.rates[r.name] = r.yours; });
    m.roulette.tickets.forEach(t => { if (t.yours) s.tickets[t.id] = split(t.yours); });
    return s;
}
function takeMods(m) {
    const s = settingsOf(m);
    D.mods = m;
    own = {rates: s.rates, events: s.events, tickets: s.tickets};
    taken = settingsOf(m);
}
// Another page saved since: what was changed here goes on top of what the payload has now.
function takeUnderChanges(m) {
    const was = taken, is = {balance: D.mods.balance, rates: own.rates, events: own.events, tickets: own.tickets};
    takeMods(m);
    const now = {balance: D.mods.balance, rates: own.rates, events: own.events, tickets: own.tickets};
    for (const area in is) for (const k in Object.assign({}, was[area], is[area])) {
        if (JSON.stringify(is[area][k]) === JSON.stringify(was[area][k])) continue;
        if (k in is[area]) now[area][k] = is[area][k]; else delete now[area][k];
    }
}
async function sendMods() {
    for (let tries = 0; ; tries++) {
        const b = D.mods.balance;
        try {
            return await call('/api/mods', JSON.stringify({revision: D.mods.revision, balance_rates: b.rates, balance_events: b.events, balance_roulette: b.roulette,
                rates: own.rates, events: own.events, roulette: own.tickets}), 'application/json');
        } catch (e) {
            if (e.code !== 409 || tries === 3) throw e;
            takeUnderChanges(await call('/api/mods'));
        }
    }
}
const modsSaver = saver(async current => {
    const reply = await sendMods();
    if (!current()) { D.mods.revision = reply.revision; taken = settingsOf(reply); return; }
    takeMods(reply);
    if (reply.cut && reply.cut.length) note('Some values were over the limit and were changed:\n' + reply.cut.slice(0, 5).map(readableCut).join('\n'));
}, () => call('/api/mods').then(takeMods));
const readableCut = t => t.replace(/World Circuits (\d+)/, (m, id) => RACES[id] ? `${RACES[id].name}, ${RACES[id].place}` : m).replace(/\d{5,}/g, credits);
const ownCount = () => Object.keys(own.rates).length + Object.keys(own.events).length + Object.keys(own.tickets).length;

/* ---------- polling, every 1.4 s ---------- */
function takeStatus(s) {
    const before = D.status;
    if (before && !configSaver.idle()) s.config = before.config;
    if (!s.launch) s.launch = {requests: 0, pid: 0, stage: '', failed: ''};
    D.status = s;
    if (before && before.gameRunning !== s.gameRunning) {
        careerAt = modsAt = startAt = 0;
        if (s.gameRunning === 1 && D.start) {
            lastBefore = {is: JSON.stringify(D.start.last), until: performance.now() + 10000};
            D.start.last = NO_START;
        }
        // Closed again, by the player or because something went wrong: there is nothing to go to.
        if (s.gameRunning === 0 && dlg && dlg._leaves) closeDialog();
    }
    unreportedAt = s.gameRunning !== 1 || s.launch.pid ? 0 : unreportedAt || performance.now();
    // Not when the file cleaner had it closed: its screen says how it goes on.
    if (before && s.launch.failed && s.launch.failed !== before.launch.failed && !(cleans() && s.gameRunning === 0)) note(s.launch.failed + '.');
    stateLine();
}
const running = () => D.status.gameRunning === 1;
let careerAt = 0, modsAt = 0, hudAt = 0, startAt = 0, rescanAt = -1e9;
async function getCareer(rescan) { D.career = await call('/api/career' + (rescan ? '?rescan=1' : '')); careerAt = performance.now(); }
// The payload tells of the start before until it has looked into the new GT7, a second or two. Ten seconds later the same words are about this start: no start ends that soon.
const NO_START = {result: 'none', user: '', load: '', online: '', import: '', refused: ''};
let lastBefore = null;
async function getStart() {
    const s = await call('/api/start-check');
    if (lastBefore && running() && performance.now() < lastBefore.until && JSON.stringify(s.last) === lastBefore.is) s.last = NO_START;
    else lastBefore = null;
    D.start = s;
    startAt = performance.now();
}
// The cleaner on the PS5. Its files go into the report, too.
const CLEANS = ['copying', 'reading', 'restoring', 'waiting', 'placing', 'undoing'];
const cleans = () => D.cleaner && CLEANS.indexOf(D.cleaner.state) >= 0 ? D.cleaner.state : '';
const cleaned = () => !!D.cleaner && D.cleaner.state === 'done';
function takeCleaner(c) {
    D.cleaner = c;
    c.files.forEach(f => { if (f.kind !== 'missing') D.files[f.path] = {path: f.path, present: true, kind: f.kind, size: f.size, sha256: f.sha256}; });
    stateLine();
}
async function getHud() { D.hud = await call('/api/live/hud/config'); hudAt = performance.now(); }

async function look() {
    if (D.stopped) return;
    try {
        takeStatus(await call('/api/status'));
        if (D.lost) { D.lost = false; careerAt = modsAt = hudAt = startAt = 0; stateLine(); note('Connected again.'); }
        // At once, not after the slower answers below.
        refresh();
        const now = performance.now(), name = scr ? scr._name : 'home';
        const c = D.career, st = D.start;
        if (!st || !startAt || now - startAt > 9000 || (running() && st.enabled && ['none', 'loading', 'asking'].indexOf(st.last.result) >= 0)) { await optional(getStart()); stateLine(); }
        // A save that could not be read is read again while somebody looks at it.
        if (c && name === 'saves' && !running() && !c.scanning && !jobRuns() && now - rescanAt > 30000 && c.users.some(notReadNow)) { rescanAt = now; await optional(getCareer(true)); }
        else if (!c || !careerAt || c.scanning || c.auto.running || now - careerAt > 9000) await optional(getCareer());
        else {
            // A job started from another device shows as soon.
            const job = await call('/api/career/job'), was = c.job && c.job.state;
            c.job = job;
            if (job && job.state !== was && (job.state === 'done' || job.state === 'failed')) await optional(getCareer());
        }
        if ((!D.mods || !modsAt || now - modsAt > (running() ? 5000 : 9000)) && modsSaver.idle()) {
            await optional(call('/api/mods').then(m => { if (modsSaver.idle()) takeMods(m); modsAt = performance.now(); }));
        }
        if (!D.cleaner || cleans() || cleaned() || refused() || name === 'cleaner') await optional(call('/api/cleaner').then(takeCleaner));
        if (patch('race_info_display') && !hudBusy && (!D.hud || !hudAt || (name === 'hud' && now - hudAt > 4000))) await optional(getHud());
        else if (!patch('race_info_display')) D.hud = null;
    } catch (e) {
        if (e.lost) { if (!D.lost) { D.lost = true; stateLine(); } } else note(e.message);
    }
    stateLine();
    refresh();
}
// One area that cannot be read does not keep the others from working. 409 means: not now.
let lastProblem = '';
const optional = p => p.catch(e => {
    if (e.lost) throw e;
    if (e.code !== 409 && e.message !== lastProblem) note(lastProblem = e.message);
});
let wake = () => {};
async function pollLoop() {
    for (;;) {
        if (!document.hidden && !uploading) await look();
        await new Promise(r => { wake = r; setTimeout(r, D.lost || (D.career && D.career.scanning) ? 1000 : 1400); });
    }
}
// Back on a page that was left open: other pages may have changed everything meanwhile.
document.addEventListener('visibilitychange', () => { if (!document.hidden) { careerAt = modsAt = hudAt = startAt = 0; wake(); } });

/* ---------- the line at the top ---------- */
const STARTING = ['launch request received', 'installing split wheel offsets'];
// Starts after which GT7 runs without any of the settings, and why when launch.failed does not say it.
const NOT_IN = {
    'not GT7': 'GT7 was not recognised at its start. Close it and start it again.',
    'unsupported game version': 'This copy of GT7 is not version 01.710.000, so nothing was changed.',
    'game module unavailable': 'GT7 could not be read at its start. Close it and start it again.',
    'saved configuration unavailable': 'Your settings could not be read. Change one here, then close GT7 and start it again.',
    'patch generation failed': 'The start could not be prepared. Close GT7 and start it again.',
    'the other copy of GT7': 'This is not the copy that GT7 EE works with.',
    'a backports folder keeps the patches out': 'The eboot.bin in a backports folder keeps your settings out.',
    'GT7 is locked by the PS5': 'The PS5 keeps this copy of GT7 locked on firmware 14. Nothing went in, so Offline Mode is not on.',
    'patch write failed': 'Your settings could not be put into the game. Close GT7 and start it again.',
};
// GT7 runs before the launch hook reports its start, a second or two as a rule. After ten it does not come any more.
let unreportedAt = 0;
const starting = () => D.starting || STARTING.indexOf(D.status.launch.stage) >= 0 || (!!unreportedAt && performance.now() - unreportedAt < 10000);
// A GT7 without a report: [state line, for phones, start tile, its text]. The settings are missing for certain only when an earlier one was reported: this payload was there before it. Without any report GT7 may be older than the payload and have the settings from the one before.
const unreported = () => D.status.launch.requests
    ? ['GT7 is running unchanged', 'GT7 runs unchanged', 'GT7 is running unchanged', 'Your settings are not in. Close it and start it here.']
    : ['GT7 is running, settings not known', 'Settings not known', 'GT7 is running', 'It was started before GT7 EE, or without it. For your settings, close it and start it here.'];
const ALL_OFF = 'all patches disabled', HALF_IN = 'closed: patches only in part', CHANGED = 'closed: places of GT7 do not fit', UNSEEN = 'closed: a drive did not answer', WHEELS_ONLY = 'More wheel offsets could not be installed';
// Closed, and one more start can go well.
const startAgain = () => D.status.launch.stage === HALF_IN || D.status.launch.stage === UNSEEN;
// An eboot.bin in a backports folder, which GT7 EE does not know, or a drive that hides one: said before the start and after it.
const inFolder = text => /backports folder/.test(text);
// Left out as chosen, which is no problem (apply_gt7 in src/engine.c).
const leftOut = () => / left out (while Car DLC is on$|on this firmware)/.test(D.status.launch.failed);
// What went wrong with the settings at the last start, as a sentence, or ''.
const launchProblem = () => { const l = D.status.launch; return leftOut() ? '' : l.failed ? l.failed + '.' : NOT_IN[l.stage] || ''; };
// Why GT7 cannot be started with the settings now, '' when it can or will in a moment
const hookProblem = () => { const h = D.status.hook; return h && h.problem ? h.problem + '.' : ''; };
// It leads the next start of a game, an app or a payload into nothing: said also while GT7 runs.
const hookStuck = () => /start no game/.test(hookProblem());
const nothingIn = () => { const l = D.status.launch; return !!NOT_IN[l.stage] && l.failed !== WHEELS_ONLY; };
const jobRuns = () => { const j = D.career && D.career.job; return j && (j.state === 'running' || j.state === 'waiting') ? j : null; };
// What is going on, one thing: [mood, text, short text for phones]
function stateNow() {
    const s = D.status, l = s && s.launch, job = jobRuns();
    if (D.stopped) return ['', 'GT7 Enhanced Edition is stopped', 'Stopped'];
    if (D.lost) return ['bad', 'No connection to the PS5', 'No connection'];
    if (job) return ['busy', `Working on the saves, ${job.percent} %`, `Saves, ${job.percent} %`];
    if (hookStuck()) return ['bad', 'Restart the PS5 now, start nothing before', 'Restart the PS5'];
    if (cleans() === 'waiting' && running()) return ['warn', 'Close GT7 now, then the clean files go in', 'Close GT7 now'];
    if (cleans() === 'copying') return ['busy', 'Copying the game files, GT7 opens and closes by itself', 'Copying the game files'];
    if (cleans()) return ['busy', `Working on the game files, ${D.cleaner.percent} %`, `Game files, ${D.cleaner.percent} %`];
    if (cleaned() && s.gameRunning !== 1) return ['good', 'The clean files are in, start GT7 again', 'Start GT7 again'];
    if (starting()) return ['busy', 'GT7 is starting', 'GT7 is starting'];
    const restart = /Restart the PS5/.test(l.failed);
    if (s.gameRunning === 1) {
        if (unreportedAt) return ['warn', ...unreported().slice(0, 2)];
        if (startAgain()) return ['bad', 'Do not play: close GT7 and start it again', 'Close GT7 now'];
        if (l.stage === CHANGED) return ['bad', 'Close GT7 now, this copy is not known', 'Close GT7 now'];
        if (restart) return ['bad', 'GT7 is running unchanged, restart the PS5', 'Restart the PS5'];
        if (nothingIn()) return ['bad', 'GT7 is running without your settings', 'Settings are not in'];
        if (careerProblem()) return ['bad', 'GT7 could not load your career', 'Career not loaded'];
        if (D.start && D.start.enabled && D.start.last.result === 'asking') return ['busy', 'GT7 is asking about your career', 'GT7 is asking'];
        if (D.start && D.start.enabled && D.start.last.result === 'loading') return ['busy', 'GT7 is loading your career', 'Loading the career'];
        if (l.failed && !leftOut()) return ['bad', 'GT7 is running, not everything is on', 'Not everything is on'];
        if (l.stage === ALL_OFF) return ['warn', 'GT7 is running, everything is turned off', 'Everything is off'];
        return ['good', 'GT7 is running with your settings', 'GT7 is running'];
    }
    if (D.career && D.career.auto.running) return ['busy', 'Making a backup', 'Making a backup'];
    if (s.gameRunning < 0) return ['warn', 'Not known if GT7 is running', 'GT7: not known'];
    if (restart || /Restart the PS5/.test(hookProblem())) return ['bad', 'Restart the PS5', 'Restart the PS5'];
    if (hookProblem() && !(s.engineActive && inFolder(hookProblem()))) return ['bad', 'Not ready, the launch hook is not in', 'Not ready'];
    if (startAgain()) return ['bad', 'GT7 was closed, start it again', 'GT7 was closed'];
    if (l.stage === CHANGED) return ['bad', 'GT7 was closed, this copy is not known', 'GT7 was closed'];
    if (hookProblem()) return ['bad', 'GT7 gets no settings now', 'No settings now'];
    if (launchProblem() || careerProblem()) return ['bad', 'The last start had a problem', 'Problem at the start'];
    return s.engineRunning ? ['good', 'Ready, GT7 is closed', 'Ready, GT7 is closed'] : s.engineActive ? ['warn', 'Getting ready', 'Getting ready'] : ['warn', 'Turned off, GT7 starts unchanged', 'Turned off'];
}
let stateText = '';
function stateLine() {
    const [mood, long, short] = stateNow(), text = phone ? short : long, dot = $('state').firstChild, t = $('state').lastChild, s = D.status;
    dot.className = mood;
    document.body.classList.toggle('lost', D.lost);
    $('ver').textContent = D.update ? `${s.version}, ${D.update.version} is available` : s ? s.version : '';
    if (text === stateText) return;
    // A number that counts changes in place, everything else fades.
    const counts = text.replace(/\d+/g, '') === stateText.replace(/\d+/g, '');
    stateText = text;
    if (counts || !t.textContent) { t.textContent = text; return; }
    t.style.opacity = 0;
    setTimeout(() => { t.textContent = stateText; t.style.opacity = 1; }, 200);
}
