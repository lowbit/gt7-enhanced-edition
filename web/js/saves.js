// SPDX-License-Identifier: GPL-3.0-only
// Save Data: careers, import, undo, backups, files to and from a phone or PC.
const ON_PS5 = PS5 || location.hostname === '127.0.0.1';
const MONTHS = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
let uploading = false;

// "2026-12-23 11:20:00" as "Today, 11:20", "Yesterday, 11:20" or "21 Dec 2026, 11:20"
function when(date) {
    const m = /^(\d+)-(\d+)-(\d+) (\d+:\d+)/.exec(date || '');
    if (!m) return date || 'Unknown';
    const day = new Date(+m[1], m[2] - 1, +m[3]), now = new Date(), days = Math.round((new Date(now.getFullYear(), now.getMonth(), now.getDate()) - day) / 864e5);
    return (days === 0 ? 'Today' : days === 1 ? 'Yesterday' : `${+m[3]} ${MONTHS[m[2] - 1]} ${m[1]}`) + ', ' + m[4];
}
// The day in a sentence: "today", "yesterday" or "on 21 Dec 2026"
const onDay = date => when(date).replace(/, [\d:]+$/, '').replace(/^\d/, 'on $&').replace(/^[TY]/, c => c.toLowerCase());
const hours = s => s < 3600 ? plural(Math.round(s / 60), 'minute') : plural(Math.round(s / 3600), 'hour');
const megabytes = n => n < 1e6 ? '1 MB' : `${credits(n / 1048576)} MB`;
function summary(c) {
    if (!c) return '';
    return [c.cars != null && plural(c.cars, 'car'), c.playSeconds != null && hours(c.playSeconds)].filter(Boolean).join(', ');
}

// The player shown: the one chosen in Save Data, until the home screen comes back, otherwise the one who plays now.
let userAt = '';
const users = () => D.career ? D.career.users : [];
const playing = () => D.career ? D.career.foreground : '';
function saveUser() {
    const l = users(), byId = id => l.filter(u => u.uid.toLowerCase() === id)[0], full = u => (u.offline.found ? 2 : 0) + (bestSource(u) ? 1 : 0);
    return byId(userAt) || byId(playing()) || l.slice().sort((a, b) => full(b) - full(a))[0] || null;
}
const ORDER = ['live', 'kept', 'bu', 'mine', 'add'];
const sourcesOf = u => u.sources.filter(s => s.hasCareer).sort((a, b) => (!!onlineProblem(a) - !!onlineProblem(b)) || (a.salvaged - b.salvaged) || ORDER.indexOf(a.key.split(':')[0]) - ORDER.indexOf(b.key.split(':')[0]));
// mine: a file that was added for this player. add: one without a player, by hand or by an older version. It may be anybody's, so it is never taken unless the player chooses it.
const bestSource = u => sourcesOf(u).filter(s => s.key.indexOf('add:') !== 0)[0];
// GT7 leaves such a career behind when somebody only looked into the game.
const emptyCareer = s => !!s.career && s.career.cars === 0 && !s.career.earned;
// Is it advice to bring this online career in? Only when it is further along. Not known, so no advice, when that is true for one value and not for another, or when a career could not be read. Cars do not count: they can be discarded.
function importHelps(u, s) {
    if (onlineProblem(s)) return false;
    const off = u.offline.career, on = s.career;
    if (!u.offline.found || off && emptyCareer(u.offline)) return true;
    if (!off || !on || off.playSeconds == null || on.playSeconds == null) return false;
    const more = ['playSeconds', 'earned', 'drivenKm'].map(k => on[k] - off[k]);
    return more.every(d => d >= 0) && more.some(d => d > 0);
}

// Why nothing can be done with the saves right now, or ''.
function savesLocked() {
    if (D.lost) return 'There is no connection to GT7 Enhanced Edition.';
    if (D.career.gameRunning || D.status.gameRunning !== 0) return 'GT7 is running. Close it first, then the saves can be changed.';
    return jobRuns() ? 'The saves are being worked on. Try again in a moment.' : '';
}
// The player's name behind a title, when there are several players.
const ofPlayer = u => users().length > 1 ? ` of ${esc(u.name)}` : '';
// GT7 cannot use saves at all: sce_sys/keystone is missing in this copy of it. No backup helps.
const NO_SAVES = 0x809f0001;
// GT7 itself could not open the save of this player at its last start.
const gt7Failed = u => lastUser(u) && D.start.last.result === 'load_failed' && !D.start.last.refused && [0x809f0003, NO_SAVES].indexOf(parseInt(D.start.last.load, 16)) < 0;
/* What is known about the offline save: 'none', 'good', 'damaged', 'not now' (could not be read, which says nothing about it), 'stuck' (that has lasted for minutes, or GT7 could not open it either),
   'unknown' (not read yet, or not since a job replaced it). */
function offlineState(u) {
    const o = u.offline, j = D.career.job;
    if (!o.found) return 'none';
    if (!D.career.scanned && j && j.state === 'done' && j.uid === u.uid && ['move', 'restore', 'go-back'].indexOf(j.kind) >= 0) return 'unknown';
    if (o.usable !== null) return o.usable ? 'good' : 'damaged';
    if (!o.error) return 'unknown';
    return !/Restart/.test(o.error) && (gt7Failed(u) || o.unreadSeconds >= 180) ? 'stuck' : 'not now';
}
const saveBroken = u => ['damaged', 'stuck'].indexOf(offlineState(u)) >= 0;
function brokenText(u) {
    const way = goodText(u);
    return (offlineState(u) === 'damaged' ? 'This save is damaged. ' : gt7Failed(u) ? 'Neither GT7 nor this page could open this save. ' : 'This save could not be read for several minutes. ')
        + (offlineState(u) === 'stuck' && !gt7Failed(u) ? 'If GT7 cannot open it either, ' + way.charAt(0).toLowerCase() + way.slice(1) : way);
}
// The payload knows of an offline career, and the save is not there any more. goodText: what can be done about it.
const goodText = u => { const b = goodBackup(u); return b ? b.career ? 'The last good backup can take its place.' : 'A backup of GT7Patcher may be able to take its place.' : 'There is no backup that could take its place.'; };
const goneText = u => 'The offline save is gone. The PS5 deletes a save that it cannot open. ' + goodText(u);
function noOffline(u) {
    if (u.restoring) return 'A backup is waiting to be put back. Finish that first.';
    if (u.gone) return goneText(u);
    if (!u.offline.found) return 'There is no offline career yet. ' + (patch('offline_mode') ? 'Start GT7 once, play until the world map opens, then close the game and come back.' : 'Turn on Offline Mode in Extras first.');
    if (saveBroken(u)) return brokenText(u);
    const now = offlineState(u);
    return now === 'good' ? '' : now === 'not now' ? notNow(u) : 'The offline career has not been read yet. Try again in a moment.';
}
const notNow = u => 'The offline save could not be read right now. That does not mean that it is damaged. ' + (/Restart/.test(u.offline.error) ? 'Restart the PS5.' : 'It is read again by itself.');
const notReadNow = u => u.offline.found && u.offline.usable === null && !!u.offline.error;
// The payload's reason without the detail in brackets.
const plain = text => text.replace(/ \([^)]*\)/g, '');
// The newest backup that can help: not one that holds the same save as now. What is in those of GT7Patcher is not known.
const goodBackup = u => { const l = u.backups.filter(b => !b.same); return l.filter(b => b.career)[0] || l.filter(b => !b.kind)[0]; };

