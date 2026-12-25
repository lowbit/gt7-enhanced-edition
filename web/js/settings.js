// SPDX-License-Identifier: GPL-3.0-only
// Game Settings, the flag and Extras.
const LANGUAGES = ['Japanese', 'English (US)', 'English (UK)', 'French', 'Spanish', 'German', 'Italian', 'Dutch', 'Portuguese', 'Russian', 'Polish', 'Turkish', 'Greek', 'Korean', 'Chinese (Traditional)', 'Chinese (Simplified)',
    'Danish', 'Norwegian', 'Swedish', 'Finnish', 'Czech', 'Hungarian', 'Portuguese (Brazil)', 'Spanish (Latin America)', 'Arabic', 'Thai', 'Chinese (ZH)'];
const COUNTRIES = embedded('countries');
const SHAPES = ['16:10', '21:9 wide', '32:9 very wide', '3:2', '4:3', '5:4', '2:1', '2.35:1', '2.39:1'];
const REGIONS = [[0, 'My own'], [1, 'Australia'], [2, 'Europe'], [3, 'United States'], [4, 'Japan'], [5, 'United Kingdom']];
const REGION_UNITS = {1: [2, 0, 0, 2, 2, 1], 2: [2, 0, 0, 1, 2, 1], 3: [1, 1, 1, 1, 1, 2], 4: [0, 0, 0, 0, 0, 1], 5: [2, 1, 0, 1, 2, 1]};
const REGION_KEYS = ['language', 'speed', 'mass', 'power', 'torque', 'temperature'];
// The payload lists the options in its own order: that alone is no change.
const configSig = () => { const c = D.status.config; return JSON.stringify([Object.assign({}, c, {patches: c.patches.slice().sort()}), running()]); };
const nextStart = () => running() ? 'GT7 is running: changes take effect after you close it and start it again.' : 'Changes take effect the next time GT7 starts.';
const byName = l => l.map((n, i) => [i, n]).sort((a, b) => a[1] < b[1] ? -1 : 1);

/* ---------- the car DLC needs the place of three other options ---------- */
const DLC = 'unlock_vehicle_dlcs', WITH_DLC = 'Cannot be used together with Car DLC (Extras).';
function setDlc(on) {
    const c = D.status.config;
    if (on) {
        const had = DLC_TIED.filter(patch);
        localStorage.setItem('beforeDlc', JSON.stringify({patches: had, country: c.country}));
        setPatches([DLC], DLC_TIED);
        if (c.country >= 0) config({country: -1});
        return;
    }
    const b = JSON.parse(localStorage.getItem('beforeDlc') || 'null') || {patches: [], country: -1};
    localStorage.removeItem('beforeDlc');
    setPatches(b.patches, [DLC]);
    if (b.country >= 0) config({country: b.country});
}
// The cars stay in the save, so this is more than a switch: a backup first is offered.
function askDlc(tied, turnOn) {
    const u = D.career && saveUser(), why = !D.career ? 'The saves have not been read yet.' : !u || !u.offline.found ? 'There is no offline career yet.' : savesLocked(), several = users().filter(x => x.offline.found).length > 1;
    const backup = () => {
        const now = savesLocked();
        if (now) { refuse(now); return; }
        // A backup that cannot help later is no reason to go on.
        jobDialog('Backing up', '/api/career/backup', {uid: u.uid}, j => { if (j.result.damaged || !j.result.readable) backedUp(j); else { turnOn(); note('The backup is made, and Car DLC is on. The backup stays until you delete it.'); } });
    };
    dialog('Turn Car DLC on?', 'At its next start GT7 puts these cars into your garage and saves them there, 37 cars in a test. Turning Car DLC off again may not take them out. The way back is a backup from before.'
        + (why ? ` It cannot be made now. ${esc(why)}` : several ? ` It counts for every player on this PS5, the backup is of ${esc(u.name)}.` : '')
        + (tied.length ? `\n\n${tied.join(', ').replace(/, ([^,]*)$/, ' and $1')} cannot be used together with it and will be turned off. Turning Car DLC off brings ${tied.length > 1 ? 'them' : 'it'} back.` : ''), [
        !why && ['Back up, then turn on', backup, 'main'], [why ? 'Turn on' : 'Turn on without a backup', turnOn], ['Cancel', closeDialog]].filter(Boolean));
}

