// SPDX-License-Identifier: GPL-3.0-only
// The pieces screens are made of.
const credits = n => Math.round(n).toString().replace(/\B(?=(\d{3})+$)/g, ',');
const plural = (n, one, many) => `${credits(n)} ${n === 1 ? one : many || one + 's'}`;

const ICONS = {
    save: '<path d="M4 5h13l3 3v11H4z M8 5v5h7V5 M8 19v-5h8v5"/>',
    balance: '<path d="M12 4v16 M7 20h10 M4 8h16 M4 8l-2 6h5z M20 8l-3 6h5z"/>',
    hud: '<path d="M3 6h18v12H3z M6 15h5 M6 12h3 M15.5 15a3 3 0 1 1 3-3"/>',
    settings: '<path d="M4 7h9 M17 7h3 M4 12h3 M11 12h9 M4 17h11 M19 17h1"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="12" r="2"/><circle cx="17" cy="17" r="2"/>',
    extras: '<circle cx="12" cy="12" r="8.5"/><circle cx="12" cy="12" r="3"/><path d="M12 3.5V9 M12 15v5.5 M3.5 12H9 M15 12h5.5"/>',
    help: '<path d="M12 20.5a8.5 8.5 0 1 0 0-17 8.5 8.5 0 0 0 0 17z M9.6 9.4a2.5 2.5 0 1 1 3.6 2.3c-.8.4-1.2.9-1.2 1.8 M12 16.4v.2"/>',
    start: '<path d="M5 21V4 M5 4h14v9H5 M9.7 4v9 M14.3 4v9 M5 8.5h14"/>',
};
const icon = k => `<svg viewBox="0 0 24 24" stroke-linecap="round" stroke-linejoin="round">${ICONS[k]}</svg>`;

const head = (title, sub, cls) => el('head ' + (cls || ''), `<h1 class="st">${title}</h1>${sub ? `<p class="sub st">${sub}</p>` : ''}`);

function list(rows, cls, inner) {
    const c = el('clip ' + cls), n = el('inner ' + (inner || ''));
    rows.forEach(r => { if (r) n.appendChild(r); });
    c.appendChild(n);
    return c;
}
const TICK = '<i class="tick">&#10003;</i>'; // the line that is chosen
const words = (title, sub) => `<div class="t">${title}${sub ? `<small>${sub}</small>` : ''}</div>`;

function button(text, go, kind) {
    const b = el('f btn st' + (kind === 'hold' || kind === 'main' ? ' main' : ''), `<i class="fill"></i><span>${text}</span>`);
    if (kind === 'hold') b._hold = go; else b._go = go;
    return b;
}
function row(title, sub, value, go) {
    const r = el('f row st', words(title, sub) + (value != null ? `<div class="val"><span>${value}</span></div>` : ''));
    r._go = go;
    r._name = title;
    return r;
}
// A row that cannot be used now and says why.
function blocked(r, why) {
    r.classList.add('off');
    const t = r.querySelector('.t'), s = t.querySelector('small') || t.appendChild(document.createElement('small'));
    s.textContent = why;
    return lock(r, why);
}
// A row or button that cannot be used in the current state: dim, and pressing it says why.
function lock(r, why) {
    r.classList.add('off');
    delete r._adj;
    delete r._hold;
    r._go = () => refuse(why);
    return r;
}
const refuse = why => dialog('Not now', esc(why), [['Close', closeDialog]]);
function explain(r, text) {
    r._info = text;
    const t = r.querySelector('.t'), i = document.createElement('i');
    i.className = 'i';
    i.textContent = 'i';
    t.insertBefore(i, t.querySelector('small'));
    return r;
}
function toggle(title, sub, on, change) {
    const r = el('f row st', words(title, sub) + `<div class="sw${on ? ' y' : ''}"></div>`), s = r.lastChild;
    r._name = title;
    r._set = v => { on = v; s.classList.toggle('y', on); };
    r._go = () => { r._set(!on); change(on); shown(); };
    return r;
}
// options: [[value, text, what the list adds], ...]
function choice(title, sub, options, value, change) {
    const at = v => Math.max(0, options.findIndex(o => o[0] === v));
    const r = row(title, sub, options[at(value)][1]), s = r.querySelector('.val span');
    const set = (v, d) => {
        if (v === value) return;
        value = v;
        s.style.transition = 'none';
        s.style.opacity = 0;
        s.style.transform = `translate3d(${d * 24}px,0,0)`;
        s.textContent = options[at(v)][1];
        s.offsetWidth;
        s.style.transition = 'opacity .18s linear,transform .26s cubic-bezier(.2,.85,.25,1)';
        s.style.opacity = 1;
        s.style.transform = 'none';
        change(v);
        shown();
    };
    r._adj = d => set(options[(at(value) + d + options.length) % options.length][0], d);
    r._go = () => {
        if (options.length < 4) { r._adj(1); return; }
        const rows = options.map(o => {
            const p = el('f row pick', words(o[1] + (o[2] || '')) + `<div class="val">${o[0] === value ? TICK : ''}</div>`);
            p._go = () => closeDialog(() => set(o[0], 1));
            return p;
        });
        const d = dialog(esc(title), '', null, list(rows, ''));
        focusOn(d.querySelectorAll('.f')[at(value)], true);
    };
    r._verb = options.length < 4 ? 'Next' : 'Show all';
    return r;
}
function tween(e, from, to, format) {
    cancelAnimationFrame(e._raf);
    let t0 = 0;
    const frame = t => {
        if (!t0) t0 = t;
        const p = Math.min(1, (t - t0) / 220);
        e.textContent = format(p === 1 ? to : from + (to - from) * (1 - Math.pow(1 - p, 3)));
        if (p < 1) e._raf = requestAnimationFrame(frame);
    };
    e._raf = requestAnimationFrame(frame);
}
/* A value on a bar. o: lo, hi, value, step, show (element for the number), format, base (what triangle goes back to), marks [[value, text]],
   limit(v) (last word on a value), change(v). Returns the bar; bar.nudge(steps), bar.set(v). */
