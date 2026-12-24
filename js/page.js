// SPDX-License-Identifier: GPL-3.0-only
// The page: which files are in, what it shows, texts for files that cannot be used. Reading and joining saves is behind Saves.
const $ = id => document.getElementById(id);
const all = (root, q) => [].slice.call(root.querySelectorAll(q));
const SLOTS = ['online', 'offline'];

/* ---------- words ---------- */
const MONTHS = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
const number = n => Math.round(n).toLocaleString('en-US');
const plural = (n, word) => `${number(n)} ${word}${n === 1 ? '' : 's'}`;
const hours = s => s < 3600 ? plural(Math.round(s / 60), 'minute') : plural(Math.round(s / 3600), 'hour');
const size = n => n < 1048576 ? `${Math.max(1, Math.round(n / 1024))} KB` : `${(n / 1048576).toFixed(1)} MB`;
const two = n => String(n).padStart(2, '0');
function when(time) {
    const d = new Date(time);
    return `${d.getDate()} ${MONTHS[d.getMonth()]} ${d.getFullYear()}, ${two(d.getHours())}:${two(d.getMinutes())}`;
}

const START = {title: 'Bring your online career into the offline game', lead: 'Choose two files. This page makes a new offline save from them, with your online cars, credits and progress.'};
const FILE = {online: 'memory.dat', offline: 'gt7save.bin'};
const NAME = {online: 'online save', offline: 'offline save'};
// Why a file is not taken: what is wrong, and what to do.
const REFUSED = {
    locked: p => ['This file is still locked', `The console encrypts its saves. Take the save out with a save tool that decrypts it, then choose ${FILE[p.slot]}.`],
    container: p => ['This is the whole save, still closed', `The file that is needed lies inside it. Open it with a save tool and choose ${FILE[p.slot]} from there.`],
    bare: () => ['There is no career in this offline save', 'Start the offline game, play until the world map opens, close it, and copy the save again.'],
    empty: () => ['There is no career in this online save', 'It has no cars and no credits earned. An older copy of it can still hold your career: look on USB drives, on your computer and in your backups.'],
    missing: p => ['This online save is not complete', `Missing: ${p.parts}. Copy it from the console again, or take an older copy.`],
    newer: () => ['This online save is too new', 'It comes from a newer version of GT7 than your offline save. Take an older copy. Or did you bring in an older career before? Then start the offline game, play until the world map opens, close it, and copy the offline save again.'],
    damaged: () => ['This file is damaged', 'It ends in the middle or holds something that does not belong there. Copy it from the console again.'],
    zip: p => ['This ZIP file cannot be opened here', `Unpack it on your device, then choose ${FILE[p.slot]} from it.`],
    nothing: p => ['There is no save of GT7 in this ZIP', `The ${NAME[p.slot]} is a file called ${FILE[p.slot]}. Look for the ZIP that has it inside.`],
    other: p => ['This is not a career of GT7', `The ${NAME[p.slot]} is a file called ${FILE[p.slot]}. The other files next to it are not needed.`],
    twice: p => [`This is the ${NAME[p.slot === 'online' ? 'offline' : 'online']} again`, `That one is in already. Now the ${NAME[p.slot]} is needed. It is called ${FILE[p.slot]}.`],
    unread: () => ['The browser could not read this file', 'Copy it to this device first, then choose it again.'],
};

/* ---------- state ---------- */
let S = {}, working = false;

/* S: online and offline are the saves that are in, problem a file that was not taken, ask the saves to choose from, made the new save. */
function show(next, keepFocus) {
    S = next;
    const both = S.online && S.offline && !S.problem && !S.ask, view = S.problem ? 'refused' : S.ask ? 'ask' : both ? (S.made ? 'done' : 'both') : S.online || S.offline ? 'one' : 'start';
    document.body.dataset.view = view;
    $('circuit').hidden = !!both || view === 'ask';
    $('ask').hidden = view !== 'ask';
    $('compare').hidden = view !== 'both';
    $('done').hidden = view !== 'done';
    all(document, '#help .files').forEach(e => { e.hidden = !!both || view === 'ask'; });
    $('over').hidden = !S.problem;
    $('notice').textContent = both && !S.made && S.online.salvaged ? 'A part of the online save was written over. The career was still in it, and it is whole.' : !S.swapped ? '' : view === 'both' ? 'The two files were the other way round. Each is in its place now.' : view === 'one' ? `That was the ${NAME[S.online ? 'online' : 'offline']}. It is in its place now.` : '';


    let title = START.title, lead = START.lead;
    if (S.problem) {
        [title, lead] = REFUSED[S.problem.code](S.problem);
        $('over').textContent = `${S.problem.name} was not taken`;
    } else if (view === 'ask') {
        title = 'Which one?';
        lead = `There is more than one ${NAME[S.ask[0].kind]} in what you chose.`;
        choices();
    } else if (view === 'one') {
        title = 'One file is in';
        lead = S.online ? 'Now choose the offline save, the one you play with.' : 'Now choose the online save with your old career.';
    } else if (view === 'both') {
        const a = S.offline.career.cars, b = S.online.career.cars;
        title = a == null || b == null ? 'Both files are in' : `From ${plural(a, 'car')} to ${number(b)}`;
        lead = a > b ? 'Careful: the online career is the smaller one. It takes the place of the offline one, so keep your old file.'
            : 'The online career takes the place of the offline one. The two are not mixed, so keep your old file.';
    } else if (view === 'done') {
        title = 'The new save is ready';
        lead = 'Download it and put it on the console in place of the old one.';
    }
    $('title').textContent = title;
    $('lead').textContent = lead;
    SLOTS.forEach(station);
    if (view === 'both') compare();
    if (view === 'done') finish();
    // How far the line is driven: to the station that is next.
    document.body.dataset.at = both ? 'goal' : S.problem ? S.problem.slot : S.online ? 'offline' : 'online';
    if (!keepFocus) {
        scrollTo({top: 0});
        $('title').focus({preventScroll: true});
    }
}

