// SPDX-License-Identifier: GPL-3.0-only
// The home screen: every area is a place on a circuit.
// key, name, place on the 1920 x 1080 stage, place on the 360 x 590 phone map
// Both are drawn wider on a wider stage.
const PLACES = [
    ['save', 'Save Data', 560, 760, 180, 48], ['balance', 'Balance', 830, 420, 283, 150], ['hud', 'Race Display', 1190, 310, 270, 300],
    ['settings', 'Game Settings', 1590, 420, 275, 450], ['extras', 'Extras', 1690, 760, 88, 450], ['help', 'Help', 1400, 805, 92, 300], ['start', 'Start GT7', 1090, 868, 77, 150]];
const CIRCUIT = {
    wide: {w: 2160, h: 1220, dx: 120, dy: 70, d: 'M680 830C520 700 600 560 760 520S900 470 950 490S1120 420 1310 380S1560 330 1710 490S1930 640 1810 830S1500 850 1300 920S860 960 680 830Z'},
    phone: {w: 360, h: 590, dx: 0, dy: 0, d: 'M180 48C290 48 283 90 283 150S262 240 270 300S290 390 275 450S105 530 88 450S100 380 92 300S72 220 77 150S80 48 180 48Z'},
};
const TILE = {save: 'saves', balance: 'balance', hud: 'hud', settings: 'settings', extras: 'extras', help: 'help'};
let homeAt = 0;