function valueBar(o) {
    const share = v => o.hi > o.lo ? Math.max(0, Math.min(1, (v - o.lo) / (o.hi - o.lo))) : 1;
    const b = el('bar', '<div class="tr"><i class="fl"></i></div>' + (o.marks || []).map(m => {
        const p = share(m[0]);
        return `<u class="${p < .1 ? 'a' : p > .9 ? 'z' : ''}" style="left:${p * 100}%">${m[1] ? `<em>${m[1]}</em>` : ''}</u>`;
    }).join(''));
    const fill = b.querySelector('.fl');
    let v = o.value;
    const draw = () => { fill.style.transform = `scaleX(${share(v)})`; };
    draw();
    b.set = n => {
        n = Math.max(o.lo, Math.min(o.hi, n));
        if (o.limit) n = o.limit(n);
        if (n === v) return;
        tween(o.show, v, n, o.format);
        v = n;
        draw();
        o.change(v);
        shown();
    };
    // A step lands on whole steps, but never jumps over the balanced value.
    b.nudge = d => {
        let n = Math.round((v + d * o.step) / o.step) * o.step;
        if ((v < o.base && n > o.base) || (v > o.base && n < o.base)) n = o.base;
        b.set(Number(n.toFixed(4)));
    };
    b.drag = p => {
        const n = o.lo + p * (o.hi - o.lo), near = (o.hi - o.lo) * .02;
        b.set(Math.abs(n - o.base) < near ? o.base : Number((Math.round(n / o.step) * o.step).toFixed(4)));
    };
    b.reset = () => b.set(o.base);
    return b;
}
function stepButtons(bar) {
    return [-1, 1].map(d => { const s = el('step', d < 0 ? '&minus;' : '+'); s._step = () => bar.nudge(d); return s; });
}
function sliderRow(title, sub, o) {
    const r = el('f row st', words(title, sub)), v = el('val', '<span></span>');
    o.show = v.firstChild;
    o.show.textContent = o.format(o.value);
    const change = o.change;
    o.change = n => { r.classList.toggle('own', n !== o.base); change(n); };
    const b = valueBar(o), s = stepButtons(b);
    r.classList.toggle('own', o.value !== o.base);
    [b, v, s[0], s[1]].forEach(e => r.appendChild(e));
    r._name = title;
    r._adj = d => b.nudge(d * (repeats > 8 ? 5 : 1));
    r._reset = b.reset;
    return r;
}
const pairs = x => x.map(p => `<div class="kv"><span>${p[0]}</span>${p[1]}</div>`).join('');

// New text in the same place, sliding in.
function swapIn(box_, html, jump) {
    if (box_._html === html) return;
    box_._html = html;
    box_.innerHTML = `<div>${html}</div>`;
    if (!jump) { box_.classList.add('go'); box_.offsetWidth; box_.classList.remove('go'); }
}
