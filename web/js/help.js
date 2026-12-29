// SPDX-License-Identifier: GPL-3.0-only
// Help: how it works, the file cleaner, updates, credits, and the payload itself.
function para(title, text) {
    const r = el('f row text st', (title ? `<h2>${title}</h2>` : '') + `<p>${text}</p>`);
    return r;
}
SCREENS.help = () => {
    const s = el(), st = D.status;
    s._sig = () => JSON.stringify([D.status.engineRunning, D.status.engineActive, D.status.gameRunning, D.status.config.autostart, D.update && D.update.version, misfit()]);
    s.appendChild(head('Help', `GT7 Enhanced Edition ${esc(st.version)}`));
    const post = (path, done) => call(path, '').then(r => { takeStatus(r); done(); }, e => dialog('That did not work', esc(e.message), [['Close', closeDialog]]));
    const icon = () => post('/api/shortcut/reinstall', () => { closeDialog(); note('The icon is on the home screen.'); });
    const report = row('Report a problem', misfit() ? 'Your copy of GT7 does not fit: the report says where' : 'A text about the last start, to copy into an issue on GitHub', '', openReport);
    s.appendChild(list([
        D.update && row(`Version ${esc(D.update.version)} is available`, 'What is new, and where to get it', '', () => openScreen('update')),
        misfit() && report,
        row('How it works', 'First start, saves, and what to do when something is off', '', () => openScreen('guide')),
        row('File cleaner', 'For a game copy with changed files', '', () => openScreen('cleaner')),
        !misfit() && report,
        row('Credits and licence', '', '', () => openScreen('about')),
        toggle('Turn on by itself', 'As soon as the payload is loaded', !!st.config.autostart, v => config({autostart: v ? 1 : 0})),
        st.engineActive
            ? row('Turn off until the next start of the payload', 'GT7 then starts unchanged', '', () => dialog('Turn it off?', 'GT7 starts without Offline Mode and everything else until you turn it on again.', [['Turn off', () => post('/api/engine/stop', () => closeDialog()), 'main'], ['Cancel', closeDialog]]))
            : row('Turn on', 'GT7 starts with your settings', '', () => post('/api/start', () => note('GT7 Enhanced Edition is on.'))),
        row('Put the icon back', 'The GT7 Enhanced Edition icon on the PS5 home screen', '', () => D.status.iconOnRequest
            ? dialog('Put the icon on the home screen?', 'Nobody has tried this on your firmware yet. It changes the program behind the home screen for a moment. If the PS5 behaves oddly after it, restart it. The page works without the icon, too, on a phone or PC.', [['Put it there', icon, 'main'], ['Cancel', closeDialog]])
            : icon()),
        row('Stop the payload', 'This page closes too', '', () => stopPayload('Stop GT7 Enhanced Edition?', 'This page works again when the payload is loaded again.', 'Load the payload again to use it.', {})),
    ], 'wide'));
    return s;
};
function stopPayload(title, text, after, body) {
    dialog(title, (running() ? 'GT7 is running. ' : '') + text, [['Hold to stop', () =>
        call('/api/payload/stop', form(body)).then(() => { D.stopped = true; stateLine(); const d = dialog('GT7 Enhanced Edition is stopped', after, null); d._busy = true; hints(); }, e => dialog('Not stopped', esc(e.message), [['Close', closeDialog]])), 'hold'], ['Cancel', closeDialog]]);
}
const texts = (title, sub, parts) => () => { const s = el(); s.appendChild(head(title, sub)); s.appendChild(list(parts.map(p => para(p[0], p[1])), 'wide')); return s; };
SCREENS.guide = texts('How it works', 'From the first start to what helps when something is off.', [
    ['Start', 'Load the payload after every restart of the PS5, wait for the message that it is ready, then start GT7 from here or from the home screen. The game files are never changed.'],
    ['New in version 1.2.0', 'The career of a newer GT7, 1.72 or 1.73, can be brought into the offline game: start a new career, go to the world map, close GT7, then import it in Save Data. Cars and menu books that GT7 1.71 does not have stay out, and the collector level ends at 70. A part that only the newer GT7 has may be missing or wrong on a car. No real save of 1.72 has been tried yet. Your online save is not changed, and Undo the import is there. Paint and wheels stay with their cars now: after restoring an older backup, or after an import when cars had been sold offline, cars could get those of another car.'],
    ['New in version 1.1.2', 'An online save of a newer GT7, 1.72 or later, is not offered at the start and not imported any more: GT7 1.71 cannot read it and crashed. The career in it stays as it is. When a newer GT7 also changed driver, styles or liveries, they are left out while you play offline, and nothing is written over them.'],
    ['New in version 1.1.1', 'Firmware 14.40 works now, and a copy of GT7 that the PS5 keeps locked on firmware 14 is recognised. An online save that broke off, so that its end is missing, is not offered and not imported; a few breaks cannot be seen. The file cleaner knows a second copy with another GT7 mod in its files, and says so plainly when it does not know one. Cleaning the files says on the PS5, too, when they were clean already.'],
    ['New in version 1.1.0', 'Downshift at any speed, in Extras. The file cleaner works right on the PS5; no player has reported a really changed copy cleaned with it yet. A GT7 with another GT7 mod in its files, made by someone else, is closed at its start, 1.0.1 let it run without patches. PPSA01316, firmware 9.60 to 11.60 and firmware 14 are new.'],
    ['Your firmware', 'Tested up to 1.2.0 on 13.00 with PPSA01317. On 13.60 and 13.42 players have 1.1.0 running. 12.00 to 12.70, 13.20 and 13.40 should work, but are not tested. On 14.10 and 14.23 players have 1.1.1 running, with PPSA01316. On 14.40 GT7 and an offline career run, racing and saving are not reported yet. On 14.42 a player has races, saving and Balance working. On 14.00 a player says that it works. Nobody has tried 9.60 to 11.60, 14.20 and 14.22 yet. On firmware 14 the PS5 can lock an original copy, as seen with one from disc: nothing goes in then, a dump works. Does it work on yours, or not? Report a problem in Help makes a text to send. Below 13.00 the eboot.bin has to be in the game itself.'],
    ['The game', 'It works with PPSA01317, version 01.710.000: an original copy from disc or store, or one with clean files. PPSA01316 works for players on 13.60, 14.10 and 14.23, but was not tested here. Each has saves of its own. With both on one PS5 it works with one of them: start the other one once, then restart the PS5, and it is that one. If GT7 is not a copy it knows, it is closed a few seconds after its start to protect your online career: another GT7 mod in the files, made by someone else, can empty it. Start GT7 on this page then says what to do, and on firmware 13.00 to 13.60 the file cleaner in Help makes the files clean again, right on the PS5. The eboot.bin has to be in the game itself: with one in a backports folder nothing goes in. Only from firmware 13.00 on a clean or an original one may be there.'],
    ['Your online career', 'It is in a save on this PS5. Offline play uses another save, and the career in the online save stays as it is. GT7 Enhanced Edition also keeps a copy of it from before the first offline start, so wait for the message that it is ready. Some other GT7 mods, made by someone else, empty the online career at their first start: copy your saves before you use one.'],
    ['Import your online career', 'Without an offline career, GT7 asks at its start: import, or a new career. You can also choose before that in Save Data. The career of a newer GT7, 1.72 or 1.73, is not offered at the start: begin a new career, then import it here. With an offline career, close the game, open Save Data and choose Import online career. You can undo that there.'],
    ['What is imported', 'Your cars, credits, progress and settings. Two parts that only the online game uses are left out. Liveries are saves of their own and stay as they are. The import only reads the online save. Playing offline writes your driver and styles into it, so a copy from before is kept.'],
    ['Backups', 'One is made every time you close GT7, if something changed. Before every import and every restore the save you have is backed up as well. Without an offline save a restore needs one start of GT7: only GT7 can make a save, and the backup then takes its place. Use another save tool only after a restart of the PS5 without GT7 Enhanced Edition loaded: on a PS5 where it had run, the console switched itself off twice when a save tool was loaded. The cause is not known.'],
    ['Back to the online game', 'Save Data, Go back to the online save: the online save is put back as it was before you played offline, and the offline career moves to Backups. After that the page shows how to stop using GT7 Enhanced Edition. Nothing changes on the servers of GT7.'],
    ['The offline save is gone', 'The PS5 deletes a save that it cannot open. GT7 then says so and starts no new career by itself. Close it, open Save Data and restore the last good backup. If you deleted the save yourself, choose Go on without it there.'],
    ['A save from somewhere else', 'A copy of sdimg_sce_sdmemory from this PS5 can be added in Save Data, Phone or PC. Saves of another PS5 cannot be opened.'],
    ['Something does not work', 'Close GT7 and start it again. If that does not help, restart the PS5. Do not run GT7Patcher or ps-patch-system at the same time. If one of them was loaded, restart the PS5 before you load GT7 Enhanced Edition: loading it on top can switch the PS5 off.'],
]);
SCREENS.about = texts('Credits and licence', 'GT7 Enhanced Edition is free software under the GNU General Public License, version 3. There is no warranty.', [
    ['GT7Patcher', 'jimnastic89. This project is built on it.'],
    ['Offline patches', 'High-Speed007 and PSVIETHOA, tested by Dr.Yenyen.'],
    ['Online to offline import', 'Found by this project and also given to GT7Patcher. The direction here is another one: collecting cars by driving, not by adding credits, which spoils the game in the long run.'],
    ['Fixes', 'huntyh, neonoxd, strongt1me, PopperTop, WonderWerks and dougheater.'],
    ['Methods and tools', 'illusionyy (ps-patch-system), drakmor (ShadowMountPlus), John Törnblom (elfldr), earthonion (Garlic SaveMgr).'],
    ['Race times and difficulty', 'gtplus.app and the Gran Turismo Wiki on Fandom.'],
    ['Dealer prices', 'The day by day list of gt7info by ddm999.'],
    ['Maps, flags and font', 'Natural Earth, public domain. Flags from flag-icons by Panayiotis Lipiridis, MIT License. Titillium Web by the Accademia di Belle Arti di Urbino, SIL Open Font License 1.1.'],
    ['Source code', `github.com/${REPO}`],
    ['', 'This project has no connection to Polyphony Digital or Sony Interactive Entertainment. Gran Turismo is their trademark.'],
]);