const INTRO = {
    save() {
        const u = saveUser(), s = u && bestSource(u);
        if (!D.career || !D.career.scanned && !u) return ['Save Data', 'Looking for your saves.'];
        if (u && playing() && u.uid.toLowerCase() !== playing()) return ['Save Data', `The player at the PS5 has no saves of GT7 yet. Here are those of ${u.name}.`];
        const last = u && u.backups[0], tail = last ? ` Last backup: ${when(last.date)}.` : '';
        const next = u && startChoice(u);
        if (u && u.restoring) return ['A backup waits to be put back', u.offline.found ? 'One step is left in Save Data.' : 'Start GT7 once. It makes room for it and closes again.'];
        if (u && u.gone) return ['The offline save is gone', goodText(u)];
        if (u && saveBroken(u)) return [offlineState(u) === 'damaged' ? 'The offline save is damaged' : 'The offline save cannot be opened', goodBackup(u) ? goodBackup(u).career ? 'A backup can take its place.' : 'A backup may be able to take its place. See what you can do.' : 'No backup can take its place. See what you can do.'];
        if (u && offlineState(u) === 'not now') return ['Save Data', 'The offline save could not be read right now. It is read again by itself.'];
        if (u && refusedPart(u)) return anywayWaits(u) ? ['Ready for one start', `GT7 goes on without: ${allowedParts()}.`] : ['A part of the save was refused', `GT7 could not read it: ${refusedPart(u)}. See what you can do.`];
        if (next && next.choice === 'import') return ['Import at the next start', next.why ? 'That does not work now. Choose again in Save Data.' : 'GT7 brings your online career in when you start it.' + tail];
        if (next && next.choice === 'new') return ['New career at the next start', next.asks ? 'The online career can still be imported later.' : next.live ? notOffered(next.live) : 'GT7 starts from zero.'];
        if (next && next.live && !next.asks) return next.live.tooNew ? ['The online save is from a newer GT7', next.live.fit ? 'Start a new career, go to the world map and close GT7. Then most of the online one can be imported here.' : 'GT7 EE does not know this version, so it is not offered. GT7 starts a new career.'] : ['The online save broke off', 'Its end is missing, so GT7 does not offer it. See what you can do.'];
        if (next && next.live && !emptyCareer(next.live)) return ['Online career found', 'GT7 asks at its next start if you want it.'];
        if (u && u.lastImport) return ['Your career is offline', 'The online career is in the offline game.' + tail];
        if (s && importHelps(u, s)) return ['Online career found', 'Bring it into the offline game.' + (u.offline.found && !emptyCareer(u.offline) ? ' It would take the place of your offline career.' : '') + tail];
        return ['Save Data', (u ? 'Backups of your offline career.' : 'No saves of GT7 found yet.') + tail];
    },
    balance() {
        if (!D.mods) return ['Balance', ''];
        const b = D.mods.balance, n = ownCount(), mine = n ? ` ${plural(n, 'value is', 'values are')} your own.` : '';
        return b.events || b.rates || b.roulette ? [`${raiseCount()} races pay more`, 'Fair prizes for every race and better ticket odds.' + mine] : ["The game's own prizes", 'Balanced credits are off.' + mine];
    },
    hud() {
        if (!patch('race_info_display')) return ['Race Display', 'Choose what you see while driving.'];
        const l = hudItems();
        return [l.length ? `${l.filter(x => x.enabled).length} of ${l.length} items shown` : 'Race Display', 'Choose what you see while driving.'];
    },
    settings() {
        const c = D.status.config;
        return [(c.language < 0 ? 'Console language' : LANGUAGES[c.language]) + (c.units ? c.speed ? ', mph' : ', km/h' : ''), 'Language, units, flag and screen shape.'];
    },
    extras() { return [`${EXTRAS.filter(x => patch(x.id)).length} of ${EXTRAS.length} on`, 'Offline Mode, intro movie, replay camera and more.']; },
    help() { return D.update ? [`Version ${D.update.version} is available`, 'See what is new.'] : ['Help', 'How it works, file cleaner, credits.']; },
    start() {
        const s = D.status;
        if (hookProblem() && (!running() || hookStuck())) return [running() ? 'GT7 is running' : 'Not ready', hookProblem()];
        if (cleans()) return cleanStep().slice(0, 2);
        if (running() && starting()) return ['GT7 is starting', 'One moment.'];
        if (running() && unreportedAt) return unreported().slice(2);
        if (cleaned() && !running()) return ['Start GT7 again', 'The clean files are in.'];
        if (launchProblem()) return [startAgain() || s.launch.stage === CHANGED ? running() ? 'Close GT7' : 'GT7 had to be closed' : nothingIn() ? 'GT7 started without your settings' : 'Not everything went in', launchProblem()];
        if (careerProblem()) return ['Your career was not loaded', lastStart()];
        if (running() && s.launch.stage === ALL_OFF) return ['GT7 is running unchanged', 'Everything is turned off here.'];
        if (running()) return ['GT7 is running', leftOut() ? s.launch.failed + '.' : 'Have a good drive.'];
        const on = [patch('offline_mode') && 'Offline Mode', D.mods && D.mods.balance.events && 'balanced credits'].filter(Boolean).join(' and ');
        return s.engineRunning ? ['Everything is ready', on ? on.charAt(0).toUpperCase() + on.slice(1) + (on.indexOf(' and ') > 0 ? ' are on.' : on === 'Offline Mode' ? ' is on.' : ' are on.') : 'Offline Mode is off.']
            : s.engineActive ? ['Getting ready', 'GT7 can be started in a moment.'] : ['Start GT7', 'This also turns GT7 Enhanced Edition on.'];
    },
};

// Points along the circuit, measured once per layout; wide: how much wider than drawn.
function circuitLine(c, wide) {
    if (c.wide === wide) return c;
    const p = document.createElementNS('http://www.w3.org/2000/svg', 'path');
    p.setAttribute('d', c.d);
    c.length = p.getTotalLength();
    c.wide = wide;
    c.points = [];
    for (let i = 0; i < c.length; i += 4) { const q = p.getPointAtLength(i); c.points.push([q.x * wide, q.y]); }
    return c;
}
function nearest(c, x, y) {
    let best = 0, least = 1e9;
    c.points.forEach((p, i) => { const d = Math.hypot(p[0] - x, p[1] - y); if (d < least) { least = d; best = i; } });
    return best;
}

