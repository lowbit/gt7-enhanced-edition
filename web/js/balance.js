// SPDX-License-Identifier: GPL-3.0-only
// Balance: the main switch, World Circuits, tickets, custom and arcade races.
const BALANCE = embedded('balance'), MAPS = embedded('maps'), PRIZES = embedded('event-names'), RACES = {};
MAPS.regions.forEach(g => g.tracks.forEach(t => {
    t.races = t[6].map(r => RACES[r[0]] = {id: r[0], name: r[1], layout: r[2], pp: r[3], minutes: r[4], place: t[0], game: PRIZES[r[0]][2], fair: BALANCE.events[r[0]] || PRIZES[r[0]][2]});
}));
const balanceOn = () => { const b = D.mods.balance; return b.events || b.rates || b.roulette; };
const standard = r => D.mods.balance.events ? r.fair : r.game;
const prize = r => own.events[r.id] || standard(r);
const raiseCount = list_ => (list_ || Object.keys(RACES).map(id => RACES[id])).filter(r => prize(r) > r.game).length;
const modsSig = () => JSON.stringify([D.mods && D.mods.balance, own]);
const WHY = 'GT7 is tuned towards spending real money: most races pay little, and the best cars cost millions. This corrects it. Every race pays for its length and difficulty, and tickets are worth opening.\n\nIt is the main patch of GT7 Enhanced Edition. You still have to win the races.';

SCREENS.balance = () => {
    const s = el(), card = el('card st example'), example = RACES[1004295];
    s._sig = () => modsSig() + (running() ? D.mods.state + D.mods.events.hook : '');
    s.appendChild(head('Balance', 'Racing pays what it is worth, so you can collect cars by driving.'));
    if (!D.mods) { s.appendChild(list([row('Reading the settings', '', null, goBack)], 'wide')); return s; }
    card.innerHTML = `<h2>${example.name}</h2><p class="sub">Nürburgring Nordschleife, 1st place</p><div class="vs"><div class="gp"><span>Game default</span><b>${credits(example.game)} Cr</b></div><div class="bp"><span>With balanced credits</span><b>${credits(example.fair)} Cr</b></div></div>`;
    const side = () => { const on = D.mods.balance.events; card.querySelector('.gp').classList.toggle('y', !on); card.querySelector('.bp').classList.toggle('y', on); };
    side();
    const set = on => { D.mods.balance = {rates: on, events: on, roulette: on}; if (!on) own = {rates: {}, events: {}, tickets: {}}; modsSaver.later(); };
    const n = ownCount(), part = (title, sub, to) => row(title, sub, '', () => openScreen(to));
    const main = toggle('Apply balanced credits', 'Fair prizes and ticket odds everywhere', balanceOn(), on => { set(on); side(); say(); });
    if (n) {
        const flip = main._go;
        main._go = () => {
            if (!balanceOn()) { flip(); return; }
            dialog('Turn balanced credits off?', `This also removes ${plural(n, 'value')} you changed yourself.`, [['Turn off', () => closeDialog(() => { set(false); refresh(); }), 'main'], ['Cancel', closeDialog]]);
        };
    }
    const races = Object.keys(RACES).length, rate = D.mods.rates.filter(r => r.name === 'CustomRace')[0];
    const parts = [part('World Circuits', ' ', 'world'), part('Tickets', ' ', 'tickets'), part('Custom and arcade races', ' ', 'custom')];
    // What each part does now. The switch above changes it while the screen stays.
    const say = () => [
        balanceOn() ? `${raiseCount()} of ${races} races pay more, none pay less` : 'What each race pays',
        balanceOn() ? 'Better cars, fewer smallest prizes' : 'The odds of each ticket',
        `${(own.rates.CustomRace || (D.mods.balance.rates ? rate.balance : rate.game)).toFixed(1)} times the credits, game default ${rate.game}`,
    ].forEach((text, i) => { parts[i].querySelector('small').textContent = text; });
    say();
    s.appendChild(list([
        explain(main, WHY),
        ...parts,
        n && row('Remove my own values', `${plural(n, 'value')} changed by you`, '', () => dialog('Remove your own values?', 'Everything goes back to the balanced values.', [
            ['Hold to remove', () => { own = {rates: {}, events: {}, tickets: {}}; modsSaver.later(); closeDialog(); }, 'hold'], ['Cancel', closeDialog]])),
        running() && row('In the running game', esc(`${D.mods.state} World Circuits: ${D.mods.events.hook}`), null, () => dialog('In the running game', esc(`${D.mods.state}\nWorld Circuits: ${D.mods.events.hook}\nA new prize shows the next time you open a race.`), [['Close', closeDialog]])),
    ], 'half'));
    s.appendChild(card);
    return s;
};