/* ---------- updates ---------- */
// 1.1.0-test2 comes before 1.1.0 and after 1.1.0-test1.
const versionParts = v => { const m = /^v?(\d+)\.(\d+)\.(\d+)(?:-test(\d+))?$/i.exec(String(v).trim()); return m && m.slice(1).map(x => x === undefined ? Infinity : +x); };
function newer(a, b) {
    const x = versionParts(a), y = versionParts(b);
    if (!x || !y) return false;
    const i = x.findIndex((n, k) => n !== y[k]);
    return i >= 0 && x[i] > y[i];
}
async function checkUpdate() {
    try {
        const r = await fetch(`https://api.github.com/repos/${REPO}/releases?per_page=30`, {headers: {Accept: 'application/vnd.github+json'}});
        if (!r.ok) return;
        const l = (await r.json()).filter(x => !x.draft && !x.prerelease && newer(x.tag_name, D.status.version)).sort((a, b) => newer(a.tag_name, b.tag_name) ? -1 : 1);
        if (!l.length) return;
        D.update = {version: l[0].tag_name.replace(/^v/i, ''), notes: l.map(x => [x.name || x.tag_name, x.body || 'No notes.'])};
        stateLine();
        refresh();
        await call('/api/update-notify?version=' + encodeURIComponent(D.update.version));
    } catch (e) { /* Without a connection to GitHub there is nothing to say. */ }
}
SCREENS.update = () => texts(`Version ${esc(D.update.version)}`, `You have ${esc(D.status.version)}. Get the new one at github.com/${REPO}/releases.`, D.update.notes.map(n => n.map(esc)))();

/* ---------- file cleaner ---------- */
SCREENS.cleaner = () => {
    const s = el(), files = embedded('clean-manifest').files.filter(f => !f.unchanged).sort((a, b) => b.required - a.required);
    s.appendChild(head('File cleaner', 'For a copy of version 01.710.000 whose files were changed for playing offline. The clean ones are made from your own files.'));
    const here = cleanRows();
    s._sig = () => { here._look(); return ''; };
    if (ON_PS5) {
        s.appendChild(list([here, para('On a PC', 'For firmware below 13.00, firmware 14, PPSA01316 and without ShadowMountPlus. Open http:// and the address of this PS5 and :7210, then Help, File cleaner. Choose the files of the game folder there, and it gives you the clean ones to copy back.'),
            para('Files it looks at', files.map(f => esc(f.path)).join('\n'))], 'wide'));
        return s;
    }
    s.appendChild(cleaner(files, here));
    return s;
};
