// SPDX-License-Identifier: GPL-3.0-only
// The file cleaner's list. The work happens in web/cleaner-worker.js, in a worker of the browser.
let cleanerWorker = null;
function cleaner(specs) {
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
    const report = row('Report', 'A file is not known yet. The report says how it differs, to copy into an issue on GitHub', '', openReport);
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
        if (!known.length) { note('None of these files is one the cleaner knows.'); return; }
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
            const refused = specs.filter(f => D.files[f.path] && D.files[f.path].kind === 'unsupported'), known = refused.filter(f => D.files[f.path].known)[0];
            // Beside the refusal, only while there is one that a report can help with.
            if (refused.some(f => !D.files[f.path].known)) make.after(report); else report.remove();
            if (cur && cur.isConnected) placeRing(cur, true); else focusOn(make, true);
            state(ready ? missing ? `${plural(missing, 'needed file')} missing, the others can be cleaned` : 'Ready' : known ? `This patched copy is not supported: the cleaner cannot make its ${known.path.split('/').pop()} clean` : 'Nothing to clean in these files');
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
        a.download = 'GT7-clean-files-PPSA01317-01.710.000.zip';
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
    return list([choose, make, el('group st', 'Files')].concat(specs.map(f => rows[f.path])), 'wide');
}