/* ---------- World Circuits ---------- */
SCREENS.world = () => {
    const s = el(), names = el('names swap');
    s.appendChild(el('wm', `<svg width="${W}" height="1080" viewBox="0 0 1920 1080" preserveAspectRatio="xMidYMid slice"><path class="far" d="${MAPS.world}"/></svg>`));
    s.appendChild(head('World Circuits', '', 'centre'));
    MAPS.regions.forEach((g, i) => {
        const races = [].concat.apply([], g.tracks.map(t => t.races)), up = raiseCount(races), round = 2 * Math.PI * 188;
        const d = el('f st dial n' + i, `<svg width="400" height="400" fill="none" stroke-width="16"><circle cx="200" cy="200" r="188" stroke="#26262b"/><circle class="arc" cx="200" cy="200" r="188" stroke-dasharray="${round * up / races.length} ${round}"/></svg><h2${g.name.length > 13 ? ' class="long"' : ''}>${g.name.toUpperCase()}</h2><b>${up}<small> / ${races.length}</small></b><p>races pay more</p>`);
        d._plain = true;
        d._go = () => openScreen('region', i);
        d._focus = jump => swapIn(names, `${g.tracks.length} locations<br>${g.tracks.map(t => t[0]).join(' &nbsp; ')}`, jump);
        s.appendChild(d);
    });
    s.appendChild(names);
    return s;
};
SCREENS.region = at => {
    const s = el(), g = MAPS.regions[at], panel = el('races swap'), side = (W - 1920) / 2;
    // A small map stays at the edge of the stage, and its tracks with it.
    const inset = t => g.insets.filter(b => t[2] >= b[0] && t[2] <= b[0] + b[2] && t[3] >= b[1] && t[3] <= b[1] + b[3])[0], edge = b => !b ? 0 : b[0] ? side : -side;
    const tracks = g.tracks.map(t => { const by = edge(inset(t)); return {x: t[2] + by, y: t[3], X: t[4] + by, Y: t[5]}; });
    // The map is drawn for a stage of 1920, with more land on both sides for a wider one.
    let m = `<svg width="${W}" height="1080" viewBox="${-side} 0 ${W} 1080"><path class="land" d="${g.land}"/>`;
    g.insets.forEach(b => {
        const place = `x="${b[0] + edge(b)}" y="${b[1]}" width="${b[2]}" height="${b[3]}"`;
        m += `<svg ${place} viewBox="${b.slice(0, 4).join(' ')}"><rect x="${b[0]}" y="${b[1]}" width="${b[2]}" height="${b[3]}" fill="#0f0f12"/><path class="land" d="${b[4]}"/></svg><rect ${place} fill="none" stroke="#34343b" stroke-width="1.5"/>`;
    });
    tracks.forEach(p => { m += `<line class="ln" x1="${p.x}" y1="${p.y}" x2="${p.X}" y2="${p.Y}"/>`; });
    if (phone) s.appendChild(head(g.name, 'Choose a track.')); else s.appendChild(el('wm', m + '</svg>'));
    const lines = all(s, '.ln'), dots = tracks.map(p => { const d = el('dot'); d.style.left = p.x + side + 'px'; d.style.top = p.y + 'px'; s.appendChild(d); return d; });
    s.appendChild(panel);
    g.tracks.forEach((t, i) => {
        const p = tracks[i], l = el('f lab', `<div><small>${t[1]}</small>${t[0]}</div><em class="n">${plural(t.races.length, 'race')}</em>`);
        l.style.left = p.X + side + 'px';
        l.style.top = p.Y + 'px';
        l._plain = true;
        if (!phone) l._box = () => ({x: p.X + side - l.offsetWidth / 2, y: p.Y - 32, w: l.offsetWidth, h: 64});
        l._go = () => openScreen('track', [at, i]);
        l._focus = jump => {
            lines.forEach((x, k) => x.classList.toggle('on', k === i));
            dots.forEach((x, k) => x.classList.toggle('on', k === i));
            const n = t.races.length > 9 ? 8 : 9;
            swapIn(panel, `<div class="w"><h2>${t[0]}</h2><p>${plural(t.races.length, 'race')}</p></div><div class="g3">${t.races.slice(0, n).map(r => `<p><span>${r.name}</span><em>${credits(prize(r))}</em></p>`).join('')}${t.races.length > n ? `<p><span>and ${t.races.length - n} more</span></p>` : ''}</div>`, jump);
        };
        s.appendChild(l);
    });
    return s;
};
SCREENS.track = at => {
    const s = el(), t = MAPS.regions[at[0]].tracks[at[1]], reel = el('reel'), film = el('film'), on = D.mods.balance.events;
    s._sig = modsSig;
    s.appendChild(head(t[0], phone ? 'Drag the bar to change what 1st place pays. The end of the bar is the limit.'
        : `Up and down change what 1st place pays. The mark is the balanced value, the end of the bar is the limit.`));
    t.races.forEach(r => {
        const c = el('f st race', `<div class="pp">${r.pp ? 'PP ' + r.pp : 'No PP limit'}${r.minutes ? ` &nbsp;/&nbsp; ${r.minutes} min` : ''}</div><h2>${r.name}</h2><p>${r.layout}</p><div class="pr"><span>1st place</span><b>${credits(prize(r))}</b></div><div class="gm">Game default ${credits(r.game)}</div>`);
        const bar = valueBar({lo: r.game, hi: 2 * r.fair, value: prize(r), base: standard(r), step: r.fair > 100000 ? 1000 : 500, show: c.querySelector('b'), format: credits, marks: r.fair > r.game ? [[r.fair]] : [],
            limit: Math.round, change: v => { if (v === standard(r)) delete own.events[r.id]; else own.events[r.id] = v; c.classList.toggle('own', v !== standard(r)); modsSaver.later(); }});
        c.classList.toggle('own', prize(r) !== standard(r));
        stepButtons(bar).forEach(b => c.querySelector('.pr').appendChild(b));
        c.appendChild(bar);
        c._adjv = d => bar.nudge(d * (repeats > 8 ? 5 : 1));
        c._reset = bar.reset;
        if (!on) c._resetName = "The game's value";
        film.appendChild(c);
    });
    reel.appendChild(film);
    s.appendChild(reel);
    return s;
};