// The game's names for the parts of a save, where a player knows what they are.
const PART = {GARAGE: 'cars', PROGRESS: 'progress', QUEST: 'menu books', GMSTATS: 'statistics', EVTRECIV: 'event results', OPTION: 'settings', INVITEIV: 'invitations', GIFTIV: 'gifts', PAINTIV: 'paints',
    RACEASST: 'driving assists', SCAPES: 'Scapes', DRIVERIV: 'driver', DRFILEIV: 'driver file', LIVERYIV: 'liveries', STYLEIV: 'styles', WHEELIV: 'wheels'};
// "GARAGE, QUEST, STGDBK" as "cars, menu books and 1 other part"
function partWords(names) {
    const l = names.split(', ').filter(Boolean), known = l.filter(n => PART[n]).map(n => PART[n]), rest = l.length - known.length;
    if (rest) known.push(plural(rest, known.length ? 'other part' : 'part'));
    return known.length > 1 ? known.slice(0, -1).join(', ') + ' and ' + known[known.length - 1] : known.join('');
}
// Why GT7 does not offer the online save at its start.
const notOffered = s => s.tooNew ? 'The online save comes from a newer version of GT7.' : 'The online save broke off: its end is missing.';
// Why nothing can be imported from this online save, or ''.
function onlineProblem(s) {
    if (s.broken) return 'This online save broke off: its end is missing. Go back to the online save, in Save Data, may offer a whole first copy. Or add a whole copy in Phone or PC.';
    if (s.missing) return `This online save is not complete. Missing: ${partWords(s.missing)}.`;
    if (s.tooNew && !s.fit) return 'This online save comes from a newer version of GT7 that GT7 EE does not know yet, so it is not imported. The career in it stays as it is.';
    if (s.newer) return 'This online save comes from a newer GT7 than your offline career. If you imported an older save just now: start GT7, play until the world map opens, close it, then try again.';
    if (emptyCareer(s)) return 'This online save holds an empty career: no cars and no credits earned.';
    return s.error ? `This online save cannot be used: ${plain(s.error)}.` : '';
}

// What GT7 1.71 cannot have of the career of a newer GT7, as sentences. f: the payload's numbers.
const isAre = n => n === 1 ? 'is' : 'are';
function staysBehind(f) {
    const x = [];
    if (f.carsOut) x.push(`${plural(f.carsOut, 'car')} that GT7 1.71 does not have`);
    if (f.booksOut) x.push(`${plural(f.booksOut, 'menu book')} of the newer GT7`);
    x.push('notes that only the newer GT7 knows');
    return `Left out: ${x.join(', ')}.` + (f.levelFrom ? ` Collector level ${f.levelFrom} becomes 70.` : '');
}
const lostStyles = f => { const n = f.stylesFirst + f.stylesPlain; return n ? `${plural(n, 'car')} had the paint and wheels of another car in the online save` : ''; };

/* ---------- the start of GT7 ---------- */
// GT7 cannot take the career of a newer GT7 at its start, the page can.
const NEWER_LATER = 'This online save comes from a newer version of GT7, so GT7 cannot take it at its start. Start a new career, go to the world map, close GT7, then import it here: most of it can be brought over.';
// What GT7 does at its next start when this player has no offline save: {choice: 'ask', 'import' or 'new', live: the online save GT7 reads, asks: GT7 would offer it, why: what keeps it from being imported}. Otherwise null.
function startChoice(u) {
    if (!D.start || !D.start.enabled || !patch('offline_mode') || u.offline.found) return null;
    const id = u.uid.toLowerCase(), has = l => l.indexOf(id) >= 0, live = u.sources.filter(s => s.key === 'live' && s.hasCareer)[0];
    return {choice: has(D.start.import_next) ? 'import' : has(D.start.new_career) ? 'new' : 'ask', live, asks: !!live && !live.broken && !live.tooNew,
        why: live ? onlineProblem(live) || (live.tooNew && NEWER_LATER) : D.career.scanned ? 'No online career was found on this PS5.' : 'The online save has not been read yet. Try again in a moment.'};
}
const NEXT = {
    ask: n => n.asks ? 'GT7 asks if you want your online career' : 'GT7 starts a new career',
    import: n => n.why ? 'Import, but that does not work now' : 'GT7 imports your online career',
    new: () => 'GT7 starts a new career',
};
const lastUser = u => !!D.start && D.start.last.user === u.uid.toLowerCase();
// The part of the save that GT7 refused at the last start, without the game's own name for it.
const refusedPart = u => lastUser(u) && D.start.enabled ? D.start.last.refused.replace(/ \([A-Z]+\)$/, '') : '';
// Everything the next start may lack: parts allowed at the start before count again.
const allowedParts = () => { const l = (D.start.without || '').split(', ').filter(Boolean).map(x => x.replace(/ \([A-Z]+\)$/, '')); return l.length > 1 ? l.slice(0, -1).join(', ') + ' and ' + l[l.length - 1] : l.join(''); };
const anywayWaits = u => !!D.start && D.start.anyway === u.uid.toLowerCase();
const careerProblem = () => !!D.start && D.start.enabled && (['load_failed', 'import_failed'].indexOf(D.start.last.result) >= 0 || (D.start.last.result === 'save_gone' && users().some(u => lastUser(u) && u.gone))) && D.start.anyway !== D.start.last.user;
// What came of the last start, as a sentence.
function lastStart() {
    const l = D.start.last, u = users().filter(lastUser)[0], here = running(), saved = u && u.offline.found, code = parseInt(l.import, 16);
    switch (l.result) {
    case 'none': return '';
    case 'loading': return here ? 'GT7 is loading the career.' : 'GT7 was closed before the career was loaded.';
    case 'save_gone': return u && u.gone ? 'GT7 did not find the offline save. Nothing else was changed.' : '';
    case 'restore_ready': return u && u.restoring ? 'GT7 made room for the backup.' + (here ? ' It goes in when GT7 is closed.' : '') : '';
    case 'asking': return u && u.gone && here ? 'GT7 says that the offline save is gone. Close it to restore a backup.' : here ? 'GT7 is asking: import the online career, or start a new one.' : 'GT7 was closed before its question was answered, so it comes again.';
    case 'loaded': return 'The last start loaded the offline career.';
    case 'imported': return here ? 'GT7 imported the online career. It is saved by itself.' : saved ? 'The last start imported the online career.' : 'The import was not saved, because GT7 was closed too soon.';
    case 'new_career': return 'The last start began a new career.';
    case 'not_asked': return 'GT7 could not show its question and began a new career. The online career can still be imported.';
    case 'online_broken': return 'The online save broke off: its end is missing. GT7 did not import it and began a new career. The career in it stays as it is. Go back to the online save may offer a whole first copy. Or add a whole copy in Phone or PC and import it.';
    case 'online_newer': return 'The online save comes from a newer version of GT7, so GT7 began a new career. Most of a career of 1.72 or 1.73 can be brought over: go to the world map, close GT7, then import it here.';
    case 'online_unreadable': return 'GT7 found no complete online save and began a new career.';
    case 'load_failed': return u && refusedPart(u) ? `GT7 could not read one part of the offline save: ${refusedPart(u)}. Nothing was changed.`
        : parseInt(l.load, 16) === NO_SAVES ? 'GT7 cannot use saves at all (0x809f0001). Your career is not damaged. Very likely the file sce_sys/keystone is missing in this copy of GT7: take it from the original package and pack the game again.'
        : parseInt(l.load, 16) === 0x809f0003 ? 'The PS5 was still busy with the offline save. Nothing was changed. Start GT7 again.' : 'GT7 could not read the offline save. Nothing was changed.';
    case 'import_failed': return (code >= 0x400 && code < 0x500 ? 'The online save broke off: its end is missing. GT7 did not import it.' : code >= 0x300 ? 'The online save is not complete, so GT7 did not import it.' : code >= 0x100 && code < 0x200 ? 'The online save comes from a newer GT7, so it was not imported.' : 'GT7 could not import the online career.') + ' Nothing was changed.';
    }
    return 'It is not known how the last start went.';
}
// A button for the saves: dim while it cannot work, and then it says why.
function savesButton(text, check, go, kind) {
    const why = savesLocked() || check, b = button(text, () => { const now = savesLocked() || check; if (now) refuse(now); else go(); }, kind);
    return why ? lock(b, why) : b;
}

