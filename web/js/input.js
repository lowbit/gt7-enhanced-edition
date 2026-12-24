// SPDX-License-Identifier: GPL-3.0-only
// Keys, controller, mouse and touch, all as the same few actions: u d l r, ok, no (back), tri, sq, prev and next (six rows).
const KEYS = {ArrowUp: 'u', ArrowDown: 'd', ArrowLeft: 'l', ArrowRight: 'r', Enter: 'ok', ' ': 'ok', Escape: 'no', Backspace: 'no', GoBack: 'no', BrowserBack: 'no',
    r: 'tri', i: 'sq', PageUp: 'prev', PageDown: 'next'};
/* The PS5's browser (measured on 13.00) has no Gamepad API. D-pad: arrow keys, held: a new keydown every 50 ms without repeat. Circle: Escape. Triangle, Square: F1, F2. L1, R1: F5, F6.
   Cross: a click of the mouse where its cursor is, down and up at the real times. Left stick: moves that cursor. Right stick: wheel. Without preventDefault L1 goes a step back and Triangle loads the page again, so the page always takes Triangle;
   Options (F3) opens the browser's menu, L3 and R3 (F9, F10) zoom: those stay the browser's. */
if (PS5) Object.assign(KEYS, {F1: 'tri', F2: 'sq', F5: 'prev', F6: 'next'});
const BUTTONS = {0: 'ok', 1: 'no', 2: 'sq', 3: 'tri', 4: 'prev', 5: 'next', 12: 'u', 13: 'd', 14: 'l', 15: 'r'};
const ARROWS = 'udlr';
// A browser may report one press of the controller as a key, a pad button, a click and a step back: the same action from another source this soon is the same press.
const SAME_PRESS = 200;

const last = {};
let repeats = 0, repeatTimer = 0, keyAgain = 0;

function press(a, src) {
    const now = performance.now(), l = last[a];
    if (l && l.src !== src && (l.down || now - l.t < SAME_PRESS)) {
        // The pad knows how long a button is held, a key that is up again does not.
        if (src === 'pad' && !l.down) { l.src = 'pad'; l.down = true; startRepeat(a); if (a === 'ok' && cur && cur._hold) startHold(); }
        return;
    }
    if (l && l.down) release(a, src);
    last[a] = {src, down: true, t: now};
    repeats = 0;
    act(a);
    if (src === 'pad' || src === 'key') startRepeat(a);
}
function release(a, src) {
    const l = last[a];
    if (!l || !l.down || l.src !== src) return;
    l.down = false;
    l.t = performance.now();
    if (ARROWS.indexOf(a) >= 0) { clearTimeout(repeatTimer); repeats = 0; stage.classList.remove('fast'); }
    if (a === 'ok') endHold();
}
function startRepeat(a) {
    if (ARROWS.indexOf(a) < 0) return;
    clearTimeout(repeatTimer);
    keyAgain = 0;
    const again = () => {
        // The browser stopped to repeat the key, but never said that it is up.
        if (last[a].src === 'key' && keyAgain && performance.now() - keyAgain > 600) { release(a, 'key'); return; }
        repeats++;
        stage.classList.add('fast');
        if (!busy) act(a);
        const changing = cur && ((cur._adj && (a === 'l' || a === 'r')) || (cur._adjv && (a === 'u' || a === 'd')));
        repeatTimer = setTimeout(again, changing ? 70 : repeats < 9 ? 125 : 90);
    };
    repeatTimer = setTimeout(again, 380);
}
function releaseAll() { for (const a in last) release(a, last[a].src); }

// Has this button a meaning here? Otherwise it stays the browser's.
const canGoBack = () => !!(dlg || info || stack.length);
function means(a) {
    if (a === 'tri') return true;
    if (a === 'sq') return !!(info || (cur && cur._info));
    if (a === 'prev' || a === 'next') return !!(cur && cur.closest('.inner,.film'));
    return a !== 'no' || !(dlg && dlg._leaves) && (busy || canGoBack());
}
function act(a) {
    if (!scr) return;
    // Triangle is not remembered: it would put back a value nobody has seen yet.
    // Closing the page works only while Circle is pressed, so that does not wait.
    if (busy && !(a === 'no' && dlg && dlg._leaves)) { if (a !== 'tri') queued = a; return; }
    if (a === 'ok') {
        if (!cur || (!dlg && scr._busy)) return;
        ring.classList.remove('press');
        ring.offsetWidth;
        ring.classList.add('press');
        // A press remembered from before this screen, and over since, holds nothing.
        if (cur._hold) { if (last.ok && last.ok.down) startHold(); } else if (cur._go) cur._go();
    } else if (a === 'no') goBack();
    else if (dlg ? dlg._busy : scr._busy) return;
    else if (a === 'sq') toggleInfo();
    else if (a === 'tri') { if (cur && cur._reset) cur._reset(); }
    else if (a === 'prev' || a === 'next') jumpRows(a === 'next' ? 1 : -1);
    else move(a);
}