function station(slot) {
    const li = $(slot), s = S[slot], bad = S.problem && S.problem.slot === slot, next = bad || (!S.problem && !s && (slot === 'online' || !!S.online));
    li.className = bad ? 'bad next' : s ? 'in' : next ? 'next' : '';
    li.querySelector('.found b').textContent = s ? s.career.cars == null ? 'Found' : plural(s.career.cars, 'car') : '';
    li.querySelector('.found span').textContent = s && s.career.playSeconds != null ? hours(s.career.playSeconds) : '';
    li.querySelector('.file').textContent = bad ? S.problem.name : s ? `${s.name}, ${size(s.size)}` : '';
    const b = li.querySelector('.btn');
    b.textContent = bad ? 'Choose another file' : s ? 'Change' : `Choose ${FILE[slot]}`;
    b.setAttribute('aria-label', bad || s ? `Choose another ${NAME[slot]}` : `Choose the ${NAME[slot]}, ${FILE[slot]}`);
    b.classList.toggle('hot', !!next);
    b.classList.toggle('again', !!s && !bad);
}

/* ---------- the comparison ---------- */
function dial(root, career, most) {
    const c = career.cars;
    root.querySelector('b').textContent = c == null ? '?' : number(c);
    root.querySelector('i').textContent = c == null ? 'cars not known' : c === 1 ? 'car' : 'cars';
    root.querySelector('.arc').style.strokeDasharray = `${c == null || !most ? 0 : c === most ? 200 : c / most * 100} 200`;
}
function compare() {
    const now = S.offline, after = S.online, most = Math.max(now.career.cars || 0, after.career.cars || 0);
    dial($('compare').querySelector('.now'), now.career, most);
    dial($('compare').querySelector('.after'), after.career, most);
    const value = (n, text) => n == null ? 'Not known' : text(n), rows = $('rows');
    rows.textContent = '';
    [['', 'Now', 'After'],
        ['Credits earned', ...[now, after].map(s => value(s.career.earned, n => number(n) + ' Cr'))],
        ['Play time', ...[now, after].map(s => value(s.career.playSeconds, hours))],
        ['Driven', ...[now, after].map(s => value(s.career.drivenKm, n => number(n) + ' km'))],
        ...now.date || after.date ? [['File from', ...[now, after].map(s => value(s.date, when))]] : [],
    ].forEach((cells, at) => {
        const row = rows.appendChild(document.createElement('div'));
        row.setAttribute('role', 'row');
        if (!at) row.className = 'sr';
        cells.forEach((text, i) => {
            const cell = row.appendChild(document.createElement('span'));
            cell.setAttribute('role', !at ? 'columnheader' : i ? 'cell' : 'rowheader');
            cell.textContent = text;
        });
    });
}
function finish() {
    dial($('done').querySelector('.dial'), S.online.career, S.online.career.cars);
    $('done').querySelector('.file').textContent = S.made.name;
}

/* ---------- more than one save of a kind ---------- */
function choices() {
    const list = $('ask').firstElementChild;
    list.textContent = '';
    S.ask.forEach(save => {
        const b = list.appendChild(document.createElement('li')).appendChild(document.createElement('button')), c = save.career;
        b.type = 'button';
        [['b', c.cars == null ? 'Cars not known' : plural(c.cars, 'car')], ['span', c.playSeconds == null ? '' : hours(c.playSeconds)], ['span', save.date ? when(save.date) : ''], ['i', save.from || save.name]].forEach(([tag, text]) => {
            b.appendChild(document.createElement(tag)).textContent = text + ' ';
        });
        b.addEventListener('click', () => place([save].concat(S.rest)));
    });
}

