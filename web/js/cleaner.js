// SPDX-License-Identifier: GPL-3.0-only
// The file cleaner. On the PS5 the payload does the work (src/cleaner.c), with files chosen here web/cleaner-worker.js, in a worker of the browser.
// Can the PS5 do it right now?
const cleansHere = () => !!D.cleaner && !D.cleaner.blocked && D.cleaner.shadowmount === 1 && !running() && !cleans();
function cleanHere() {
    call('/api/cleaner/start', '').then(c => { takeCleaner(c); refresh(); wake(); }, e => dialog('The files cannot be cleaned now', esc(e.message), [['Close', closeDialog]]));
}
// What the first line of the screen says and does.
function cleanStep() {
    const c = D.cleaner, percent = c && c.percent + ' %';
    if (!c) return ['Clean the files on this PS5', 'Looking', '', () => {}];
    const busy = {copying: ['Copying the game files', 'GT7 opens for a few seconds and is closed again by itself. Leave the controller alone.'], reading: ['Checking the files', 'GT7 stays closed.'],
        restoring: ['Making the clean files', 'GT7 stays closed.'], waiting: running() ? ['Close GT7 now', 'The clean files are ready. They go in as soon as GT7 is closed.'] : ['Putting the clean files in', 'One moment. Do not start GT7 yet.'],
        placing: ['Putting the clean files in', 'One moment. Do not start GT7 yet.'], undoing: ['Putting everything back as before', 'One moment. Do not start GT7 yet.']}[c.state];
    if (busy) return [busy[0], busy[1], c.state === 'reading' || c.state === 'restoring' ? percent : '', () => refuse(busy[1])];
    if (c.state === 'done') return ['Start GT7 again', 'The clean files are in. The game itself was not changed.', '', () => startGame()];
    const start = title => {
        if (c.blocked) return [title, esc(c.blocked), '', () => refuse(c.blocked)];
        if (c.shadowmount !== 1) return [title, 'This needs ShadowMountPlus 1.7, and it is not running. Load it, or clean the files on a PC.', '', () => refuse('ShadowMountPlus is not running. Load it, or clean the files on a PC.')];
        if (running()) return [title, 'Close GT7 first. It is started for a few seconds and closed again by itself.', '', () => refuse('Close GT7 first.')];
        return [title, 'One minute, no PC. GT7 opens for a few seconds and is closed again by itself. ShadowMountPlus then lays the clean files over the game, the game itself is not changed.', '', cleanHere];
    };
    if (c.state === 'failed' && c.files.some(f => f.kind === 'unsupported')) return ['This copy is not known yet', esc(c.error), '', openReport];
    if (c.state === 'failed') { const again = start('Try again'); return [again[0], esc(c.error), '', again[3]]; }
    if (c.state === 'clean') return ['The files are clean already', 'No other GT7 mod, made by someone else, is in them. If GT7 was closed: take other GT7 payloads out of the autoload, restart the PS5 and load only GT7 EE. If it is closed again, send a report.', '', openReport];
    if (c.state === 'undone') { const again = start('Clean the files on this PS5'); return [again[0], 'The clean files are out. ' + esc(c.note), '', again[3]]; }
    return start('Clean the files on this PS5');
}
function cleanRows() {
    const work = row('', ' ', ''), out = row('Take the clean files out', 'GT7 then gets the old files again', '', () => dialog('Take the clean files out?', 'Only what was put in here goes. Files that were in the folder before come back.' + (running() ? '\n\nClose GT7 first.' : ''),
        [['Hold to take out', () => call('/api/cleaner/undo', '').then(c => { takeCleaner(c); closeDialog(); refresh(); wake(); }, e => dialog('Not now', esc(e.message), [['Close', closeDialog]])), 'hold'], ['Cancel', closeDialog]]));
    let shown_ = '';
    // In place: the list below keeps the files that were chosen.
    work._look = () => {
        const step = cleanStep(), is = step.slice(0, 3).join('|');
        work._go = step[3];
        if (is === shown_) return;
        const other = shown_.split('|')[0] !== step[0];
        shown_ = is;
        work._name = step[0];
        work.querySelector('.t').innerHTML = step[0] + `<small>${step[1]}</small>`;
        work.querySelector('.val span').textContent = step[2];
        const back = D.cleaner && D.cleaner.inPlace && !cleans();
        if (back && !out.isConnected) work.after(out); else if (!back && out.isConnected) { if (cur === out) focusOn(work, true); out.remove(); }
        if (other && work.isConnected && cur && cur.isConnected) placeRing(cur, true);
    };
    return work;
}
let cleanerWorker = null;
function cleaner(specs, first) {
    const manifest = Object.assign(embedded('clean-manifest'), {files: specs, program: embedded('clean-blocks')}), byName = {}, rows = {};
    let working = false, ready = false, missing = 0, link = '';
    if (cleanerWorker) cleanerWorker.terminate();
    cleanerWorker = null;

    const input = document.createElement('input');
    input.type = 'file';
    input.multiple = true;
    input.accept = '.bin,.prx,.sprx,.index,.psp';
    input.onchange = () => { add(input.files); input.value = ''; };
    const choose = row('Choose files', 'Or drop them here', '', () => { if (!working) input.click(); });
    const make = row('Make clean files', '', '', convert), say = (r, text) => { r.querySelector('small').textContent = text; };
    make.querySelector('.t').appendChild(document.createElement('small'));
    const report = row('Send a report', 'The cleaner does not know these files yet. The report says how they differ: put it into an issue on GitHub, then they can be added', '', openReport);
    choose.classList.add('drop');
    specs.forEach(f => {
        byName[f.path.split('/').pop()] = f.path;
        rows[f.path] = el('row st', words(esc(f.path), f.required ? 'Needed' : 'Optional') + '<div class="val"></div>');
    });
    const show = (path, text, cls) => { const v = rows[path].querySelector('.val'); v.textContent = text; v.className = 'val ' + (cls || ''); };
    const state = text => { say(make, text); make.classList.toggle('off', !ready || working); };
    state('Add the files first');

    function add(list_) {
        const known = [].slice.call(list_).filter(f => byName[f.name]);
        if (working) return;
        if (!known.length) { note('None of these files is in the list below. They need the names they have in the game.'); return; }
        if (!cleanerWorker) {
            const url = URL.createObjectURL(new Blob([$('clean-worker').textContent], {type: 'text/javascript'}));
            cleanerWorker = new Worker(url);
            URL.revokeObjectURL(url);
            cleanerWorker.onerror = () => { working = ready = false; state('The cleaner stopped. Open this page again.'); };
            cleanerWorker.onmessage = answer;
        }
        known.forEach(f => show(byName[f.name], 'Checking'));
        working = true;
        link = '';
        state('Checking the files');
        cleanerWorker.postMessage({type: 'add', files: known, manifest});
    }
    function answer(e) {
        const d = e.data;
        if (d.type === 'progress') state(d.text);
        else if (d.type === 'row') {
            if (d.row.present) D.files[d.row.path] = d.row; else delete D.files[d.row.path];
            show(d.row.path, d.row.present ? d.row.label : '', ['clean', 'original', 'old'].includes(d.row.kind) ? 'found' : d.row.present ? 'missing' : '');
        }
        else if (d.type === 'scanned') {
            working = false;
            ready = d.ready;
            missing = d.missingRequired || 0;
            const refused = specs.filter(f => D.files[f.path] && D.files[f.path].kind === 'unsupported');
            // Beside the refusal, only while there is one that a report can help with.
            if (refused.length) make.after(report); else report.remove();
            if (cur && cur.isConnected) placeRing(cur, true); else focusOn(make, true);
            state(refused.length ? `Not possible yet: the cleaner does not know ${plural(refused.length, 'file')} of this copy. Nothing was changed. Please send a report` : !ready ? 'Nothing to clean in these files' : missing ? `${plural(missing, 'needed file')} missing, the others can be cleaned` : 'Ready');
        } else if (d.type === 'complete') {
            working = false;
            link = URL.createObjectURL(d.blob);
            state('Done. Copy the files of the ZIP over the ones in the game folder');
            save();
        } else if (d.type === 'error') { working = ready = false; state(d.text); }
    }
    function save() {
        const a = document.createElement('a');
        a.href = link;
        a.download = 'GT7-clean-files-01.710.000.zip';
        a.click();
    }
    function convert() {
        if (working || !ready) return;
        if (link) { save(); return; }
        working = true;
        state('Preparing the clean files');
        cleanerWorker.postMessage({type: 'convert'});
    }
    ['dragenter', 'dragover', 'dragleave', 'drop'].forEach(n => choose.addEventListener(n, e => {
        e.preventDefault();
        choose.classList.toggle('over', n === 'dragenter' || n === 'dragover');
        if (n === 'drop') add(e.dataTransfer.files);
    }));
    return list([first, el('group st', 'With files on this computer'), choose, make, el('group st', 'Files')].concat(specs.map(f => rows[f.path])), 'wide');
}