/* ---------- holding ----------
   Where a press is too short to hold (a browser that sends key down and key up together), a second press confirms. */
let holding = null;
function startHold() {
    if (holding) return;
    const c = cur, fill = c.querySelector('.fill'), since = performance.now();
    if (c._armed) { disarm(c); c._hold(); return; }
    fill.classList.add('y');
    holding = {c, fill, since, timer: setTimeout(() => { holding = null; fill.classList.remove('y'); c._hold(); }, 900)};
}
function endHold() {
    if (!holding) return;
    const {c, fill, since, timer} = holding;
    clearTimeout(timer);
    holding = null;
    fill.classList.remove('y');
    if (performance.now() - since > 250) return;
    const s = c.querySelector('span');
    c._armed = {text: s.textContent, timer: setTimeout(() => disarm(c), 3000)};
    s.textContent = 'Press again to confirm';
    placeRing(cur); // the button is wider now
}
function disarm(c) {
    clearTimeout(c._armed.timer);
    c.querySelector('span').textContent = c._armed.text;
    c._armed = null;
    placeRing(cur);
}

/* ---------- keys and controller ----------
   The keys lead from the first press of one until the mouse has really moved. While they lead, a click means the item with the frame, wherever the cursor is (Cross on the PS5), and the cursor is hidden. */
let keysLead = false;
const cursor = {x: null, y: null}; // where it was when the keys took the lead
function lead(keys) { keysLead = keys; document.body.classList.toggle('keyed', keys); }
lead(PS5);
// Did the mouse move? A browser also reports a move when the page under the cursor changed.
function moved(e) {
    const known = cursor.x !== null, far = known && Math.hypot(e.clientX - cursor.x, e.clientY - cursor.y) > (keysLead ? 6 : 0);
    if (!known || far) { cursor.x = e.clientX; cursor.y = e.clientY; }
    return far;
}
addEventListener('keydown', e => {
    const a = KEYS[e.key];
    if (!a || e.ctrlKey || e.altKey || e.metaKey) return;
    lead(true);
    const l = last[a], now = performance.now();
    // Down again without having been up: the browser's own repeat, whatever it calls it. The page has its own.
    if (e.repeat || (l && l.down && l.src === 'key')) { keyAgain = now; if (l && l.mine) e.preventDefault(); return; }
    const mine = means(a);
    if (mine) e.preventDefault(); else if (a !== 'no') return;
    press(a, 'key');
    last[a].mine = mine;
});
addEventListener('keyup', e => { const a = KEYS[e.key]; if (a) release(a, 'key'); });
// A key let go outside the window would stay pressed.
addEventListener('blur', releaseAll);
document.addEventListener('visibilitychange', releaseAll);

let padDown = {};
function pollPads() {
    const pads = document.hidden || !navigator.getGamepads ? [] : navigator.getGamepads();
    for (let i = 0; i < pads.length; i++) {
        const p = pads[i];
        if (!p) continue;
        const now = {}, x = p.axes[0] || 0, y = p.axes[1] || 0;
        for (const b in BUTTONS) if (p.buttons[b] && p.buttons[b].pressed) now[BUTTONS[b]] = true;
        if (Math.abs(x) > .6 && Math.abs(x) > Math.abs(y)) now[x > 0 ? 'r' : 'l'] = true;
        if (Math.abs(y) > .6 && Math.abs(y) >= Math.abs(x)) now[y > 0 ? 'd' : 'u'] = true;
        for (const a in now) if (!padDown[a]) { lead(true); press(a, 'pad'); }
        for (const a in padDown) if (!now[a]) release(a, 'pad');
        padDown = now;
        break;
    }
    requestAnimationFrame(pollPads);
}

/* ---------- mouse and touch ---------- */
let dragging = null, dragFrom = 0, swallow = false;
const usable = t => { const f = t && t.closest && t.closest('.f'); return f && (dlg || scr).contains(f) ? f : null; };
const recent = a => last[a] && last[a].src !== 'pointer' && (last[a].down || performance.now() - last[a].t < SAME_PRESS);
const dragTo = x => { const r = dragging.getBoundingClientRect(); dragging.drag(Math.max(0, Math.min(1, (x - r.left) / r.width))); };