/* ---------- custom and arcade races ---------- */
SCREENS.custom = () => {
    const s = el(), on = D.mods.balance.rates;
    s._sig = modsSig;
    s.appendChild(head('Custom and arcade races', "What you win, compared with the game's own amount for length and difficulty."));
    s.appendChild(list([['CustomRace', 'Custom races'], ['ArcadeSingle', 'Arcade races']].map(x => {
        const r = D.mods.rates.filter(y => y.name === x[0])[0], base = on ? r.balance || r.game : r.game;
        const line_ = sliderRow(x[1], `Game default ${r.game}x`, {lo: r.game, hi: r.max, value: own.rates[x[0]] || base, base, step: .1, format: v => v.toFixed(1) + 'x',
            marks: [[r.game, 'Game'], [r.balance || r.game, 'Balanced'], [r.max, 'Limit']], change: v => { if (v === base) delete own.rates[x[0]]; else own.rates[x[0]] = v; modsSaver.later(); }});
        if (!on) line_._resetName = "The game's value";
        return line_;
    }), 'wide'));
    return s;
};

/* ---------- tickets ----------
   Tickets 1 to 6 are the star tickets. The others are the game's own in Balance too, there is nothing to change on them. */
const PAPER = [['#8f5a3c', '#5e3520'], ['#7d7f86', '#4a4c53'], ['#8e3a3a', '#5a2020'], ['#6f827c', '#3c4c47'], ['#c08a26', '#7c5410'], ['#2b2a2e', '#0f0f11']];
const SLOTS = ['', '', '', '', 'Car', 'Better car', 'Top car', 'Parts', 'Better parts', 'Best parts', 'Invitation', 'Engine'];
const ticketData = id => D.mods.roulette.tickets.filter(t => t.id === id)[0];
function ticketNow(id) {
    const t = ticketData(id), fair = BALANCE.roulette[id], game = split(t.game), max = split(t.max);
    // A prize the game's ticket does not have starts with Balance's amount, so that it can get odds.
    const base = D.mods.balance.roulette ? fair : {rates: game.rates, values: game.values.map((v, i) => !game.rates[i] && max.rates[i] ? fair.values[i] : v)};
    return {base, now: own.tickets[id] || base, game, max};
}
// What a slot gives: the game keeps the car group (1 to 3) and the part group (0 to 2) in the value.
const slotName = (values, i) => i < 4 ? credits(values[i]) + ' Cr' : i < 7 ? ['Car', 'Better car', 'Top car'][values[i] - 1] || SLOTS[i] : i < 10 ? ['Parts', 'Better parts', 'Best parts'][values[i]] || SLOTS[i] : SLOTS[i];
const restSlot = max => max.rates.findIndex((r, i) => i < 4 && r === 100);
function ticketFace(id, cls) {
    const {now, game} = ticketNow(id), cars = r => r[4] + r[5] + r[6], a = cars(now.rates), b = cars(game.rates), least = now.values.slice(0, 4).filter((v, i) => now.rates[i] > 0)[0];
    const star = '<svg viewBox="0 0 24 24"><path d="M12 1.5l3.1 7.1 7.7.7-5.8 5.1 1.7 7.5L12 17.900l-6.700 4 1.700-7.500L1.200 9.300l7.700-.7z"/></svg>';
    const t = el('st tk ' + cls, `<h2>${id}-Star Ticket</h2><div class="ss">${Array(id + 1).join(star)}</div><p>Car <b>${a} %</b>${a !== b ? `, was ${b} %` : ''}<br>Smallest prize <b>${credits(least || 0)} Cr</b></p>`);
    t.style.setProperty('--t1', PAPER[id - 1][0]);
    t.style.setProperty('--t2', PAPER[id - 1][1]);
    if (id === 6) t.style.setProperty('--s', '#d9b250');
    return t;
}
SCREENS.tickets = () => {
    const s = el();
    s._sig = modsSig;
    s.appendChild(head('Tickets', 'Open a ticket to see or change its odds.'));
    for (let id = 1; id <= 6; id++) {
        const t = ticketFace(id, `f c${(id - 1) % 3} r${id > 3 ? 1 : 0}`);
        t._go = () => openScreen('ticket', id);
        s.appendChild(t);
    }
    return s;
};
SCREENS.ticket = id => {
    const s = el(), {base, now, game, max} = ticketNow(id), rest = restSlot(max), v = {values: now.values.slice(), rates: now.rates.slice()};
    let face = ticketFace(id, 'c0 r0'), restText;
    s._sig = modsSig;
    s.appendChild(head(`${id}-Star Ticket`, 'What is left over goes to the smallest prize.'));
    s.appendChild(face);
    const spare = () => 100 - v.rates.reduce((n, r, i) => i === rest ? n : n + r, 0);
    const keep = () => {
        const same = v.rates.every((r, i) => r === base.rates[i]) && v.values.every((x, i) => x === base.values[i]);
        if (same) delete own.tickets[id]; else own.tickets[id] = {values: v.values.slice(), rates: v.rates.slice()};
        modsSaver.later();
        const next = ticketFace(id, 'c0 r0');
        face.innerHTML = next.innerHTML;
    };
    const step = n => { const p = Math.pow(10, Math.floor(Math.log(n) / Math.LN10)); return p >= 1000 ? p / 2 : p; };
    const rows = [], amounts = [];
    max.rates.forEach((most, i) => {
        if (!most && !now.rates[i]) return;
        const was = game.rates[i] ? `Game default ${game.rates[i]} %${i < 4 && game.values[i] !== base.values[i] ? ` for ${credits(game.values[i])} Cr` : ''}` : "Not in the game's ticket";
        if (i === rest) {
            restText = row(`<span>${slotName(v.values, i)}</span>`, 'Takes what is left over', v.rates[i] + ' %');
            restText.classList.remove('f');
        } else rows.push(sliderRow(`<span>${slotName(v.values, i)}</span>`, was, {lo: 0, hi: most, value: v.rates[i], base: base.rates[i], step: 1, format: n => Math.round(n) + ' %', marks: base.rates[i] > 0 ? [[base.rates[i], D.mods.balance.roulette ? 'Balanced' : 'Game']] : [],
            limit: n => { n = Math.round(n); return Math.max(0, Math.min(n, v.rates[i] + spare())); },
            change: n => { v.rates[i] = n; v.rates[rest] = spare(); restText.querySelector('.val span').textContent = v.rates[rest] + ' %'; keep(); }}));
        if (i < 4 && max.values[i] > 1) {
            const line_ = i === rest ? restText : rows[rows.length - 1], low = Math.max(1000, step(base.values[i]));
            amounts.push(sliderRow(`Amount ${amounts.length + 1}`, game.rates[i] ? `Game default ${credits(game.values[i])} Cr` : "Not in the game's ticket", {lo: low, hi: max.values[i], value: v.values[i], base: base.values[i], step: step(base.values[i]), format: n => credits(n) + ' Cr',
                marks: [[base.values[i], D.mods.balance.roulette ? 'Balanced' : 'Game']], limit: Math.round, change: n => { v.values[i] = n; line_.querySelector('.t span').textContent = credits(n) + ' Cr'; keep(); }}));
        }
    });
    s.appendChild(list([el('group st', 'Odds')].concat(rows, restText || [], el('group st', 'Credits'), amounts), 'part'));
    return s;
};