/* ---------- save jobs ---------- */
// Starts a job and follows it. progress(job) for every look, progress(null) once the PS5 has not answered for some seconds. Resolves with the finished job.
async function runJob(path, body, progress) {
    const kind = path.split('/').pop(), uid = body.uid || body.id.split('-')[0], before = D.career.job ? D.career.job.id : 0, token = D.status.token;
    let id = 0, job = null, answered = performance.now();
    try { job = await call(path, form(body)); id = job.id; } catch (e) { if (!e.lost) throw e; }
    for (;;) {
        if (job) {
            answered = performance.now();
            D.career.job = job;
            stateLine();
            progress(job);
            if (job.state === 'done') break;
            if (job.state === 'failed') throw Error(job.error);
        } else if (performance.now() - answered > 3000) progress(null);
        await new Promise(r => setTimeout(r, job ? 300 : 1000));
        let now;
        try { now = await call('/api/career/job'); } catch (e) { if (!e.lost) throw e; job = null; continue; }
        // Only the answer to the first request was lost: the job is there.
        if (!id && now && now.id > before && now.kind === kind && now.uid === uid) id = now.id;
        if (!now || now.id !== id) {
            if (!id) takeStatus(await call('/api/status'));
            throw Error(!id && D.status.token === token ? 'The connection was lost before the PS5 got this, so nothing was changed. Try again.'
                : 'GT7 Enhanced Edition was started again while the saves were being worked on. Look at Save Data before you go on.');
        }
        job = now;
    }
    await getCareer().catch(() => {});
    await getStart().catch(() => {});
    return job;
}
function jobDialog(title, path, body, done) {
    const track = el('track', '<i></i>'), d = dialog(title, 'One moment.', null, track), began = performance.now();
    d._busy = true;
    hints();
    runJob(path, body, j => {
        d._busy = !!j; // without an answer the player may leave, the job goes on
        hints();
        d.querySelector('p').textContent = !j ? NO_ANSWER : j.state !== 'waiting' ? j.name + '.' : performance.now() - began > 1500 ? 'Waiting for another save job to end.' : 'One moment.';
        if (j) track.firstChild.style.transform = `scaleX(${j.percent / 100})`;
    }).then(j => { if (dlg === d) done(j); else note(`${title}: done.`); }, e => {
        getCareer().catch(() => {});
        if (dlg === d) dialog('That did not work', esc(e.message), [['Close', closeDialog]]); else note(`${title}: ${e.message}`);
    });
}
const NO_ANSWER = 'The PS5 does not answer, this page keeps asking. You can go back: the work does not need this page.';