/* ---------- Game Settings ---------- */
SCREENS.settings = () => {
    const s = el(), c = D.status.config;
    s._sig = configSig;
    s.appendChild(head('Game Settings', 'Offline, the game starts with US settings. Choose your own here. ' + nextStart()));
    const one = (title, sub, key, options, own_) => choice(title, sub, options, c[key], v => { config(own_ ? {[key]: v, preset: 0} : {[key]: v}); if (own_ && c.preset) redraw(); });
    const country = row('Flag', 'Next to your name in races', '', () => openScreen('flag'));
    country.querySelector('.val').innerHTML = flagName(c.country);
    if (patch(DLC)) blocked(country, WITH_DLC);
    s.appendChild(list([
        choice('Region', 'Sets the language and all units below in one step', REGIONS, c.preset, v => {
            const p = REGION_UNITS[v], set = {preset: v};
            if (p) { REGION_KEYS.forEach((k, i) => { set[k] = p[i]; }); set.units = 1; }
            config(set);
            redraw();
        }),
        one('Language', 'Of the texts in the game', 'language', [[-1, 'Console language']].concat(byName(LANGUAGES)), true),
        toggle('Use the units below', "Off: the game keeps its own units", !!c.units, v => { config({units: v ? 1 : 0}); redraw(); }),
        ...(c.units ? [
            one('Speed', 'Speedometer and top speeds', 'speed', [[0, 'km/h'], [1, 'mph']], true),
            one('Weight', 'Weight of the cars', 'mass', [[0, 'kg'], [1, 'lb']], true),
            one('Power', 'Engine power', 'power', [[0, 'PS'], [1, 'HP'], [2, 'kW']], true),
            one('Torque', 'Pulling force of the engine', 'torque', [[0, 'kgfm'], [1, 'ft-lb'], [2, 'Nm']], true),
            one('Temperature', 'Air and track', 'temperature', [[1, '°C'], [2, '°F']], true)] : []),
        country,
        one('Screen shape', 'Experimental, for screens that are not 16:9. On a normal TV, 21:9 made no difference in a test', 'aspect', [[-1, "16:9, the game's"]].concat(SHAPES.map((n, i) => [i, n]))),
    ], 'wide'));
    return s;
};

/* ---------- the flag ----------
   The game's own first, then the one in use, then all by letter; left and right jump a letter. */
const flagPicture = i => `<i class="flag" style="background-position:${i % 8 * 100 / 7}% ${(i >> 3) * 100 / (Math.ceil(COUNTRIES.length / 8) - 1)}%"></i>`;
const flagName = i => i < 0 ? '<span>As in the game</span>' : `${flagPicture(i)}<span>${COUNTRIES[i][1]}</span>`;
SCREENS.flag = () => {
    const s = el(), now = D.status.config.country, letters = el('letters st'), rows = [], first = {};
    const sorted = COUNTRIES.map((c, i) => [c[1], i]).sort((a, b) => a[0].localeCompare(b[0], 'en'));
    s.appendChild(head('Flag', 'The flag next to your name in races. ' + nextStart()));
    const add = (i, letter) => {
        const r = el('f row pick st', `<div class="t">${flagName(i)}</div><div class="val">${i === now ? TICK : ''}</div>`);
        r._go = () => { config({country: i}); goBack(); };
        r._letter = letter;
        r._sideName = 'Letter';
        r._focus = () => all(letters, 'b').forEach(b => b.classList.toggle('on', b.textContent === letter));
        // To the start of the letter before or after this one.
        r._side = d => {
            const keys = Object.keys(first), at = keys.indexOf(letter), to = at + d;
            focusOn(at < 0 ? d > 0 ? first[keys[0]] : rows[0] : to < 0 ? rows[0] : first[keys[Math.min(to, keys.length - 1)]]);
        };
        rows.push(r);
        return r;
    };
    add(-1, '');
    if (now >= 0) add(now, '');
    sorted.forEach(x => {
        const letter = x[0].charAt(0).normalize('NFD').charAt(0), r = add(x[1], letter);
        if (!first[letter]) first[letter] = r;
    });
    letters.innerHTML = Object.keys(first).map(l => `<b>${l}</b>`).join('');
    letters.addEventListener('click', e => { const r = first[e.target.textContent]; if (r) { focusOn(r); if (phone) r.scrollIntoView({block: 'center'}); } });
    s._first = rows[now >= 0 ? 1 : 0];
    s.appendChild(list(rows, 'flags'));
    s.appendChild(letters);
    return s;
};