addEventListener('pointerdown', e => {
    // A click follows, on whatever is under the cursor by then: it is not for the page.
    swallow = keysLead && e.pointerType === 'mouse';
    if (swallow) { press('ok', 'click'); return; }
    if (recent('ok')) return;
    lead(false);
    const f = usable(e.target), bar = e.target.closest && e.target.closest('.bar');
    if (!f || busy) return;
    if (f !== cur) focusOn(f, false, true);
    if (bar && bar.drag) {
        dragging = bar;
        dragFrom = e.clientX;
        if (e.pointerType === 'mouse') dragTo(e.clientX);
    } else if (f._hold) startHold();
});
addEventListener('pointermove', e => {
    if (dragging) { if (dragFrom === null || Math.abs(e.clientX - dragFrom) > 8) { dragFrom = null; dragTo(e.clientX); } return; }
    if (e.pointerType !== 'mouse' || !moved(e)) return;
    lead(false);
    if (busy || phone) return;
    const f = usable(e.target);
    if (f && f !== cur) focusOn(f, false, true);
});
function pointerEnds() { dragging = null; if (last.ok && last.ok.src === 'click') release('ok', 'click'); else endHold(); }
addEventListener('pointerup', pointerEnds);
addEventListener('pointercancel', pointerEnds);
addEventListener('click', e => {
    if (swallow) { swallow = false; e.preventDefault(); return; }
    const t = e.target, hint = t.closest('#keys div');
    if (hint) { act(hint.dataset.a); return; }
    if (t.closest('#back')) { act('no'); return; }
    if (dlg && t === dim) { act('no'); return; }
    const f = usable(t), step = t.closest('.step');
    if (!f || recent('ok')) return;
    if (step) { step._step(); return; }
    if (t.closest('.bar')) return;
    if (t.closest('.i')) { focusOn(f, true, true); act('sq'); return; }
    if (f._hold || !f._go) return;
    if (f !== cur) focusOn(f, true, true);
    press('ok', 'pointer');
    release('ok', 'pointer');
});
addEventListener('contextmenu', e => { if (e.target.closest('.f') && !e.target.closest('textarea')) e.preventDefault(); });
// The list with the frame while the keys lead, otherwise the one under the mouse. The frame stays in sight.
addEventListener('wheel', e => {
    if (phone || !scr || busy) return;
    const root = dlg || scr, c = keysLead ? (cur && cur.closest('.clip,.reel')) || root.querySelector('.clip,.reel') : e.target.closest && e.target.closest('.clip,.reel');
    if (!c || !root.contains(c)) return;
    const n = c.firstChild, film = n.classList.contains('film');
    if (film) scrollFilm(n, Math.max(0, Math.min(Math.max(0, n.offsetWidth - 22 - (W - 192)), (n._sx || 0) + e.deltaY + e.deltaX)));
    else scrollList(n, Math.max(0, Math.min(Math.max(0, n.offsetHeight - c.clientHeight + 16), (n._sy || 0) + e.deltaY)));
    if (!cur || !n.contains(cur)) return;
    const from = film ? n._sx : n._sy, to = from + (film ? W - 192 : c.clientHeight - 16), rows = all(n, '.f'), at = rows.indexOf(cur);
    const inside = r => { const y = film ? r.offsetLeft : topIn(r, n); return y >= from - 1 && y + (film ? r.offsetWidth : r.offsetHeight) <= to + 1; };
    const seen = rows.filter(inside).sort((a, b) => Math.abs(rows.indexOf(a) - at) - Math.abs(rows.indexOf(b) - at))[0];
    if (seen && seen !== cur) focusOn(seen, false, true); else placeRing(cur);
}, {passive: true});

/* ---------- the browser's own back ----------
   One entry lies on top of the page's own while there is something to go back to. Not on the PS5: Circle is a key there, L1 then has nowhere to go, and only a page without a history may close itself. */
let guarded = false;
function guardHistory() {
    if (PS5 || guarded || (!stack.length && !dlg)) return;
    history.pushState({page: 1}, '');
    guarded = true;
}
addEventListener('popstate', () => {
    guarded = false;
    if (canGoBack()) { press('no', 'history'); release('no', 'history'); }
    setTimeout(guardHistory, 400);
});