SCREENS.home = () => {
    userAt = '';
    const s = el(), c = phone ? CIRCUIT.phone : CIRCUIT.wide, wide = phone ? 1 : (W + 240) / c.w, map = el(), intro = el('intro swap'), car = el(), n = circuitLine(c, wide).points.length, line_ = `M${c.points.map(p => p.map(v => Math.round(v * 10) / 10).join(' ')).join('L')}z`;
    s.id = 'home';
    map.id = 'map';
    car.id = 'car';
    map.appendChild(contours());
    map.insertAdjacentHTML('beforeend', `<svg width="${c.w * wide}" height="${c.h}" fill="none"><path d="${line_}" stroke="#050506" stroke-width="${phone ? 14 : 22}"/><path d="${line_}" stroke="#55555e" stroke-width="${phone ? 2 : 3}"/></svg>`);
    map.appendChild(car);
    let at = 0, frame = 0;
    const put = v => { const p = c.points[(Math.round(v) % n + n) % n]; at = v; car.style.transform = `translate3d(${p[0]}px,${p[1]}px,0)`; };
    const text = (key, jump) => { const t = INTRO[key](); swapIn(intro, `<h2>${esc(t[0])}</h2><p class="sub">${esc(t[1])}</p>`, jump); };
    PLACES.forEach((o, i) => {
        const [key, name] = o, x = phone ? o[4] : o[2], y = phone ? o[5] : o[3], p = el('f pav', `<div class="ic">${icon(key)}</div><em>${name}</em>`), stop = nearest(c, (x + c.dx) * wide, y + c.dy);
        const X = c.points[stop][0], Y = c.points[stop][1];
        p.style.left = X + 'px';
        p.style.top = Y + 'px';
        p._plain = true;
        if (!phone) p._box = () => ({x: X - c.dx - 52, y: Y - c.dy - 52, w: 104, h: 104});
        p._go = key === 'start' ? startGame : () => openScreen(TILE[key]);
        p._focus = jump => {
            homeAt = i;
            map.style.transform = `translate3d(${(W / 2 + c.dx - X) * .09}px,${(540 - y) * .09}px,0)`;
            text(key, jump);
            cancelAnimationFrame(frame);
            if (jump) { put(stop); return; }
            const from = at;
            let way = ((stop - from) % n + n) % n, t0 = 0;
            if (way > n / 2) way -= n;
            const step = t => {
                if (!t0) t0 = t;
                const q = Math.min(1, (t - t0) / 620);
                put(from + way * (1 - Math.pow(1 - q, 3)));
                if (q < 1) frame = requestAnimationFrame(step);
            };
            frame = requestAnimationFrame(step);
        };
        map.appendChild(p);
    });
    s.appendChild(phone ? intro : map);
    s.appendChild(phone ? map : intro);
    // Only the text changes with new data, so the map never has to be built again.
    s._sig = () => {
        if (cur && !dlg && scr === s) text(PLACES[homeAt][0], true);
        map.lastChild.classList.toggle('off', !!(D.lost || running() || jobRuns() || D.starting));
        return '';
    };
    s._sig();
    return s;
};

// Height lines, drawn once.
let drawn = null;
function contours() {
    if (drawn) return drawn;
    const c = drawn = document.createElement('canvas'), g = c.getContext('2d'), S = 20, W = 108, H = 61, f = [];
    const hills = [[500, 300, 420, 1], [1500, 250, 360, .8], [1000, 700, 380, -.7], [1900, 900, 420, .9], [250, 1000, 360, .7], [1350, 1150, 300, .5], [2100, 200, 300, -.5], [820, 120, 260, .5]];
    c.width = W * S;
    c.height = H * S;
    for (let y = 0; y <= H; y++) for (let x = 0; x <= W; x++) {
        let v = .05 * Math.sin(x * .31 + y * .17) + .04 * Math.sin(y * .43 - x * .11);
        hills.forEach(b => { const d = Math.hypot(x * S - b[0], (y * S - b[1]) * 1.25) / b[2]; v += b[3] * Math.exp(-d * d); });
        f.push(v);
    }
    for (let level = -.7, n = 0; level < 1.3; level += .075, n++) {
        g.beginPath();
        for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
            const i = y * (W + 1) + x, a = f[i], b = f[i + 1], d = f[i + W + 2], e = f[i + W + 1], p = [];
            if ((a < level) !== (b < level)) p.push([x + (level - a) / (b - a), y]);
            if ((b < level) !== (d < level)) p.push([x + 1, y + (level - b) / (d - b)]);
            if ((e < level) !== (d < level)) p.push([x + (level - e) / (d - e), y + 1]);
            if ((a < level) !== (e < level)) p.push([x, y + (level - a) / (e - a)]);
            for (let k = 0; k + 1 < p.length; k += 2) { g.moveTo(p[k][0] * S, p[k][1] * S); g.lineTo(p[k + 1][0] * S, p[k + 1][1] * S); }
        }
        g.strokeStyle = n % 5 ? '#1b1b1f' : '#28282e';
        g.lineWidth = n % 5 ? 1.4 : 2;
        g.stroke();
    }
    return c;
}