/* ---------- screens ---------- */
const careerSig = () => JSON.stringify([D.start, patch('offline_mode'), D.career && [D.career.users, D.career.foreground, D.career.scanned, D.career.gameRunning, D.career.auto.running, D.career.auto.error, D.career.scanning, !!jobRuns(), D.status.gameRunning, D.lost], userAt]);
function careerCard(cls, title, c, date, missing) {
    const x = [];
    if (c) {
        if (c.playSeconds != null) x.push(['Play time', hours(c.playSeconds)]);
        if (c.earned != null) x.push(['Credits earned', credits(c.earned) + ' Cr']);
        if (c.drivenKm != null) x.push(['Driven', credits(c.drivenKm) + ' km']);
    }
    if (date) x.push(['Last saved', when(date)]);
    return el('card st career ' + cls, `<h2>${title}</h2>` + (missing ? `<p style="margin-top:26px">${esc(missing)}</p>` :
        `<div class="big">${c && c.cars != null ? plural(c.cars, 'car') : 'Found'}</div>${pairs(x)}`));
}
SCREENS.saves = () => {
    const s = el(), u = D.career && saveUser();
    s._sig = careerSig;
    const o = u && bestSource(u), import_ = !o || importHelps(u, o);
    s.appendChild(head('Save Data', import_ ? 'The online game keeps a full copy of your career on this PS5. Bring it into the offline game and carry on.' : 'Your offline career, its backups, and the online career on this PS5.'));
    if (!u) {
        s.appendChild(list([row(D.career && D.career.scanned ? 'No GT7 saves found' : 'Looking for your saves', 'Start GT7 once with Offline Mode on, then come back.', null, goBack)], 'wide'));
        return s;
    }
    const off = u.offline, now = offlineState(u), broken = saveBroken(u);
    s.appendChild(careerCard('a', 'Online career', o && o.career, o && o.date, o ? '' : D.career.scanned ? 'None found on this PS5. A copy of the save can be added from a phone or PC.' : 'Not read yet.'));
    s.appendChild(careerCard('b', 'Offline career', off.career, off.date, broken ? brokenText(u) : now === 'not now' ? notNow(u) : now === 'none' ? u.restoring ? 'A backup waits to be put back. Start GT7 once: it makes room for it and closes again.' : u.gone ? goneText(u) : 'None yet. It is made when you play with Offline Mode on.' : now === 'unknown' && (off.usable !== null || off.error) ? 'It was changed just now and is being read again.' : ''));
    const lines = [], a = D.career.auto, next = startChoice(u), waits = anywayWaits(u), refused = refusedPart(u), last = D.start && D.start.enabled && D.start.last;
    if (jobRuns()) lines.push('The saves are being worked on.');
    else if (D.career.gameRunning) lines.push('GT7 is running. These values are from the last time it was closed.');
    else if (D.career.scanning) lines.push('Reading the saves.');
    else if (a.running) lines.push('A backup is being made.');
    if (a.error) {
        // What the card says already is not said twice.
        const later = /right now|tried again/.test(a.error), why = later && notReadNow(u) ? '' : ' ' + esc(plain(a.error));
        lines.push(later ? `The last automatic backup was not made yet.${why}` : now === 'damaged' && /cannot be read/.test(a.error) ? 'A copy of the damaged save is in Backups.' : `<b>The last automatic backup was not made.${why}</b>`);
    }
    if (waits) lines.push(`The next start of GT7 goes on without: ${esc(allowedParts())}. This counts once.`);
    else if (last && last.user && (lastUser(u) || careerProblem())) {
        const other = lastUser(u) ? '' : users().filter(lastUser).map(x => esc(x.name) + ': ')[0] || '', text = other + esc(lastStart());
        if (text) lines.push(careerProblem() ? `<b>${text}</b>` : text);
    }
    if (lines.length < 3 && !a.error) lines.push('A backup is made by itself every time you close GT7.');
    s.appendChild(el('under st', lines.join('\n')));
    const now_ = users().filter(x => x.uid.toLowerCase() === playing())[0], several = users().length > 1 || (!!playing() && !now_);
    const good = (broken || u.gone) && goodBackup(u);
    const bring = savesButton('Import online career', o ? noOffline(u) || onlineProblem(o) : sourcesOf(u).length ? noOffline(u) : 'No online career was found. Play online once on this PS5, or add a copy of the save from a phone or PC.', () => { sourceAt = ''; openScreen('import'); }, import_ ? 'main' : '');
    const backUp = savesButton('Back up now', off.found ? '' : 'There is no offline career yet, so there is nothing to back up.', () => jobDialog('Backing up', '/api/career/backup', {uid: u.uid}, backedUp));
    const main = u.restoring ? off.found ? savesButton('Put the backup in now', '', () => restore(u, u.restoring), 'main') : button('Finish the restore', () => startForRestore(u), 'main')
        : u.gone && !good ? button('Go on without it', () => letGo(u), 'main')
        : next && !u.gone ? row('At the next start', NEXT[next.choice](next), null, () => openScreen('next'))
        : good ? button(good.career ? 'Restore the last good backup' : 'Restore a backup', () => backupMenu(u, good), 'main')
        : broken ? button('What you can do', () => cannotRepair(u), 'main')
        : import_ && bring;
    s._first = main || backUp;
    s.appendChild(list([
        several && choice('Player', !playing() ? '' : now_ === u ? 'Playing now' : now_ ? `${esc(now_.name)} is playing now` : 'Not playing now',
            users().map(x => [x.uid.toLowerCase(), esc(x.name), x === now_ ? ' (playing now)' : '']), u.uid.toLowerCase(), v => { userAt = v; redraw(); }),
        main,
        u.restoring && off.usable && button('Keep the save that is there', () => cancelRestore(u)),
        u.gone && good && !u.restoring && button('Go on without it', () => letGo(u)),
        broken && good && !good.career && button('What you can do', () => cannotRepair(u)), // that backup may be broken, too
        off.found && refused && !waits && savesButton('Start anyway once', '', () => startAnyway(u, refused)),
        off.found && u.lastImport && savesButton('Undo the import', '', () => undoImport(u)),
        backUp,
        button('Backups', () => openScreen('backups')),
        button('Phone or PC', () => openScreen('transfer')),
        !main && bring,
        off.found || overwritten(u) ? savesButton('Go back to the online save', noWayBack(u), () => { backAt = 'live'; openScreen('goback'); }) : wentBack(u) && button('Play without GT7 EE', () => openScreen('leave')),
    ], 'side'));
    return s;
};
// Puts a backup back. Without an offline save it waits until GT7 has made one: only GT7 can.
function restore(u, id, done) {
    jobDialog('Restoring', '/api/career/restore', {id}, j => { if (j.result.waiting) startForRestore(u); else (done || (() => dialog('Restored', 'The backup is your offline career now.', [['Close', closeDialog]])))(); });
}
function startForRestore(u) {
    const on = D.start && D.start.enabled, offline = patch('offline_mode');
    dialog('One step is left: start GT7', !offline ? 'The PS5 has no offline save that the backup could take the place of, and only GT7 can make one. Turn on Offline Mode in Extras, then come back here.'
        : 'The PS5 has no offline save that the backup could take the place of, and only GT7 can make one. ' + (on ? 'GT7 does it right after the start and tells you. Press OK, it closes, and the backup goes in by itself.' : 'Start GT7, wait until it has begun a new career, and close it after a minute. The backup then goes in by itself.')
        + `\n\nPlay as ${esc(u.name)}, or it does not work.`, [offline && ['Start GT7', () => closeDialog(startGame), 'main'], ['Do not restore', () => cancelRestore(u)], ['Later', closeDialog]].filter(Boolean));
}
const choose = (path, u) => call('/api/career/' + path, form({uid: u.uid})).then(getCareer).then(() => closeDialog(), e => dialog('That did not work', esc(e.message), [['Close', closeDialog]]));
const cancelRestore = u => dialog('Do not restore the backup?', 'It stays in Backups, and you can restore it later.', [['Do not restore', () => choose('cancel-restore', u), 'main'], ['Cancel', closeDialog]]);
const letGo = u => dialog(`Go on without the offline save${ofPlayer(u)}?`, `For when you deleted it yourself, or want to begin again. ${goodBackup(u) ? 'Your backups stay. ' : ''}After this you can choose what GT7 does at its next start.`, [['Hold to go on', () => choose('let-go', u), 'hold'], ['Cancel', closeDialog]]);
// What is left when no backup can take the place of a broken save.
function cannotRepair(u) {
    dialog('What you can do', (offlineState(u) === 'stuck' ? 'Restart the PS5 and start GT7 once more. If that does not help:\n\n' : '')
        + 'This save cannot be repaired here, and GT7 closes at every start while it is there. The save <b>gt7offline</b> of this player has to be deleted with a save manager, only that one, after a restart of the PS5 without GT7 Enhanced Edition loaded. GT7 then starts without an offline career.'
        + (bestSource(u) ? ' Your online career is a save of its own and can be imported after that.' : '')
        + '\n\n<b>Do not delete the data of GT7 in the PS5 settings. Your online career may go with it.</b>', [['Close', closeDialog]]);
}
function backedUp(job) {
    const r = job.result, stays = 'This backup stays until you delete it.';
    if (r.damaged) dialog('This save is damaged', `A copy of it was made anyway. ${stays} ` + (goodBackup(saveUser()) ? 'To play on, restore an older backup.' : 'There is no older backup that could take its place.'), [['Backups', () => closeDialog(() => openScreen('backups'))], ['Close', closeDialog]]);
    else if (!r.readable) dialog('Backed up, but not checked', `The backup could not be read right now. That does not mean that it is damaged. ${stays}`, [['Close', closeDialog]]);
    else dialog('Backed up', stays, [['Close', closeDialog]]);
}
// GT7 refused a part of this player's save: one start may go on without it.
function startAnyway(u, part) {
    const other = goodBackup(u);
    dialog(`Start${users().length > 1 ? ' for ' + esc(u.name) : ''} without this part?`, `GT7 could not read one part of your save: ${esc(part)}. If it starts anyway, that part begins empty and is saved that way. If GT7 stops at another part then, you can allow that one too.\n\n${other ? 'An older backup that works is the better way: take one from before the trouble. ' : ''}The save you have now is backed up first, and that backup stays.`, [
        other && ['Look at the backups', () => closeDialog(() => openScreen('backups'))],
        ['Hold to allow it once', () => {
            const why = savesLocked();
            if (why) refuse(why);
            else jobDialog('Preparing one start', '/api/career/start-anyway', {uid: u.uid}, () => dialog('Start GT7 now', `It goes on without: ${esc(allowedParts())}. This counts for one start.`, [['Start GT7', () => closeDialog(startGame), 'main'], ['Later', closeDialog]]));
        }, 'hold'], ['Cancel', closeDialog]].filter(Boolean));
}

