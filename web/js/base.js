// SPDX-License-Identifier: GPL-3.0-only
// Stage, focus, screens and dialogs. Nothing here knows the payload.
const $ = id => document.getElementById(id);
const stage = $('stage'), ring = $('ring'), wipe = $('wipe'), dim = $('dim');
const embedded = id => JSON.parse($(id).textContent);

// The PS5's own browser: a window of 1540 x 700, a controller.
const PS5 = /PlayStation/i.test(navigator.userAgent);
// W: the width of the stage. Its height is always 1080, the width follows the window from 16:9 to 2.2:1; the style sheet knows what is over 1920 as --x.
let phone = false, scale = 1, W = 1920;

function el(cls, html) {
    const e = document.createElement('div');
    if (cls) e.className = cls;
    if (html != null) e.innerHTML = html;
    return e;
}
const esc = s => String(s).replace(/[&<>"]/g, c => ({'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;'}[c]));
const all = (root, q) => [].slice.call(root.querySelectorAll(q));

function fit() {
    const w = innerWidth, h = innerHeight, small = !PS5 && (w < 900 || h < 480 || h > w), was = W;
    W = small ? 1920 : Math.round(Math.max(1920, Math.min(2376, w / h * 1080)));
    scale = Math.min(w / W, h / 1080);
    stage.style.transform = small ? '' : `translate(${(w - W * scale) / 2}px,${(h - 1080 * scale) / 2}px) scale(${scale})`;
    if (small === phone && W === was) return;
    phone = small;
    document.documentElement.style.setProperty('--x', W - 1920 + 'px');
    document.documentElement.classList.toggle('phone', phone);
    document.body.classList.toggle('phone', phone);
    if (!scr || scr._busy) return;
    rebuild();
    if (dlg) placeRing(cur, true);
}
addEventListener('resize', fit);

/* ---------- focus ----------
   Everything that can be selected has the class f. A handler sits on the element itself:
   _go select, _hold select by holding, _adj(step) left and right, _adjv(step) up and down, _side(step) left and right to go elsewhere (_sideName says where), _reset triangle, _info text for square,
   _focus(jump) runs on focus, _plain no ring, _box() its place when it is not the layout box. */
let cur = null, scr = null, dlg = null, info = null;
const stack = [];

function box(e) {
    if (e._box) return e._box();
    if (phone) { const r = e.getBoundingClientRect(); return {x: r.left, y: r.top, w: r.width, h: r.height}; }
    let x = 0, y = 0;
    for (let p = e; p && p !== stage; p = p.offsetParent) { x += p.offsetLeft - (p._sx || 0); y += p.offsetTop - (p._sy || 0); }
    const w = e.offsetWidth, h = e.offsetHeight, grow = e.classList.contains('tk') ? .02 : 0; // tickets are 4 % larger in focus
    return {x: x - w * grow, y: y - h * grow, w: w * (1 + 2 * grow), h: h * (1 + 2 * grow)};
}
const targets = () => all(dlg || scr, '.f');

function topIn(e, inner) {
    let y = 0;
    for (let p = e; p !== inner; p = p.offsetParent) y += p.offsetTop;
    return y;
}
function scrollInto(e) {
    const inner = e.closest('.inner'), film = e.closest('.film');
    if (phone) { if (document.body.classList.contains('keyed')) e.scrollIntoView({block: 'center', behavior: 'smooth'}); return; }
    if (inner) {
        const y = topIn(e, inner), seen = inner.parentNode.clientHeight - 16, most = Math.max(0, inner.offsetHeight - seen), margin = Math.min(106, (seen - e.offsetHeight) / 2);
        let s = inner._sy || 0;
        if (y - margin < s) s = y - margin;
        if (y + e.offsetHeight + margin > s + seen) s = y + e.offsetHeight + margin - seen;
        scrollList(inner, Math.min(most, Math.max(0, s)));
    } else if (film) {
        let s = film._sx || 0;
        if (e.offsetLeft < s) s = e.offsetLeft;
        if (e.offsetLeft + e.offsetWidth > s + W - 192) s = e.offsetLeft + e.offsetWidth - W + 192;
        scrollFilm(film, s);
    }
}
function scrollList(inner, y) { inner._sy = y; inner.style.transform = `translate3d(0,${-y}px,0)`; }
function scrollFilm(film, x) { film._sx = x; film.style.transform = `translate3d(${-x}px,0,0)`; }

function placeRing(e, jump) {
    if (!e || e._plain || phone) { ring.classList.remove('y'); return; }
    const r = box(e), x = r.x - 7, y = r.y - 7, w = r.w + 14, h = r.h + 14, i = ring.children;
    if (jump || !ring.classList.contains('y')) { ring.classList.remove('mv'); ring.offsetWidth; }
    i[0].style.transform = `translate3d(${x}px,${y}px,0) scale(${w / 1000},1)`;
    i[1].style.transform = `translate3d(${x}px,${y + h - 3}px,0) scale(${w / 1000},1)`;
    i[2].style.transform = `translate3d(${x}px,${y}px,0) scale(1,${h / 1000})`;
    i[3].style.transform = `translate3d(${x + w - 3}px,${y}px,0) scale(1,${h / 1000})`;
    ring.offsetWidth;
    ring.classList.add('mv', 'y');
}
function focusOn(e, jump, still) {
    if (!e) return;
    if (info) closeInfo();
    if (cur && cur !== e) { cur.classList.remove('on'); endHold(); }
    cur = e;
    e.classList.add('on');
    if (!still) scrollInto(e);
    if (e._focus) e._focus(jump);
    placeRing(e, jump);
    hints();
}
function move(d) {
    if (!cur) return;
    const side = d === 'l' || d === 'r', a = box(cur);
    if (side && cur._adj) { cur._adj(d === 'r' ? 1 : -1); return; }
    if (side && cur._side) { cur._side(d === 'r' ? 1 : -1); return; }
    if (!side && cur._adjv && !phone) { cur._adjv(d === 'u' ? 1 : -1); return; }
    let best = null, least = 1e9;
    targets().forEach(e => {
        if (e === cur) return;
        const b = box(e), dx = b.x + b.w / 2 - a.x - a.w / 2, dy = b.y + b.h / 2 - a.y - a.h / 2;
        let ahead, off;
        // Up and down would not lead out of it again: only sideways into it.
        if (!side && e._adjv && Math.abs(dx) > (a.w + b.w) / 2) return;
        if (side) {
            ahead = d === 'r' ? dx : -dx;
            off = Math.max(0, Math.abs(dy) - (a.h + b.h) / 2);
            off = off > 0 && !e._plain ? off + 400 : Math.abs(dy) * .6;
        } else {
            ahead = d === 'd' ? dy : -dy;
            off = Math.max(0, Math.abs(dx) - (a.w + b.w) / 2) + Math.abs(dx) * .15;
        }
        if (ahead <= 4) return;
        const s = ahead + off * 1.6;
        if (s < least) { least = s; best = e; }
    });
    if (best) focusOn(best);
}
function jumpRows(d) {
    const list = cur && cur.closest('.inner,.film');
    if (!list) return;
    const rows = all(list, '.f'), at = rows.indexOf(cur), step = list.classList.contains('two') ? 12 : list.classList.contains('film') ? 5 : 6;
    focusOn(rows[Math.max(0, Math.min(rows.length - 1, at + d * step))]);
}

/* ---------- screens ----------
   SCREENS[name](argument) builds one. Optional: _first where the focus starts; _sig() what it shows, as text: it is built again when that changes; _busy keeps the user on it. */
const SCREENS = {};
let busy = false, queued = null, busyTimer = 0;

function pause(ms) {
    busy = true;
    clearTimeout(busyTimer);
    busyTimer = setTimeout(() => { busy = false; const q = queued; queued = null;
        // One Circle too many on the way home does not close the page.
        if (q && (q !== 'no' || canGoBack())) act(q); else refresh(); }, ms);
}
function build(name, arg) {
    const s = SCREENS[name](arg);
    s.classList.add('scr', 'layer');
    s._name = name;
    s._arg = arg;
    s._shown = s._sig ? s._sig() : '';
    stage.insertBefore(s, ring);
    return s;
}
function mount(name, arg, index) {
    scr = build(name, arg);
    all(scr, '.st').forEach((e, i) => { e.style.transitionDelay = 60 + Math.min(i, 6) * 28 + 'ms'; });
    const s = scr, list = targets(), start = s._first || list[0], usable_ = l => l.filter(e => !e.classList.contains('off'))[0];
    // Never first on something that is dim, when there is something that works.
    const first = list[index] || (start && start.classList.contains('off') && (usable_(list.slice(list.indexOf(start))) || usable_(list))) || start;
    // What gets the focus comes in first, so the frame does not have to wait for it.
    if (first) first.style.transitionDelay = '60ms';
    cur = null;
    ring.classList.remove('y');
    s.offsetWidth;
    s.classList.add('in');
    $('back').classList.toggle('y', !!stack.length);
    focusOn(first, true);
    if (cur && !cur._plain) { ring.classList.remove('y'); setTimeout(() => frameLands(s), 210); }
    // The delays are for the entrance only: later changes must start at once.
    setTimeout(() => all(s, '.st').forEach(e => { e.style.transitionDelay = ''; }), 420);
    guardHistory();
}
// The frame shows once the item has arrived in its place, however long that takes.
function frameLands(s) {
    if (scr !== s || dlg || ring.classList.contains('y')) return;
    const m = cur ? getComputedStyle(cur).transform : 'none';
    if (m !== 'none' && new DOMMatrix(m).f > 2) requestAnimationFrame(() => frameLands(s));
    else placeRing(cur, true);
}
function wipeTo(r, open) {
    if (phone || !r) return;
    const small = `translate3d(${r.x}px,${r.y}px,0) scale(${r.w / W},${r.h / 1080})`, full = 'translate3d(0,0,0) scale(1,1)';
    wipe.style.transition = 'none';
    wipe.style.transform = open ? small : full;
    wipe.style.opacity = 1;
    wipe.offsetWidth;
    wipe.style.transition = 'transform .36s cubic-bezier(.3,.75,.2,1),opacity .2s linear .24s';
    wipe.style.transform = open ? full : small;
    wipe.style.opacity = 0;
}
function leave(s) {
    if (phone) { s.remove(); return; }
    s.classList.remove('in');
    setTimeout(() => s.remove(), 220);
}
function openScreen(name, arg) {
    if ($('note')._passing) $('note').classList.remove('y');
    const from = scr, r = cur && box(cur);
    stack.push({name: from._name, arg: from._arg, index: targets().indexOf(cur), rect: r, y: pageYOffset});
    if (info) closeInfo();
    wipeTo(r, true);
    leave(from);
    ring.classList.remove('y');
    pause(300);
    if (phone) { mount(name, arg); scrollTo(0, 0); } else setTimeout(() => mount(name, arg), 130);
}
function goBack() {
    if (info) { closeInfo(); return; }
    if (dlg) { if (!dlg._busy) (dlg._back || closeDialog)(); return; }
    if (scr._busy) return;
    if (!stack.length) { if (PS5) leavePage(); return; }
    const to = stack.pop();
    leave(scr);
    ring.classList.remove('y');
    wipeTo(to.rect, false);
    pause(300);
    if (phone) { mount(to.name, to.arg, to.index); scrollTo(0, to.y); } else setTimeout(() => mount(to.name, to.arg, to.index), 130);
}
// The browser of the PS5 closes a page at Circle only, as long as it has no history. When it does not, and still() says that it matters, stuck() tells the player how.
function closePage(still, stuck) {
    Promise.all(savers.map(s => s.now())).then(() => {
        window.close();
        setTimeout(() => { if (!document.hidden && still()) stuck(); }, 1200);
    });
}
// Circle on the home screen.
const leavePage = () => closePage(() => !dlg && !stack.length, () => dialog('This page could not close itself', 'Press the PS button to go to the home screen, or press Options and choose Close Card.', [['Close', closeDialog]]));
// Straight to the home screen, onto the place this path began at.
function goHome(text) { stack.splice(1); goBack(); setTimeout(() => note(text, true), 200); }
// Build the same screen again in place, without movement.
const titleOf = e => { const t = e.querySelector('.t'); return ((t && t.firstChild) || e).textContent; };
function rebuild() {
    const old = scr, held = dlg ? dialogFrom : cur, index = all(old, '.f').indexOf(held), scrolls = all(old, '.inner,.film').map(e => [e._sx, e._sy]);
    const s = build(old._name, old._arg);
    s.classList.add('in', 'still');
    old.remove();
    scr = s;
    if (!phone) all(s, '.inner,.film').forEach((e, i) => {
        const [x, y] = scrolls[i] || [];
        e.style.transition = 'none';
        if (y) scrollList(e, y);
        if (x) scrollFilm(e, x);
        e.offsetWidth;
        e.style.transition = '';
    });
    // The same item, wherever it is now. When it is gone, the one in its place, or where the screen starts when that one is dim and the start is not.
    const list = all(s, '.f'), name = held && titleOf(held), same = list.filter(e => titleOf(e) === name).sort((a, b) => Math.abs(list.indexOf(a) - index) - Math.abs(list.indexOf(b) - index))[0];
    const off = e => e.classList.contains('off'), there = list[Math.max(0, Math.min(index, list.length - 1))], next = same || (there && off(there) && s._first && !off(s._first) ? s._first : there);
    if (dlg) dialogFrom = next; else { cur = null; focusOn(next, true, phone); }
    s.offsetWidth;
    s.classList.remove('still');
}
// Called whenever something new is known.
function refresh() {
    if (!scr || busy || holding || dragging) return;
    if (scr._sig && scr._sig() !== scr._shown) rebuild();
}
// Build it again once the current step is over, for a change that alters the whole screen.
function redraw() { setTimeout(() => { scr._shown = null; refresh(); }); }
// A change made on the screen itself is already on it.
function shown() { if (scr && scr._sig) scr._shown = scr._sig(); }

/* ---------- dialogs ---------- */
let dialogFrom = null;

// buttons: [text, action, 'hold' or 'main']
function dialog(title, text, buttons, extra) {
    if (dlg) dropDialog(); else dialogFrom = cur;
    if (info) closeInfo();
    const d = el(buttons && buttons.length > 3 ? 'dlg many' : 'dlg', `<h1>${title}</h1>${text ? `<p>${text}</p>` : ''}`);
    if (extra) d.appendChild(extra);
    if (buttons) {
        const b = el('btns');
        buttons.forEach(x => b.appendChild(button(x[0], x[1], x[2])));
        d.appendChild(b);
    }
    all(d, '.st').forEach(e => e.classList.remove('st'));
    stage.insertBefore(d, ring);
    dlg = d;
    dim.classList.add('y');
    if (!phone) d.style.top = Math.max(120, (1080 - d.offsetHeight) / 2) + 'px';
    d.offsetWidth;
    d.classList.add('in');
    if (cur) cur.classList.remove('on');
    cur = null;
    ring.classList.remove('y');
    focusOn(d.querySelector('.f'), true);
    if (!cur) hints();
    pause(180);
    guardHistory();
    return d;
}
function dropDialog() {
    const d = dlg;
    dlg = null;
    d.classList.remove('in');
    setTimeout(() => d.remove(), 200);
}
function closeDialog(then) {
    if (!dlg) return;
    endHold();
    dropDialog();
    dim.classList.remove('y');
    cur = null;
    ring.classList.remove('y');
    pause(200);
    if (scr._sig && scr._sig() !== scr._shown) { dlg = null; cur = dialogFrom; rebuild(); } else focusOn(dialogFrom && scr.contains(dialogFrom) ? dialogFrom : targets()[0], true, true);
    if (typeof then === 'function') setTimeout(then, 60);
}

/* ---------- explanation, notice ---------- */
function toggleInfo() {
    if (info) { closeInfo(); return; }
    if (!cur || !cur._info) return;
    if (phone) { dialog(esc(cur._name || 'About this'), esc(cur._info), [['Close', closeDialog]]); return; }
    const r = box(cur);
    info = el('', esc(cur._info));
    info.id = 'info';
    stage.insertBefore(info, ring);
    info.style.left = r.x + 36 + 'px';
    info.style.top = Math.min(r.y + r.h + 18, 960 - info.offsetHeight) + 'px';
    info.offsetWidth;
    info.classList.add('y');
}
function closeInfo() {
    const i = info;
    info = null;
    i.classList.remove('y');
    setTimeout(() => i.remove(), 200);
}
let noteTimer = 0;
// passing: it goes with the screen it was shown on.
function note(text, passing) {
    const n = $('note');
    n._passing = passing;
    n.classList.toggle('low', scr && scr._name === 'home');
    n.textContent = text;
    n.classList.add('y');
    clearTimeout(noteTimer);
    noteTimer = setTimeout(() => n.classList.remove('y'), Math.min(15000, 4000 + text.length * 50));
}

/* ---------- key hints ---------- */
const GLYPH = {ok: '<path d="M2 2l12 12 M14 2L2 14"/>', no: '<circle cx="8" cy="8" r="6.2"/>', tri: '<path d="M8 2l6.5 11.5h-13z"/>', sq: '<path d="M2.5 2.5h11v11h-11z"/>'};
const glyph = k => `<i class="g"><svg viewBox="0 0 16 16">${GLYPH[k]}</svg></i>`;
let hinted = '';
function hints() {
    if (!scr) return;
    const h = [];
    if (cur && (dlg || !scr._busy)) {
        if (cur._hold) h.push(['ok', glyph('ok') + 'Hold to confirm']);
        else if (cur._go) h.push(['ok', glyph('ok') + (cur._verb || 'Select')]);
        if (cur._adj) h.push(['r', '<i class="g w">&larr; &rarr;</i>Change']);
        if (cur._side) h.push(['r', '<i class="g w">&larr; &rarr;</i>' + cur._sideName]);
        if (cur._adjv) h.push(['u', '<i class="g w">&uarr; &darr;</i>' + (cur._adjvName || 'Change')]);
        if (cur._reset) h.push(['tri', glyph('tri') + (cur._resetName || 'Balanced value')]);
        if (cur._info) h.push(['sq', glyph('sq') + 'Why']);
    }
    if (dlg ? !dlg._busy : stack.length && !scr._busy) h.push(['no', glyph('no') + (dlg && dlg._leaves ? 'Go to GT7' : 'Back')]);
    else if (PS5 && !dlg && !stack.length) h.push(['no', glyph('no') + 'Leave']);
    const html = h.map(x => `<div data-a="${x[0]}">${x[1]}</div>`).join('');
    if (html !== hinted) $('keys').innerHTML = hinted = html;
}