/* ---------- starting the game ---------- */
// On the PS5 this page lies on top of the game it has started, also over a question of GT7, and only Circle takes it away, never Cross: so no button for it. _leaves: Circle closes the page, at once.
function overTheGame(title, text) {
    const d = dialog(title, text, [['Stay on this page', closeDialog]]);
    d._back = () => closePage(running, () => overTheGame('This page could not close itself', 'Press Circle once more, or press Options and choose Close Card. GT7 is under this page.'));
    d._leaves = true;
    queued = null; // a press from before was not meant for this
    hints();
}
// Three things look the same from outside, so the player goes through them in this order.
const MISFIT_WHY = '<br>1. Was another GT7 payload loaded since the PS5 was started? Restart the PS5 and load only this one.<br>2. Were the files changed for offline play? <b>Clean the files</b> makes them clean again.<br>3. Neither? Then this copy is new here: send the report.';
const AS_BEFORE = '<br>To play it as before: copy your saves, take GT7 EE out of the autoload and restart the PS5.';
function startGame(sure) {
    if (D.lost || jobRuns() || D.starting) {
        refuse(D.lost ? 'There is no connection to GT7 Enhanced Edition.' : jobRuns() ? 'The saves are being worked on. GT7 can start when that is done.' : 'GT7 is starting already.');
        return;
    }
    if (misfit() && sure !== true) {
        const other = otherVersion(), folder = !other && inFolder(launchProblem());
        dialog('This copy of GT7 does not fit', esc(launchProblem()) + (folder ? ' Take that file out of the folder or put the clean eboot.bin there, then start GT7 again.' + AS_BEFORE : other ? running() ? ' GT7 is running unchanged.' : ' GT7 starts unchanged.' : MISFIT_WHY + AS_BEFORE), [
            !other && !folder && ['Clean the files', () => closeDialog(() => { openScreen('cleaner'); if (cleansHere()) cleanHere(); }), 'main'], ['Report', () => closeDialog(openReport), other || folder ? 'main' : ''],
            !running() && ['Start GT7', () => closeDialog(() => startGame(true))], ['Close', closeDialog]].filter(Boolean));
        return;
    }
    if (running()) {
        dialog('GT7 is running', 'Balance and Race Display changes reach it while it runs. Everything else takes effect the next time GT7 starts.', [['Close', closeDialog]]);
        return;
    }
    const d = dialog('Starting GT7', 'One moment.', null);
    d._busy = D.starting = true;
    hints();
    stateLine();
    Promise.all(savers.map(s => s.now())).then(async () => {
        takeStatus(await call('/api/status')); // as it is now, not as it was at the last look
        if (!D.status.engineRunning) takeStatus(await call('/api/start', ''));
        takeStatus(await call('/api/game/start', ''));
    }).finally(() => { D.starting = false; stateLine(); }).then(() => PS5 ? overTheGame('Press Circle to go to GT7', 'GT7 is starting under this page. If it has a message or a question for you, you see it there.')
        : dialog('GT7 is starting', 'Have a good drive.', [['Close', closeDialog]]),
        e => dialog('GT7 did not start', esc(e.message), [['Try again', () => closeDialog(startGame), 'main'], ['Close', closeDialog]]));
}