// No offline career yet: what GT7 does at its next start.
SCREENS.next = () => {
    const s = el(), u = D.career && saveUser(), n = u && startChoice(u);
    s._sig = careerSig;
    s.appendChild(head('At the next start', `${users().length > 1 && u ? esc(u.name) + ' has' : 'There is'} no offline career yet. Choose what GT7 does when you start it.`));
    if (!n) { s.appendChild(list([row('There is nothing to choose now', u ? 'This is for a player without an offline career, with Offline Mode on.' : '', null, goBack)], 'wide')); return s; }
    const post = path => call('/api/start-check/' + path, form({user: u.uid})).then(r => { D.start = r; startAt = performance.now(); showSaved('saved'); refresh(); }, e => dialog('That did not work', esc(e.message), [['Close', closeDialog]]));
    const item = (key, title, sub, why, go) => {
        const r = row(title, sub, n.choice === key ? TICK : '', () => { const now = savesLocked(); if (now) refuse(now); else if (n.choice === key) goBack(); else go(); });
        r.classList.add('pick');
        return savesLocked() ? lock(r, savesLocked()) : why ? blocked(r, why) : r;
    };
    const rows = [
        item('ask', 'Ask me', n.asks ? 'GT7 shows a question when it starts: import your online career, or start a new one.' : n.live ? notOffered(n.live) + ' GT7 does not offer it and starts a new career. The career in it stays as it is.' : 'There is no online career on this PS5 to ask about, so GT7 starts a new career.', '', () => post('ask-again')),
        item('import', 'Import my online career', esc([summary(n.live && n.live.career), 'GT7 does not ask. It is saved by itself soon after the start.'].filter(Boolean).join('. ')), n.why, () =>
            jobDialog('Looking at the online career', '/api/career/import-at-start', {uid: u.uid}, () => dialog('GT7 imports it at its next start', 'It is saved by itself soon after the start.', [['Start GT7', () => closeDialog(startGame), 'main'], ['Close', closeDialog]]))),
        item('new', 'New career', n.live ? `GT7 does not ask. The online career stays${n.asks ? ', and you can still import it later' : ''}.` : 'GT7 starts from zero.', '', () => post('new-career')),
    ];
    s._first = rows[['ask', 'import', 'new'].indexOf(n.choice)];
    s.appendChild(list(rows, 'wide'));
    return s;
};
function undoImport(u) {
    const b = u.backups.filter(x => x.id === u.lastImport)[0], c = b && summary(b.career);
    // The backup named here, not the player: another page may have undone this import meanwhile, and then the one before it would be next.
    dialog(`Undo the import${ofPlayer(u)}?`, `The offline career from before the import comes back${c ? `: ${c}` : ''}. What you played since the import goes with it. The save you have now is backed up first.`, [
        ['Hold to undo', () => jobDialog('Undoing the import', '/api/career/restore', {id: u.lastImport}, () =>
            dialog('The import is undone', 'Your earlier offline career is back.', [['Close', closeDialog]])), 'hold'], ['Cancel', closeDialog]]);
}

/* ---------- back to the online save ----------
   goBack: 'kept' our copy goes in, 'live' the online save on the PS5 is good and stays, 'ask' both hold a career and not the same one, 'done' nothing is left to do, '' there is no online career. */