/* ---------- Extras ---------- */
const EXTRAS = [
    {id: 'offline_mode', name: 'Offline Mode', sub: 'Play the whole game without PSN or internet, with a save of its own. Used and legend cars have their real prices, and Brand Central needs no invitations'},
    {id: 'clock_fix', name: 'Right time in the game', sub: 'The clock in the game follows the clock of the PS5'},
    {id: 'opening_movie_skip', name: 'Skip the opening movie', sub: 'Hold Circle to skip it. The movie takes over 6 minutes and can play again at later starts'},
    {id: 'free_photo_camera', name: 'Free camera in replays', sub: 'In photo mode of a replay the camera can go anywhere, not only close to the track'},
    {id: 'music_jingle_filter', name: 'No short jingles', sub: 'Mutes the short tunes at the race start, at the finish and when you buy a car. All other music stays'},
    {id: 'wheel_offset_custom', name: 'More wheel offsets', sub: 'GT Auto lets you move the wheels further in or out, front and rear on their own'},
    {id: 'downshift_any_speed', name: 'Downshift at any speed', sub: 'With manual gears. The car rolls without engine braking until it is slow enough for that gear'},
    {id: 'quick_store_rotation', name: 'Quick dealer rotation', sub: 'Used Cars and Legend Cars offer other cars every minute, so the one you want comes sooner. Needs Offline Mode'},
    {id: DLC, name: 'Car DLC', sub: 'Puts the cars that are add-ons of the PlayStation Store into your garage. GT7 saves them there'},
    {id: 'unlock_power_pack', name: 'Power Pack', sub: "Sony's paid add-on: about 50 more events with qualifying and 24 hour races, 6 cars and 5,000,000 Cr. In the game it opens after Menu Book 9"},
];
SCREENS.extras = () => {
    const s = el(), f = D.status.freeCamera;
    s._sig = () => configSig() + JSON.stringify(D.status.freeCamera);
    s.appendChild(head('Extras', nextStart()));
    const rows = EXTRAS.map(x => {
        const r = toggle(x.name, x.sub, patch(x.id), on => {
            if (x.id === DLC) setDlc(on);
            else if (x.id === 'quick_store_rotation' && on) setPatches([x.id, 'offline_mode']);
            else if (x.id === 'offline_mode' && !on) setPatches([], [x.id, 'quick_store_rotation']);
            else setPatches(on ? [x.id] : [], on ? [] : [x.id]);
            redraw();
        });
        if (x.id === DLC) {
            const go = r._go, tied = DLC_TIED.filter(patch).map(id => id === 'race_info_display' ? 'Race Display' : 'More wheel offsets').concat(D.status.config.country >= 0 ? ['Flag'] : []);
            explain(r, 'Car DLC needs the place in the game that Race Display, More wheel offsets and Flag use. While it is on, those three are off. They come back when you turn it off.');
            if (!patch(DLC)) r._go = () => askDlc(tied, () => closeDialog(go));
        }
        return patch(DLC) && DLC_TIED.indexOf(x.id) >= 0 ? blocked(r, WITH_DLC) : r;
    });
    if (f.available) {
        rows.push(el('group st', 'Replay camera speed, until GT7 closes'));
        [['normal', 'Normal', 6, 60], ['fast', 'Fast', 12, 240], ['vertical', 'Up and down', 1, 20]].forEach(x => {
            const v = f[x[0] + 'Multiplier'];
            rows.push(sliderRow(x[1], `Game default ${x[2]}`, {lo: x[2], hi: Math.max(x[3], v), value: v, base: x[2], step: x[2], format: n => Math.round(n), marks: [[x[2], 'Game']], limit: Math.round, change: n => camera(x[0], n)}));
        });
    }
    s.appendChild(list(rows, 'wide'));
    return s;
};
// The camera values are sent with the ones they replace.
const cameraWanted = {};
const cameraSaver = saver(async () => {
    const f = D.status.freeCamera, names = ['normal', 'fast', 'vertical'], was = names.map(n => f[n + 'Multiplier']);
    const want = names.map((n, i) => cameraWanted[n] == null ? was[i] : cameraWanted[n]);
    names.forEach(n => delete cameraWanted[n]);
    takeStatus(await call('/api/live/free-camera', names.map((n, i) => `${n}=${want[i]}`).concat(names.map((n, i) => `expected${n.charAt(0).toUpperCase() + n.slice(1)}=${was[i]}`)).join('&')));
    shown();
}, () => call('/api/status').then(takeStatus));
function camera(name, v) { cameraWanted[name] = v; cameraSaver.later(); }
