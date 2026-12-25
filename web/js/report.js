// SPDX-License-Identifier: GPL-3.0-only
// The report: a text about the last start and the files the cleaner looked at. The player reads it and copies it, nothing is sent.
const REPO = 'lowbit/gt7-enhanced-edition', REPORT_MOST = 8000, BLOCKS_LISTED = 120;
D.report = ''; // the payload's part
D.files = {};  // path: what the cleaner's worker said about it
let reading = false;
function readReport() {
    if (reading) return;
    reading = true;
    call('/api/report').then(t => { D.report = t.trim(); refresh(); }, e => note(e.message)).then(() => { reading = false; });
}
function openReport() { D.report = ''; openScreen('report'); readReport(); }

// The last start refused this copy of the game.
const otherVersion = () => D.status.launch.stage === 'unsupported game version', refused = () => otherVersion() || D.status.launch.stage === CHANGED;
// Until the clean files are in.
const misfit = () => refused() && !(cleaned() && !running());
const hex = (n, digits) => n.toString(16).padStart(digits, '0');

function programReport(p) {
    if (p.error) return [`  program: ${p.error}`];
    const out = [];
    if (p.parts) out.push('  program: laid out differently, parts ' + p.parts.map(x => `${hex(x[0], 1)}+${hex(x[1], 1)}`).join(' '));
    else {
        out.push(`  program: ${p.blocks} blocks, ${p.differ.length} differ from the clean game`);
        for (let i = 0; i < Math.min(p.differ.length, BLOCKS_LISTED); i += 8) out.push('  ' + p.differ.slice(i, Math.min(i + 8, BLOCKS_LISTED)).map(x => `${hex(x[0], 3)}:${hex(x[1], 8)}`).join(' '));
        // One bit for each block says all of it in the same space.
        if (p.differ.length > BLOCKS_LISTED) {
            const bits = new Uint8Array(Math.ceil(p.blocks / 4));
            p.differ.forEach(x => { bits[x[0] >> 2] |= 8 >> (x[0] & 3); });
            out.push('  map: ' + [].map.call(bits, b => b.toString(16)).join(''));
        }
    }
    return out;
}
const FILE_WORDS = {clean: 'clean', original: 'original copy', old: 'known, can be cleaned', unsupported: 'not known'};
function filesReport() {
    const out = [];
    for (const path in D.files) {
        const f = D.files[path];
        out.push(`${path}: ${FILE_WORDS[f.kind]}, ${f.size} bytes, SHA-256 ${f.sha256}`);
        if (f.program) out.push(...programReport(f.program));
    }
    return out.length ? '\n\nGame files:\n' + out.join('\n') : '';
}
const reportText = () => (D.report + filesReport()).slice(0, REPORT_MOST);

// The page has no secure address, so the browser's newer way to copy is not there.
function copyReport(area) {
    const select = () => { area.focus(); area.setSelectionRange(0, area.value.length); };
    let done = false;
    select();
    try { done = document.execCommand('copy'); } catch (e) { /* said below */ }
    // The rest of a click takes the selection away again.
    if (done) area.blur(); else setTimeout(select, 300);
    note(done ? 'The report is copied. Paste it where you want it.' : 'This browser does not let the page copy. The text is selected: copy it by hand.');
}
function saveReport(text) {
    const a = document.createElement('a'), url = URL.createObjectURL(new Blob([text + '\n'], {type: 'text/plain'}));
    a.href = url;
    a.download = 'gt7-ee-report.txt';
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
}
SCREENS.report = () => {
    const s = el(), text = D.report && reportText(), pane = el('f st report', '<textarea readonly tabindex="-1" spellcheck="false"></textarea>'), area = pane.firstChild;
    s._sig = () => D.report && reportText();
    s.appendChild(head('Report', `To paste into an issue at github.com/${REPO}. No names, no ids, nothing of your saves. Nothing is sent.`));
    area.value = text || 'Reading';
    pane._name = 'Report';
    let to = 0; // where the text is going: a held key does not wait for it
    area.onscroll = () => { clearTimeout(area._still); area._still = setTimeout(() => { to = area.scrollTop; }, 150); };
    pane._adjv = d => {
        to = Math.max(0, Math.min(area.scrollHeight - area.clientHeight, to - d * area.clientHeight * .4));
        area.scrollTo({top: to, behavior: 'smooth'});
    };
    pane._adjvName = 'Read';
    const ready = (r, go) => { if (text) r._go = go; else lock(r, 'The report is still being read.'); return r; };
    const beside = r => { if (r) { r._side = d => { if (d > 0) focusOn(pane); }; r._sideName = 'Read the report'; } return r; };
    s.appendChild(list((ON_PS5 ? [para('Copy it on a phone or PC', 'Open http:// and the address of this PS5 and :7210 there, then Help, Report a problem. The address is in the PS5 settings: Network, View Connection Status, IPv4 Address.')] : [
        ready(row('Copy report', 'The whole text'), () => copyReport(area)),
        ready(row('Save as file', 'gt7-ee-report.txt'), () => saveReport(text)),
        misfit() && !ON_PS5 && row('File cleaner', 'Choose eboot.bin there first: the report then says how it differs', '', () => openScreen('cleaner'))]).map(beside), 'left'));
    s.appendChild(pane);
    // On the PS5 reading is all there is to do here.
    if (ON_PS5) s._first = pane;
    return s;
};