const wentBack = u => u.backups.some(b => /^(Before going back|The online save before)/.test(b.note));
// No offline career, but offline play has changed the online save.
const overwritten = u => !u.offline.found && u.goBack === 'kept';
function noWayBack(u) {
    if (!D.career.scanned) return 'The saves have not been read yet. Try again in a moment.';
    if (u.goBack === 'done') return 'The online save is in place already.';
    if (u.goBack === 'start') return 'There is no online save on this PS5 right now, and only GT7 can make one. Start GT7 once, close it and come back.';
    if (u.goBack) return '';
    return u.sources.some(s => s.key === 'bu' && s.hasCareer && !onlineProblem(s)) ? "The online save holds no whole career, and there is no copy of it from before. The PS5's own copy does hold one: it cannot be put back, but Import online career can use it."
        : 'There is no whole online career on this PS5 to go back to: not in the online save, and no copy of it from before.';
}
let backAt = 'live';
SCREENS.goback = () => {
    const s = el(), u = D.career && saveUser(), why = u ? noWayBack(u) : 'No saves of GT7 were found.', ask = u && u.goBack === 'ask', key = !u || why ? '' : ask ? backAt : u.goBack;
    s._sig = () => careerSig() + backAt;
    s.appendChild(head(`Go back to the online save${u ? ofPlayer(u) : ''}`, 'This PS5 as it was before you played offline. The offline career moves to Backups, and you can bring it back from there.'));
    if (why) { s.appendChild(list([row('This cannot be done now', why, null, goBack)], 'wide')); return s; }
    const from = u.sources.filter(x => x.key === key)[0], copy = key === 'kept';
    s.appendChild(careerCard('a', copy ? 'Comes back: first copy' : 'Stays: the online save', from.career, copy ? '' : from.date));
    s.appendChild(careerCard('b', 'Moves to Backups', u.offline.career, u.offline.date, u.offline.found ? saveBroken(u) ? brokenText(u) : '' : 'There is no offline career.'));
    const lines = [];
    if (ask) lines.push('<b>The online save and the first copy hold different careers.</b> ' + (copy ? '' : 'You played online after the copy was made, or offline play changed the online save. ') + 'Take the one you know.');
    else if (copy) lines.push(`GT7 Enhanced Edition made this copy ${onDay(from.date)}, before it changed anything.`);
    if (copy && u.sources.some(x => x.key === 'live' && x.error)) lines.push('<b>The online save on this PS5 could not be read, so nobody knows what is in it.</b> It goes into the backup as it is.');
    else if (copy) lines.push('What is replaced goes into the backup too and can be put back from there.');
    lines.push('Liveries and the driver file are saves of their own and stay as they are. Nothing changes on the servers of GT7.');
    s.appendChild(el('under st', lines.join('\n')));
    const hold = savesButton('Hold to go back', '', () => {
        const now = savesLocked();
        if (now) { refuse(now); return; }
        jobDialog('Going back', '/api/career/go-back', {uid: u.uid, source: key}, () => closeDialog(() => {
            if (scr !== s && scr._name !== 'goback') return;
            openScreen('leave');
            stack.pop(); // from there back to Save Data, not to this question
        }));
    }, 'hold');
    s.appendChild(list([hold, ask && choice('Take', '', [['live', 'The one on this PS5'], ['kept', 'The first copy']], backAt, v => { backAt = v; redraw(); })], 'side'));
    return s;
};
// The way out of GT7 Enhanced Edition. What the page cannot do itself is said.
SCREENS.leave = () => {
    const s = el(), others = users().filter(x => x !== saveUser() && x.offline.found).map(x => esc(x.name));
    s.appendChild(head('Play without GT7 Enhanced Edition', 'The online save is in place, the offline career is in Backups. GT7 Enhanced Edition is still loaded: if you start GT7 now, it asks for a career again.'));
    s._first = button('Stop it and remove the icon', () => stopPayload('Stop it and remove the icon?', 'The icon leaves the home screen, and this page closes. Your backups and settings stay on the PS5.' + (others.length ? ` Without GT7 Enhanced Edition ${others.join(' and ')} cannot play the offline career.` : ''), 'GT7 now starts as Polyphony made it.', {icon: 'remove'}), 'main');
    s.appendChild(list([
        para('First: the autoload', 'If your payload loader starts gt7-ee.elf by itself, take it out of that list first. This page cannot do that. Otherwise it comes back at the next restart, with its icon.'),
        s._first,
        para('What the PS5 may say', 'At the next start of GT7: "Your saved data was removed due to corruption." Nothing is broken. It means the offline career, which is not in its old place any more: it is in Backups. The online save stays as it is.'),
        para('If you change your mind', 'Load gt7-ee.elf again and restore the backup from before going back: Save Data, Backups. GT7 has to be started once for that, the page tells you when. The offline career is then as you left it.'),
    ], 'wide'));
    return s;
};