/* ---------- files ---------- */
/* Puts saves in their places, at most one of a kind, and joins them when both are there. slot: the place they were chosen for, if any. problem: a file among them that was not taken. */
function place(saves, slot, problem) {
    const next = {online: S.online, offline: S.offline, swapped: S.swapped};
    if (slot && saves.length && saves.every(s => s.kind !== slot)) {
        // Chosen for the wrong place: it goes where it belongs, unless that is taken.
        if (next[saves[0].kind]) return show(Object.assign(next, {problem: {code: 'twice', slot, name: saves[0].name}}));
        next.swapped = true;
    }
    // What was chosen for one place fills the other one only while that is empty.
    const free = saves.filter(s => !slot || s.kind === slot || !next[s.kind]);
    for (const kind of SLOTS) {
        const several = free.filter(s => s.kind === kind);
        if (several.length > 1) return show(Object.assign(next, {ask: several, rest: free.filter(s => s.kind !== kind)}));
        if (several.length) next[kind] = several[0];
    }
    // A file for this place was not taken: that is said, and the one from before is not used in its stead.
    const refused = problem && (!slot || problem.slot === slot);
    if (next.online && next.offline && saves.length && !refused) {
        try { Object.assign(next, Saves.join(next.online, next.offline)); } catch (e) {
            if (!e.code) throw e;
            next.problem = e;
            next[e.slot] = null;
        }
    } else if (problem) {
        const empty = next.online && !next.offline ? 'offline' : 'online';
        next.problem = Object.assign({}, problem, {slot: problem.slot || slot || empty});
    }
    show(next);
}
async function take(files, slot) {
    if (working || !files.length) return;
    working = true;
    $('notice').textContent = 'Reading the file.';
    try {
        const {saves, problem} = await Saves.read(files);
        place(saves, slot, problem);
    } finally { working = false; }
}
function download(made) {
    const a = document.createElement('a');
    a.href = URL.createObjectURL(made.blob);
    a.download = made.name;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 60000);
}

SLOTS.forEach(slot => {
    const li = $(slot), input = li.querySelector('input'), choose = () => input.click();
    li.querySelector('.btn').addEventListener('click', choose);
    li.querySelector('.ic').addEventListener('click', choose);
    input.addEventListener('change', () => { take([].slice.call(input.files), slot); input.value = ''; });
});
$('make').addEventListener('click', () => show(Object.assign({}, S, {made: Saves.pack(S.data, S.online.career.cars)})));
$('save').addEventListener('click', () => download(S.made));
all(document, '#ask .again, .acts .again, .todo .again').forEach(b => b.addEventListener('click', () => show({})));

let over = 0;
addEventListener('dragenter', e => { e.preventDefault(); over++; document.body.classList.add('over'); });
addEventListener('dragleave', () => { if (--over <= 0) { over = 0; document.body.classList.remove('over'); } });
addEventListener('dragover', e => e.preventDefault());
addEventListener('drop', e => {
    e.preventDefault();
    over = 0;
    document.body.classList.remove('over');
    const place = e.target.closest && e.target.closest('#online, #offline');
    take([].slice.call(e.dataTransfer.files), place ? place.id : undefined);
});

/* ---------- PS4 or PS5 ---------- */
function setConsole(c) {
    all(document, '[data-console]').forEach(b => b.setAttribute('aria-pressed', b.dataset.console === c));
    all(document, '[data-for]').forEach(e => { e.hidden = e.dataset.for !== c; });
    $('put-here').textContent = '';
    const steps = $('put-' + c).cloneNode(true);
    steps.removeAttribute('id');
    $('put-here').appendChild(steps);
}
all(document, '[data-console]').forEach(b => b.addEventListener('click', () => setConsole(b.dataset.console)));

/* ---------- drawing ---------- */
// The line runs through the middle of the stations at 18, 50 and 82 % of the width.
all(document, '#circuit .track path').forEach(p => p.setAttribute('d', 'M-20 235C60 235 95 165 180 165S400 95 500 95S735 150 820 150S960 40 1020 40'));
all(document, '#compare .track path').forEach(p => p.setAttribute('d', 'M-20 60C80 60 190 170 300 170S540 150 700 150S930 260 1020 260'));
all(document, '#done .track path').forEach(p => p.setAttribute('d', 'M-20 250C80 250 160 150 500 150'));

// Height lines, as on the home screen of GT7 Enhanced Edition.
(() => {
    const c = $('land'), g = c.getContext('2d'), S = 20, W = 108, H = 61, f = [];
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
})();

setConsole('ps4');
show({}, true);
