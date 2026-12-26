// SPDX-License-Identifier: GPL-3.0-only
// Start: load the data, show the home screen, keep looking.
async function begin() {
    fit();
    contours();
    for (;;) {
        try { takeStatus(await call('/api/status')); break; } catch (e) { D.lost = true; stateLine(); await new Promise(r => setTimeout(r, 1500)); }
    }
    D.lost = false;
    await look();
    mount('home');
    pollPads();
    pollLoop();
    if (!D.status.config.important) setTimeout(welcome, 700);
    setTimeout(checkUpdate, 4000);
}
function welcome() {
    if (dlg || stack.length || busy) return;
    const u = saveUser(), next = u && startChoice(u), found = u && bestSource(u) && importHelps(u, bestSource(u)) && !u.lastImport, done = then => () => { config({important: 1}); closeDialog(then); };
    dialog('Welcome', 'Offline Mode and balanced credits are on, and your save is backed up every time you close GT7. Everything can be changed here.' + (found ? '\n\nYour online career is still on this PS5. ' + (next && next.asks && next.choice === 'ask' ? 'GT7 asks at its next start if you want it in the offline game.' : 'It can be brought into the offline game.') : ''),
        [found && ['Look at my online career', done(() => { focusOn(targets()[0], true); openScreen('saves'); }), 'main'], [found ? 'Later' : 'Continue', done()]].filter(Boolean))._back = done();
}
// Before the first answer the line at the top is all there is.
begin();