// Records only the online game uses; leaving them out is as it should be.
const ONLINE_ONLY = ['BATCHQUE', 'BROADCAS', 'DATALOGG'];
// And records that only the offline game has: they always stay.
const OFFLINE_ONLY = ['DATALOGGER', 'LRDTINV', 'LRTTINV', 'PPRECIV'];
const without = (names, known) => partWords((names || '').split(', ').filter(n => n && known.indexOf(n) < 0).join(', '));
const IMPORT_STEPS = ['Look at both careers', 'Back up the offline career', 'Read the online career', 'Convert it', 'Check the result', 'Put it in place'];
let sourceAt = ''; // chosen under "Take it from": the player and the source, so that it is never the choice of another player
const sourceId = (u, x) => u.uid + ' ' + x.key;
const carsOf = c => c && c.cars != null ? plural(c.cars, 'car') : '';
// What an import does, before the button is held: whose career goes, what comes and from where.
function importText(u, o) {
    const f = o.fit, on = f && o.career ? Object.assign({}, o.career, {cars: f.cars}) : o.career, off = u.offline.career, x = [], both = carsOf(on) && carsOf(off), fewer = both ? off.cars - on.cars : 0;
    if (o.salvaged) x.push('GT7 has written over the start of this online save. The rest was searched and a career was found, but something may be missing.');
    if (onlineProblem(o)) x.push(onlineProblem(o));
    else if (o.tooNew) x.push(`This career is from a newer GT7. ${f.cars} of ${plural(f.cars + f.carsOut, 'car')} ${isAre(f.cars)} brought over. ${staysBehind(f)} A part that only the newer GT7 has may be missing or wrong. Your online save is not changed.`);
    if (f && lostStyles(f)) x.push(`${lostStyles(f)}. ${f.stylesFirst + f.stylesPlain === 1 ? 'It gets' : 'They get'} the old look back, or a plain one.`);
    if (fewer > 2 && fewer * 5 >= off.cars) x.push(`You would have ${plural(fewer, 'car')} fewer than now.`);
    return (x.length ? `<b>${esc(x.join('\n'))}</b>\n` : '') + esc([
        both ? `${u.name}: ${carsOf(off)} ${off.cars === 1 ? 'becomes' : 'become'} ${carsOf(on)}` : `Player: ${u.name}`,
        `From: ${sourceName(o)}${o.key.indexOf('add:') ? '' : ', without a player'}`, `New: ${[summary(on), when(o.date)].filter(Boolean).join(', ')}`, `Now: ${[summary(off), when(u.offline.date)].filter(Boolean).join(', ')}`].join('\n'));
}
SCREENS.import = () => {
    const s = el(), u = saveUser(), l = u ? sourcesOf(u) : [], o = l.filter(x => sourceId(u, x) === sourceAt)[0] || (u && bestSource(u));
    s._sig = () => s._started ? s._shown : careerSig();
    s.appendChild(head(`Import online career${u ? ofPlayer(u) : ''}`, 'Your online career takes the place of the offline one. The offline one is backed up first, so you can undo this later in Save Data.'));
    if (!l.length) { s.appendChild(list([row('No online career found', '', null, goBack)], 'wide')); return s; }
    const box_ = el('steps'), track = el('track st', '<i></i>');
    IMPORT_STEPS.forEach(t => box_.appendChild(el('todo st', `<i></i>${t}`)));
    box_.appendChild(track);
    s.appendChild(box_);
    s.appendChild(el('under r st', o ? importText(u, o) : 'Nothing is chosen yet. A file without a player can be anybody\'s: look whose career it is before you import it.'));
    const locked = savesLocked() || noOffline(u) || (o ? onlineProblem(o) : 'Choose a file under Take it from first.'), start = button('Hold to import', () => {
        const why = savesLocked() || noOffline(u) || onlineProblem(o);
        if (why) { refuse(why); return; }
        const todo = all(box_, '.todo');
        s._busy = s._started = true;
        // The buttons are gone for good: this screen ends with the import.
        cur = null;
        side.style.pointerEvents = 'none';
        side.style.transition = 'opacity .2s linear';
        side.style.opacity = 0;
        setTimeout(() => side.remove(), 200);
        ring.classList.remove('y');
        hints();
        runJob('/api/career/move', {uid: u.uid, source: o.key}, j => {
            // Without an answer the player may leave, the import goes on.
            if (!j && s._busy && scr === s) note(NO_ANSWER);
            s._busy = !!j;
            if (scr === s) hints();
            if (!j) return;
            const at = j.state === 'done' ? todo.length : j.state === 'waiting' ? -1 : j.step - 1;
            todo.forEach((t, i) => { t.className = 'todo st ' + (i < at ? 'ok' : i === at ? 'go' : ''); });
            track.firstChild.style.transform = `scaleX(${j.state === 'done' ? 1 : j.percent / 100})`;
        }).then(j => {
            const left = without(j.result.dropped, ONLINE_ONLY), kept = without(j.result.kept, OFFLINE_ONLY);
            const f = j.result.fit, look = f && [f.stylesFirst && `${plural(f.stylesFirst, 'car')} got the old look back from the first copy of the online save`, f.stylesPlain && `${plural(f.stylesPlain, 'car')} got a plain one: choose paint and wheels again`].filter(Boolean).join(', ');
            const text = 'Done. Your online career is in the offline game now.' + (f && o.tooNew ? `\n${plural(f.cars, 'car')} came over. ${staysBehind(f)}\nLook at it in GT7. If something is wrong, Undo the import is in Save Data.` : '') + (look ? `\n${look}.` : '') + (left && !(f && o.tooNew) ? `\nLeft out: ${left}.` : '') + (kept ? `\nNot in the online save, so they stay from the offline career: ${kept}.` : '');
            if (scr !== s) { note(text); return; }
            s._busy = true;
            // A moment to see every step done, then home: Start GT7 is there, Undo is in Save Data.
            setTimeout(() => {
                s._busy = false;
                goHome(text);
            }, 700);
        }, e => {
            s._busy = false;
            getCareer().catch(() => {});
            if (scr !== s) { note('The import did not work. ' + e.message); return; }
            dialog('The import did not work', esc(e.message), [['Close', () => closeDialog(goBack)]])._back = () => closeDialog(goBack);
        });
    }, 'hold');
    if (locked) lock(start, locked);
    const from = l.map(x => [sourceId(u, x), esc(short(sourceName(x))), x.key.indexOf('add:') ? '' : ', without a player']);
    if (!bestSource(u)) from.unshift(['', 'Choose']); // stays there after the choice, so the frame does not jump onto the import
    const side = list([start, from.length > 1 && choice('Take it from', '', from, o ? sourceId(u, o) : '', v => { sourceAt = v; redraw(); })], 'side');
    s.appendChild(side);
    return s;
};
const short = name => name.length > 24 ? name.slice(0, 22) + '...' : name;
const fileOf = x => (/^(?:add|mine):(.*)/.exec(x.key) || [])[1];
function sourceName(x) { return {live: 'This PS5', kept: 'First copy', bu: 'System copy'}[x.key] || 'File ' + fileOf(x); }

const KINDS = {auto: 'Automatic', kept: 'Automatic, the last one of an earlier career', manual: 'Made by you', import: 'Before an import', restore: 'Before a restore', damaged: 'A damaged save', '': 'From GT7Patcher'};
const kindOf = b => /^Before GT7 was started without/.test(b.note) ? 'Before a start without one part' : /^Before going back/.test(b.note) ? 'Before going back to the online save' : /^The online save before/.test(b.note) ? 'The online save before another one' : KINDS[b.kind] || b.kind;
SCREENS.backups = () => {
    const s = el(), u = saveUser();
    s._sig = careerSig;
    s.appendChild(head('Backups' + (u ? ofPlayer(u) : ''), 'The last 10 automatic backups and the last 3 damaged saves are kept. All others stay until you delete them, about 64 MB each.'));
    const rows = u ? u.backups.map(b => row(when(b.date), esc([kindOf(b), b.same && 'the same save as now', summary(b.career)].filter(Boolean).join(', ')), megabytes(b.files.reduce((n, f) => n + f.size, 0)), () => backupMenu(u, b))) : [];
    s.appendChild(list(rows.length ? rows : [row('No backups yet', 'One is made every time you close GT7.', null, goBack)], 'wide'));
    return s;
};
const IN_BACKUP = {sdimg_gt7offline: 'Offline career', sdimg_sce_sdmemory: 'Online save', sdimg_sce_bu_sce_sdmemory: "The PS5's own copy of the online save"};
function backupMenu(u, b) {
    const has = name => b.files.some(f => f.name === name), offline = has('sdimg_gt7offline'), online = has('sdimg_sce_sdmemory');
    const text = [when(b.date), kindOf(b), summary(b.career)].filter(Boolean).join(', '), files = b.files.filter(f => IN_BACKUP[f.name]), locked = savesLocked();
    const get = f => { location.href = '/api/career/download?' + form({id: b.id, file: f.name}); closeDialog(); };
    const now = !offline ? 'It holds no offline career, only the online save of that time.' : b.same ? `It holds the same save you have now${refusedPart(u) ? ', so GT7 would refuse it again' : ''}.`
        : u.offline.found ? 'The save you have now is backed up first.' : 'It becomes your offline career again. GT7 has to be started once for that. The online save stays as it is.';
    dialog((locked || !offline ? 'Backup' : 'Restore this backup') + ofPlayer(u) + (locked || !offline ? '' : '?'), esc(locked ? `${text}. It cannot be restored now. ${locked}` : `${text}. ${now}`) + (online && offline ? ' The online save of that time is in it, too.' : ''), [
        !locked && offline && ['Hold to restore', () => {
            const why = savesLocked();
            if (why) refuse(why); else restore(u, b.id);
        }, 'hold'],
        !locked && online && ['Put its online save back', () => onlineBack(u, b)],
        !locked && ['Delete', () => dialog(`Delete this backup${ofPlayer(u)}?`, esc(text) + '. ' + (online ? `It holds ${offline ? 'the offline career and ' : ''}the online save of that time. ` : '') + 'It cannot be brought back.', [
            ['Hold to delete', () => call('/api/career/delete', form({id: b.id})).then(getCareer).then(() => closeDialog(), e => dialog('Not deleted', esc(e.message), [['Close', closeDialog]])), 'hold'], ['Cancel', closeDialog]])],
        !ON_PS5 && files.length && ['Download', () => files.length === 1 ? get(files[0]) : dialog('Download', 'Each save is a file of its own.', files.map(f => [IN_BACKUP[f.name], () => get(f)]).concat([['Cancel', closeDialog]]))],
        [locked || !offline ? 'Close' : 'Cancel', closeDialog]].filter(Boolean));
}
// The same way as "Go back to the online save", with the one that was replaced then.
function onlineBack(u, b) {
    if (u.goBack === 'start') { dialog('This cannot be done now', noWayBack(u), [['Close', closeDialog]]); return; }
    dialog(`Put this online save${ofPlayer(u)} back?`, 'It takes the place of the online save on this PS5.' + (u.offline.found ? ' Your offline career moves to Backups.' : '') + ' What is there now goes into a backup first.', [
        ['Hold to put it back', () => {
            const why = savesLocked();
            if (why) refuse(why);
            else jobDialog('Putting the online save back', '/api/career/go-back', {uid: u.uid, source: b.id}, () => dialog('The online save is back', 'What was there before is in Backups.', [['Close', closeDialog]]));
        }, 'hold'], ['Cancel', closeDialog]]);
}

SCREENS.transfer = () => {
    const s = el(), u = saveUser(), added = u ? u.sources.filter(fileOf) : [];
    s._sig = careerSig;
    s.appendChild(head('Phone or PC', ON_PS5 ? 'Files are sent and saved from a phone or PC in the same network.' : 'Add a copy of an online save, or keep your backups somewhere else.'));
    const rows = ON_PS5 ? [
        para('Open this page there', 'Type http:// and the address of this PS5 and :7210 into the browser. The address is in the PS5 settings: Network, View Connection Status, IPv4 Address.'),
        para('Then open Save Data, Phone or PC', 'There you can add a copy of an online save (sdimg_sce_sdmemory) and download your backups.')] : [
        row(`Add an online save${u ? ' for ' + esc(u.name) : ''}`, 'The file sdimg_sce_sdmemory of this player and this PS5, from FTP or a save manager (that one only after a restart of the PS5 without GT7 EE loaded)' + (users().length > 1 ? '. Another player: choose in Save Data' : ''), 'Choose', () => chooseUpload(u)),
        row('Download a backup', 'Open one and press Download', 'Backups', () => openScreen('backups'))];
    added.forEach(x => {
        const name = fileOf(x), own = x.key.indexOf('mine:') === 0;
        rows.push(row(esc(name), (own ? '' : 'Without a player, everybody sees it. ') + esc(x.hasCareer ? onlineProblem(x) || summary(x.career) || 'A career was found' : x.error || 'No career in it'), 'Remove', () => dialog('Remove this file?', esc(name) + ' is deleted from the PS5. Your saves stay as they are.', [
            ['Hold to remove', () => call('/api/career/remove-added', form(own ? {name, uid: u.uid} : {name})).then(getCareer).then(() => closeDialog(), e => dialog('Not removed', esc(e.message), [['Close', closeDialog]])), 'hold'], ['Cancel', closeDialog]])));
    });
    s.appendChild(list(rows, 'wide'));
    return s;
};
function chooseUpload(u) {
    const i = document.createElement('input');
    i.type = 'file';
    i.onchange = () => { if (i.files[0]) upload(i.files[0], u); };
    i.click();
}
// The file belongs to the player who was chosen when it was added.
function upload(file, u) {
    if (file.size > 512 * 1048576) { dialog('The file was not added', 'It is too large to be this save.', [['Close', closeDialog]]); return; }
    const track = el('track', '<i></i>'), d = dialog('Sending the file', 'Keep this page open.', null, track), x = new XMLHttpRequest();
    const name = file.name.replace(/[^A-Za-z0-9._-]+/g, '_').slice(-64);
    const end = (title, text) => { uploading = false; dialog(title, esc(text), [['Close', closeDialog]]); };
    d._busy = uploading = true;
    hints();
    x.open('POST', '/api/career/upload?' + form(u ? {name, uid: u.uid} : {name}));
    x.setRequestHeader('X-GT7-Token', D.status.token);
    x.upload.onprogress = e => { if (e.lengthComputable) track.firstChild.style.transform = `scaleX(${e.loaded / e.total})`; };
    x.onload = () => {
        if (x.status !== 200) { end('The file was not added', x.responseText || 'Error ' + x.status); return; }
        call('/api/career?rescan=1').then(c => { D.career = c; }).catch(() => {}).then(() => end('The file is on the PS5', 'It is being read now. If there is a career in it, Import online career can use it' + (u && users().length > 1 ? ` for ${u.name}.` : '.')));
    };
    x.onerror = () => end('The file was not added', 'The connection was lost.');
    x.send(file);
}
