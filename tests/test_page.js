// SPDX-License-Identifier: GPL-3.0-only
/* The web page in a real browser against tools/mock_api.js: every screen, by keys, controller, touch and mouse.

       python3 generate.py --page
       BROWSER=<path of a Chromium browser> NODE_PATH=<folder with playwright-core> node tests/test_page.js [part ...] [--shots <folder>]

   A part with @ps5 behind its name runs in a made-up PS5 browser: its window and user agent, and the controller as that browser reports it (measured on 13.00).
   Without a name all parts run, those of a wide screen both ways. SEED=<n> gives the random keys another order. Starts a browser of its own. The parts run side by side, each with its own page and server. */
'use strict';
const fs = require('fs'), http = require('http'), path = require('path');
const {chromium} = require(process.env.PLAYWRIGHT || 'playwright-core');
const {create} = require('../tools/mock_api.js');

const args = process.argv.slice(2), at = args.indexOf('--shots'), shots = at >= 0 ? args.splice(at, 2)[1] : '';
let failures = 0;
const WIDE = {viewport: {width: 1920, height: 1080}}, PHONE = {viewport: {width: 390, height: 844}, hasTouch: true, isMobile: true, deviceScaleFactor: 2};
const PS5 = {viewport: {width: 1540, height: 700}, userAgent: 'Mozilla/5.0 (PlayStation; PlayStation 5/13.00) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Safari/605.1.15'};
// The controller in that browser: every button but Cross is a key, Cross is the mouse where its cursor rests.
const PAD = {up: ['ArrowUp', 38], down: ['ArrowDown', 40], left: ['ArrowLeft', 37], right: ['ArrowRight', 39], circle: ['Escape', 27], triangle: ['F1', 112], square: ['F2', 113], options: ['F3', 114],
    l1: ['F5', 116], r1: ['F6', 117], l2: ['F7', 118], r2: ['F8', 119], l3: ['F9', 120], r3: ['F10', 121]};
// The keys of the parts below, as buttons.
const AS_BUTTON = {ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right', Enter: 'cross', Escape: 'circle', i: 'square', r: 'triangle', PageUp: 'l1', PageDown: 'r1'};

async function controller(t) {
    const page = t.page, cdp = await page.context().newCDPSession(page), held = {};
    const key = (type, n) => cdp.send('Input.dispatchKeyEvent', {type, key: PAD[n][0], code: 'Unidentified', windowsVirtualKeyCode: PAD[n][1], autoRepeat: false}).catch(() => {});
    const down = async n => {
        if (n === 'cross') { await page.mouse.down(); return; }
        await key('rawKeyDown', n);
        // Held: a new keydown every 50 ms that does not say that it is a repeat.
        if (/^(up|down|left|right)$/.test(n)) held[n] = setInterval(() => key('rawKeyDown', n), 50);
    };
    const up = async n => { clearInterval(held[n]); if (n === 'cross') await page.mouse.up(); else await key('keyUp', n); };
    // What the browser does with a button that the page does not take. t.did: the buttons it kept.
    t.did = [];
    await page.exposeFunction('browserDoes', what => { t.did.push(what); });
    await page.addInitScript(() => {
        const first = history.length; // a page opened by its tile has nothing before it
        delete Navigator.prototype.getGamepads;
        // As the PS5's browser: only at Circle, never at Cross.
        let pressed = -1e9;
        addEventListener('keydown', e => { if (e.key === 'Escape') pressed = performance.now(); }, true);
        window.close = () => window.browserDoes(performance.now() - pressed < 150 ? 'close' : 'close without Circle');
        addEventListener('keydown', e => setTimeout(() => {
            if (e.defaultPrevented) return;
            window.browserDoes(e.key);
            if (e.key === 'F1') location.reload();
            if (e.key === 'F5' && history.length > first) setTimeout(() => history.back(), 50);
        }));
    });
    // The cursor rests where the page opened, not on what the player chooses.
    await page.mouse.move(900, 420);
    // away: the keys go elsewhere, the page hears nothing more of this one.
    return {down, up, away: n => clearInterval(held[n]), tap: async (n, ms) => { await down(n); await page.waitForTimeout(ms || 80); await up(n); }};
}

/* Runs in the page: what is wrong with the screen that is shown. */
function audit() {
    const out = [], root = dlg || scr, items = targets(), label = e => (e.textContent || e.className).trim().slice(0, 40);
    // Reachable with the arrows, from where the focus is.
    if (!phone && cur) {
        const start = cur, seen = new Set([cur]), open = [cur];
        while (open.length) {
            const c = open.pop();
            for (const d of 'udlr') {
                if ((c._adj && 'lr'.includes(d)) || (c._adjv && 'ud'.includes(d))) continue;
                focusOn(c, true);
                move(d);
                if (!seen.has(cur)) { seen.add(cur); open.push(cur); }
            }
        }
        items.filter(e => !seen.has(e)).forEach(e => out.push('not reachable: ' + label(e)));
        // The ring lies around what has the focus, and that is in sight.
        all(root, '.inner,.film,.tk').concat(all(ring, 'i')).forEach(e => { e.style.transition = 'none'; });
        items.forEach(e => {
            focusOn(e, true);
            const r = e.getBoundingClientRect(), i = ring.children, a = i[0].getBoundingClientRect(), b = i[1].getBoundingClientRect(), k = innerHeight / 1080;
            if (!e._plain && Math.abs(a.left - r.left + 7 * k) + Math.abs(a.top - r.top + 7 * k) + Math.abs(b.bottom - r.bottom - 7 * k) + Math.abs(a.right - r.right - 7 * k) > 4) out.push('ring is off: ' + label(e));
            if (r.top < 100 * k || r.bottom > 1000 * k || r.left < 0 || r.right > innerWidth) if (!e._plain) out.push('out of sight: ' + label(e));
        });
        all(root, '.inner,.film,.tk').concat(all(ring, 'i')).forEach(e => { e.style.transition = ''; });
        focusOn(start, true);
    }
    // The buttons of a dialog: one line each, none outside.
    if (dlg && !phone) all(dlg, '.btns .btn').forEach(e => { if (e.lastChild.offsetHeight > 50) out.push('two lines: ' + label(e)); if (e.offsetLeft + e.offsetWidth > dlg.offsetWidth - 60) out.push('outside the dialog: ' + label(e)); });
    // Blocks do not lie over each other.
    const blocks = all(root, '.f,.card,.head,.under,.steps,.intro,.names,.group,.races').filter(e => !e.closest('.f') || e.matches('.f'));
    const place = e => { let r = e.matches('.pav') ? e.firstChild.getBoundingClientRect() : e.getBoundingClientRect(), c = e.closest('.clip,.reel'); r = {l: r.left, t: r.top, r: r.right, b: r.bottom};
        if (c && !phone) { const q = c.getBoundingClientRect(); r.t = Math.max(r.t, q.top); r.b = Math.min(r.b, q.bottom); r.l = Math.max(r.l, q.left); r.r = Math.min(r.r, q.right); } return r; };
    blocks.forEach((a, i) => blocks.slice(i + 1).forEach(b => {
        if (a.contains(b) || b.contains(a) || !a.offsetWidth || !b.offsetWidth) return;
        const p = place(a), q = place(b);
        if (Math.min(p.r, q.r) - Math.max(p.l, q.l) > 1 && Math.min(p.b, q.b) - Math.max(p.t, q.t) > 1) out.push(`overlap: ${label(a)} / ${label(b)}`);
    }));
    // No text is cut off, none leaves its box or the window.
    const walk = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
    for (let n; (n = walk.nextNode());) {
        const e = n.parentElement;
        if (!n.textContent.trim() || e.closest('script,style') || !e.offsetParent && getComputedStyle(e).position !== 'fixed' || getComputedStyle(e).opacity === '0') continue;
        if (/[\u2013\u2014]/.test(n.textContent)) out.push('dash: ' + n.textContent.slice(0, 40));
        const g = document.createRange();
        g.selectNodeContents(n);
        const r = g.getBoundingClientRect(), f = e.closest('.f,.card,.btn,.dlg,.races'), list_ = e.closest('.reel,.dlg .clip');
        if (!r.width) continue;
        if (!list_ && (r.left < -1 || r.right > innerWidth + 1)) out.push('outside the window: ' + n.textContent.slice(0, 40));
        if (f && !f.matches('.pav')) { const q = f.getBoundingClientRect(); if (r.left < q.left - 1 || r.right > q.right + 1 || r.top < q.top - 2 || (r.bottom > q.bottom + 2 && !f.matches('.dlg'))) out.push('leaves its box: ' + n.textContent.slice(0, 40)); }
    }
    const k = phone ? 0 : 1000 * innerHeight / 1080;
    if (k) all(root, '.st').forEach(e => { if (e.closest('.clip,.reel')) return; if (e.getBoundingClientRect().bottom > k) out.push('over the hints: ' + label(e)); });
    if (phone && document.documentElement.scrollWidth > innerWidth) out.push('wider than the window: ' + document.documentElement.scrollWidth);
    return [...new Set(out)];
}

/* Runs in the page: '' when the frame sits on the selected item and the item is in full view. */
function frame() {
    if (scr._busy && !dlg) return '';
    const root = dlg || scr, k = scale || 1;
    if (!cur) return root.querySelector('.f') ? 'nothing is selected' : '';
    if (!cur.isConnected || !root.contains(cur)) return 'the selected item is gone';
    const lit = root.querySelectorAll('.f.on').length;
    if (lit !== 1) return lit + ' items are lit';
    if (phone) return '';
    const moved = [].filter.call(document.querySelectorAll('#stage,#stage *'), e => e.scrollTop || e.scrollLeft)[0];
    if (moved) return 'the browser scrolled ' + (moved.id || moved.className);
    const c = cur.getBoundingClientRect(), clip = cur.closest('.clip,.reel'), v = clip && clip.getBoundingClientRect();
    if (c.top < -2 || c.left < -2 || c.right > innerWidth + 2 || c.bottom > innerHeight + 2 || (v && (c.top < v.top - 2 || c.bottom > v.bottom + 2 || c.left < v.left - 2 || c.right > v.right + 2))) return 'not in full view';
    if (cur._plain) return ring.classList.contains('y') ? 'a frame where there should be none' : '';
    if (!ring.classList.contains('y')) return 'no frame';
    const i = ring.children, a = i[0].getBoundingClientRect(), b = i[1].getBoundingClientRect(), q = i[2].getBoundingClientRect(), r = i[3].getBoundingClientRect();
    const off = Math.max(Math.abs(a.top - c.top + 7 * k), Math.abs(b.bottom - c.bottom - 7 * k), Math.abs(q.left - c.left + 7 * k), Math.abs(r.right - c.right - 7 * k));
    return off > 3 ? `the frame is off by ${Math.round(off)}` : '';
}

// Random keys at random speed, repeatable by the seed.
async function fuzz(b, name, view, seed) {
    const t = await open(b, name, view, '127.0.0.1'), rnd = () => (seed = (seed * 1103515245 + 12345) % 2147483648) / 2147483648;
    const keys = ['ArrowDown', 'ArrowDown', 'ArrowDown', 'ArrowUp', 'ArrowUp', 'ArrowLeft', 'ArrowRight', 'ArrowRight', 'Enter', 'Enter', 'Escape', 'i', 'r', 'PageDown'], places = ['balance', 'saves', 'hud', 'settings', 'extras', 'world', 'tickets', 'flag', 'backups', 'help', 'goback', 'leave'];
    await t.start();
    const began = Date.now(), wrong = {};
    let bursts = 0;
    while (Date.now() - began < 34000) {
        if (bursts % 4 === 0) {
            t.mock({reset: true});
            await t.page.evaluate(n => { if (dlg) { dlg._busy = false; closeDialog(); } D.stopped = false; scr.remove(); stack.length = 0; stack.push({name: 'home', index: 0}); busy = false; queued = null; mount(n); }, places[Math.floor(rnd() * places.length)]);
            await t.wait(300);
        }
        const did = [];
        for (let i = 0, n = 2 + Math.floor(rnd() * 7); i < n; i++) {
            const k = keys[Math.floor(rnd() * keys.length)], hold = rnd() < .12 ? 500 + rnd() * 500 : 15 + rnd() * 50, gap = rnd() < .5 ? rnd() * 60 : rnd() * 320;
            did.push(k + (hold > 400 ? ' held' : ''));
            await t.down(k);
            await t.wait(hold);
            await t.up(k);
            await t.wait(gap);
        }
        await t.wait(300);
        await t.rest();
        bursts++;
        let w = await t.page.evaluate(frame);
        if (w) { await t.wait(400); w = await t.page.evaluate(frame); } // a button may just have changed its text
        if (w && !wrong[w]) { wrong[w] = 1; t.fail(`${w} at ${await t.at()} after ${did.join(', ')}`); }
    }
    console.log(`${name}: ${bursts} bursts of keys`);
    return t;
}

async function open({browser, ps5}, name, view, host) {
    if (ps5) { name += '@ps5'; view = PS5; }
    // The mock listens on a pipe and every request is handed to it here: loopback connections of a busy Windows PC time out now and then.
    const server = create(), pipe = (process.platform === 'win32' ? '\\\\.\\pipe\\' : '/tmp/') + `gt7-page-${process.pid}-${name.replace('@', '-')}`;
    await new Promise(r => server.listen(pipe, r));
    const base = `http://${host}:7210`, context = await browser.newContext(view);
    await context.route(base + '/**', (route, r) => {
        const to = http.request({socketPath: pipe, path: r.url().slice(base.length), method: r.method(), headers: r.headers(), agent: false}, from => {
            const parts = [];
            from.on('data', d => parts.push(d));
            from.on('end', () => route.fulfill({status: from.statusCode, headers: from.headers, body: Buffer.concat(parts)}).catch(() => {}));
        });
        to.on('error', () => route.abort('connectionreset').catch(() => {}));
        to.end(r.postDataBuffer() || undefined);
    });
    const page = await context.newPage(), t = {page, name, shot: 0};
    t.fail = text => { failures++; console.log(`FAIL ${name}: ${text}`); };
    t.is = (what, got, want) => { if (JSON.stringify(got) !== JSON.stringify(want)) t.fail(`${what}: ${JSON.stringify(got)}, expected ${JSON.stringify(want)}`); };
    t.has = (what, got, part) => { if (!String(got).includes(part)) t.fail(`${what}: "${got}", expected "${part}" in it`); };
    page.on('pageerror', e => t.fail('script error: ' + e.stack.split('\n').slice(0, 3).join(' | ')));
    page.on('requestfailed', r => { if (!t.offline) console.log(`${name}: request failed, ${r.failure().errorText} ${r.method()} ${r.url().replace(base, '')}`); });
    // README: the only thing looked up by itself is whether GitHub has a newer version. Nothing else leaves the page.
    page.on('request', r => { if (!r.url().startsWith(base + '/') && !/^(data|blob):/.test(r.url()) && !(r.method() === 'GET' && r.url().startsWith('https://api.github.com/repos/lowbit/gt7-enhanced-edition/releases') && !r.postData())) t.fail('asks elsewhere: ' + r.method() + ' ' + r.url()); });
    await page.route('https://api.github.com/**', r => r.fulfill({json: t.releases || []}));
    t.mock = set => JSON.parse(JSON.stringify(server.mock(JSON.parse(JSON.stringify(set || {})))));
    t.start = async wait => { await page.goto(base + '/'); await page.waitForFunction(() => scr && cur && !busy); await page.waitForTimeout(wait || 300); };
    t.wait = ms => page.waitForTimeout(ms);
    t.settle = async () => { await page.waitForFunction(() => !busy); await t.wait(70); };
    t.pad = ps5 && await controller(t);
    const button = k => AS_BUTTON[k] || t.fail('no button for ' + k);
    t.down = k => ps5 ? t.pad.down(button(k)) : page.keyboard.down(k);
    t.up = k => ps5 ? t.pad.up(button(k)) : page.keyboard.up(k);
    t.keys = async (...l) => { for (const k of l) { if (ps5) await t.pad.tap(button(k)); else await page.keyboard.press(k, {delay: 25}); await t.settle(); } };
    t.hold = async key => { await t.down(key); await t.wait(1050); await t.up(key); await t.wait(60); };
    t.at = () => page.evaluate(() => (dlg ? 'dialog ' + dlg.querySelector('h1').textContent : scr._name) + ': ' + (cur ? (cur.querySelector('.t') || cur).textContent.trim().slice(0, 60) : ''));
    t.to = async text => { // by arrow keys, down first, then up
        for (const key of ['ArrowDown', 'ArrowUp']) for (let i = 0, before = ''; i < 60; i++) { const now = await t.at(); if (now.includes(': ' + text)) return; if (now === before) break; before = now; await t.keys(key); }
        t.fail(`"${text}" not found with the arrows, at ${await t.at()}`);
    };
    t.pick = async text => { // a button of a dialog, to the right
        for (let i = 0; i < 8; i++) { if ((await t.at()).endsWith(': ' + text)) return; await t.keys('ArrowRight'); }
        t.fail(`"${text}" is no button at ${await t.at()}`);
    };
    // Waits for the mock to get there: requests can take their time.
    t.becomes = async (what, got, want) => { for (const t0 = Date.now(); JSON.stringify(got()) !== JSON.stringify(want) && Date.now() - t0 < 25000;) await t.wait(50); t.is(what, got(), want); };
    t.saved = () => page.waitForFunction(() => savers.every(s => s.idle()), null, {timeout: 25000});
    // Until nothing moves any more: screens and dialogs that leave are gone, the frame is there, every transition has ended.
    t.rest = async () => {
        const moving = () => [busy && 'a change of screens', stage.querySelectorAll('.scr').length > 1 && 'two screens', stage.querySelectorAll('.dlg').length > (dlg ? 1 : 0) && 'an old dialog',
            cur && !cur._plain && !phone && !ring.classList.contains('y') && 'no frame yet', ...document.getAnimations().filter(a => a.playState !== 'finished' && a.effect.getComputedTiming().endTime !== Infinity).map(a => 'moving: ' + (a.effect.target.id || a.effect.target.className))].filter(Boolean);
        try { await page.waitForFunction(`!(${moving})().length`, null, {timeout: 9000}); } catch (e) { t.fail(`does not come to rest at ${await t.at()}: ${await page.evaluate(moving)}`); }
    };
    t.check = async what => {
        await t.rest();
        if (shots) await page.screenshot({path: `${shots}/${name.replace('@', '-')}-${++t.shot}-${what}.jpg`, type: 'jpeg', quality: 70});
        (await page.evaluate(audit)).forEach(x => t.fail(`${what}: ${x}`));
    };
    // GT7 was started from the page. On the PS5 the page then names the way to it, Circle; Cross stays here.
    t.started = async () => {
        await page.waitForFunction(ps5 => dlg && dlg.textContent.includes(ps5 ? 'Press Circle to go to GT7' : 'Have a good drive'), !!ps5, {timeout: 15000});
        if (!ps5) return;
        await t.settle();
        await t.pick('Stay on this page');
    };
    t.close = async () => { await context.close(); server.closeAllConnections(); server.close(); };
    return t;
}

// Players, saves and last starts for the parts below.
const ONLINE = {key: 'live', label: '', date: '2026-09-30 21:04', hasCareer: true, salvaged: false, career: {cars: 312, playSeconds: 770400, earned: 78312000, spent: 74880000, drivenKm: 24396}, broken: false, missing: '', tooNew: '', newer: '', error: ''};
const NO_OFFLINE = {found: false, usable: false, date: '', from: '', career: null, error: ''};
const NEW_PLAYER = {uid: '5e6f7a8b', name: 'player_two', offline: NO_OFFLINE, sources: [ONLINE], lastImport: '', backups: []};
const last = (result, more) => Object.assign({result, user: '1a2b3c4d', load: '0x1', online: '0', import: '0', refused: ''}, more);
const REFUSED = last('load_failed', {load: '0xe7050010', refused: 'cars (GARAGE)'});
const THERE = {found: true, usable: true, date: '2026-12-23 12:00', from: 'save', career: {cars: 14, playSeconds: 90000, earned: 900000, spent: 100, drivenKm: 2000}, error: '', unreadSeconds: 0};
const LOST = {found: false, usable: false, date: '', from: '', career: null, error: '', unreadSeconds: 0};
const UNREAD = {found: true, usable: null, date: '2026-12-23 11:19', from: '', career: null, error: 'the console could not open it'}, DAMAGED = Object.assign({}, UNREAD, {usable: false, error: 'it is damaged (cut in a record)'});
const STUCK = 'Restart the PS5 now. Until then start no game, no app and no payload';
const LEFT_OUT = ['Race Display, More wheel offsets and Flag are left out while Car DLC is on', 'Race Display, More wheel offsets and Flag are left out on this firmware: it loads GT7 at another address'];
// The texts of src/overlay.h, with a place of src/overlay.c.
const OVERLAID = "GT7's eboot.bin is in a backports folder (internal drive). With patches the PS5 can switch off on this firmware. Put it into the game itself";
const OVERLAYS = [OVERLAID, 'A backports folder (internal drive) has an eboot.bin that GT7 EE does not know, so nothing goes in. Take it out or put the clean one there',
    'A drive took too long to answer, so a backports folder on it could not be checked. Close GT7 and wait a moment before the next start'];

const PARTS = {
    async start(b) {
        // GT7 started from the page: on the PS5 one press of Circle takes the page away, on a phone or PC it stays.
        const t = await open(b, 'start', WIDE, '127.0.0.1'), page = t.page, closed = () => page.evaluate(() => window.closes);
        const stop = async () => { t.mock({'status.gameRunning': 0, 'career.gameRunning': false}); await page.waitForFunction(() => !running(), null, {timeout: 15000}); };
        await t.start();
        await page.evaluate(() => { const real = window.close; window.closes = 0; window.close = () => { window.closes++; if (PS5) real(); }; });
        // Started from the home screen of the PS5: whoever has this page open wants it.
        t.mock({'status.gameRunning': 1, 'career.gameRunning': true, 'status.launch': {requests: 1, pid: 5, stage: 'saved patches applied', failed: ''}});
        await page.waitForFunction(() => running(), null, {timeout: 15000});
        await t.wait(400);
        t.is('started elsewhere', await closed(), 0);
        await stop();
        // A start that does not work is said here.
        t.mock({'status.engineRunning': false, 'status.engineActive': false, 'status.hook.problem': OVERLAID});
        await page.waitForFunction(() => stateNow()[1] === 'Not ready, the launch hook is not in', null, {timeout: 15000});
        t.is('why not', await page.evaluate(() => INTRO.start()), ['Not ready', OVERLAID + '.']);
        await t.to('Start GT7');
        for (const button of ['Enter', 'Enter']) {
            await t.keys(button);
            await page.waitForFunction(x => dlg && dlg.textContent.includes('GT7 did not start') && dlg.textContent.includes(x), OVERLAID, {timeout: 15000});
            await t.settle();
        }
        await t.check('overlay-start');
        t.is('not started', t.mock().status.gameRunning, 0);
        await t.pick('Close');
        await t.keys('Enter');
        // The file is another one now: the start puts the hook in.
        t.mock({startGame: false, 'status.hook.problem': ''});
        await page.waitForFunction(() => !hookProblem(), null, {timeout: 15000});
        await t.to('Start GT7');
        await t.keys('Enter');
        await page.waitForFunction(() => dlg && dlg.textContent.includes('GT7 did not start'), null, {timeout: 15000});
        t.is('no start', [await closed(), t.mock().status.engineRunning], [0, true]);
        await t.pick('Close');
        await t.keys('Enter');
        // On the PS5 it lies over the game until Circle is pressed, once. This browser keeps it open, so it says how else.
        const over = 'dialog Press Circle to go to GT7: Stay on this page', dialogIsUp = () => page.waitForFunction(ps5 => dlg && dlg.textContent.includes(ps5 ? 'Press Circle to go to GT7' : 'Have a good drive') && running(), !!b.ps5, {timeout: 15000});
        const leave = async what => {
            if (!b.ps5) { await t.keys('Enter'); return; }
            const n = await closed();
            t.did.length = 0;
            t.is(what + ', the way to GT7', [await t.at(), await page.evaluate(() => [all(dlg, '.btn').length, $('keys').textContent.includes('Go to GT7')])], [over, [1, true]]);
            await t.down('Escape');
            await t.wait(60);
            t.is(what + ', closed by one press', await closed(), n + 1);
            await t.up('Escape');
            // Circle goes to the browser as well, as on the home screen.
            t.is(what + ', the browser agrees', t.did.slice().sort(), ['Escape', 'close']);
            await page.waitForFunction(() => dlg && dlg.textContent.includes('This page could not close itself'), null, {timeout: 4000});
            t.is(what + ', and not again', await closed(), n + 1);
            await t.settle();
            await t.pick('Stay on this page');
            await t.keys('Enter');
        };
        // GT7 is there a second or two before the launch hook reports it: it is starting then, at the first start and at every other.
        const state = () => page.evaluate(() => [stateNow()[1], INTRO.start()[0]]), comesIn = async (what, pid) => {
            const n = await closed();
            await dialogIsUp();
            t.is(what + ', on its way', [await state(), await page.evaluate(() => [D.status.launch.requests, D.status.launch.pid])], [['GT7 is starting', 'GT7 is starting'], [pid.requests - 1, 0]]);
            await t.wait(1800);
            t.is(what + ', still', await state(), ['GT7 is starting', 'GT7 is starting']);
            t.mock({hookReports: true, 'status.launch': Object.assign({stage: 'installing split wheel offsets', failed: ''}, pid)});
            await page.waitForFunction(() => D.status.launch.pid, null, {timeout: 15000});
            await t.wait(400);
            t.is(what + ', reported', await state(), ['GT7 is starting', 'GT7 is starting']);
            t.mock({'status.launch.stage': 'saved patches applied'});
            await page.waitForFunction(() => stateNow()[0] === 'good', null, {timeout: 15000});
            await t.wait(400);
            t.is(what + ', in', [await state(), await closed()], [['GT7 is running with your settings', 'GT7 is running'], n]);
        };
        // A change made just before is saved.
        t.mock({startGame: true, startStage: 'installing split wheel offsets'});
        await page.evaluate(() => config({speed: 1}));
        await t.keys('Enter');
        await dialogIsUp();
        t.is('no promise', await page.evaluate(() => /by itself/.test(dlg.textContent)), false);
        await t.check('starting');
        t.is('saved', t.mock().status.config.speed, 1);
        await leave('before the settings are in');
        t.is('home', await t.at(), 'home: Start GT7');
        const before = t.mock().status.launch.requests;
        await stop();
        t.mock({hookReports: false});
        await t.keys('Enter');
        await comesIn('later start', {requests: before + 1, pid: 6});
        await leave('later start');
        // The first start since the payload was loaded.
        await stop();
        t.mock({hookReports: false, 'status.launch': {requests: 0, pid: 0, stage: 'waiting for a launch request', failed: ''}});
        await page.waitForFunction(() => !D.status.launch.requests, null, {timeout: 15000});
        await t.keys('Enter');
        await comesIn('first start', {requests: 1, pid: 7});
        await leave('first start');
        if (b.ps5) {
            // The very moment the dialog comes, and a press from before it.
            await stop();
            const n = await closed();
            await page.evaluate(() => { const real = dialog; window.early = 0; dialog = (...a) => { const d = real(...a); if (a[0].startsWith('Press Circle')) setTimeout(() => { window.early = busy; press('no', 'key'); release('no', 'key'); dialog = real; }); return d; }; act('ok'); });
            await dialogIsUp();
            await t.wait(100);
            t.is('in the first moment', [await page.evaluate(() => window.early), await closed()], [true, n + 1]);
            await page.waitForFunction(() => dlg && dlg.textContent.includes('This page could not close itself'), null, {timeout: 4000});
            await t.check('did-not-close');
            await t.keys('Escape');
            t.is('Circle once more', await closed(), n + 2);
            await t.wait(1500);
            await t.pick('Stay on this page');
            await t.keys('Enter');
            await stop();
            await page.evaluate(() => { act('ok'); busy = true; queued = 'ok'; });
            await dialogIsUp();
            await t.wait(600);
            t.is('a press from before', [await closed(), await t.at()], [n + 2, over]);
            // Who wants to stay can.
            await t.pick('Stay on this page');
            await t.keys('Enter');
            t.is('stays', [await closed(), await t.at()], [n + 2, 'home: Start GT7']);
        }
        // The report does not come: said after ten seconds.
        await stop();
        t.mock({hookReports: false});
        const t0 = Date.now(), n = await closed();
        await t.keys('Enter');
        await page.waitForFunction(() => stateNow()[1] === 'GT7 is running unchanged', null, {timeout: 20000}).catch(() => t.fail('the missing report is not said'));
        if (Date.now() - t0 < 9500) t.fail(`the missing report is said after ${Date.now() - t0} ms`);
        t.mock({hookReports: true, 'status.launch.requests': before + 1});
        // GT7 was closed because its patches went in only in part: that has to be read, and there is no game to go to.
        if (!b.ps5) await t.keys('Enter');
        await stop();
        await t.settle();
        t.is('no GT7 to go to', await t.at(), 'home: Start GT7');
        t.mock({startStage: 'closed: patches only in part'});
        await t.keys('Enter');
        await dialogIsUp();
        if (!b.ps5) await t.keys('Enter');
        t.mock({'status.launch.failed': 'The patches went in only in part, so GT7 was closed. Start it again'});
        await stop();
        await t.settle();
        t.is('closed again', [await t.at(), await state(), await closed()], ['home: Start GT7', ['GT7 was closed, start it again', 'GT7 had to be closed'], n]);
        return t;
    },
    async before(b) {
        // What went wrong at one start is not said at the next one, also while the payload still tells of the old one; the same trouble once more is.
        const t = await open(b, 'before', WIDE, '127.0.0.1'), page = t.page, state = () => page.evaluate(() => [stateNow()[1], INTRO.start()[0]]);
        const good = ['GT7 is running with your settings', 'GT7 is running'], bad = ['GT7 could not load your career', 'Your career was not loaded'];
        const GONE = last('save_gone', {load: '0x809f0008'});
        const start = async () => {
            await page.evaluate(() => { window.said = []; const line = stateLine; if (!window.watched) stateLine = () => { line(); window.said.push(stateNow()[1]); }; window.watched = 1; });
            await t.to('Start GT7');
            await t.keys('Enter');
            await t.started();
            await t.keys('Enter');
        };
        const stop = async () => { t.mock({'status.gameRunning': 0, 'career.gameRunning': false}); await page.waitForFunction(() => !running(), null, {timeout: 15000}); await t.wait(1600); };
        for (const [what, was, more] of [['a lost save, in a restore', GONE, {'career.users.0.offline': LOST, 'career.users.0.expected': true, 'career.users.0.restoring': '1a2b3c4d-PPSA01317-0'}], ['a part that was refused', REFUSED, {}]]) {
            t.mock({reset: true});
            t.mock(Object.assign({looksLate: true, 'start.last': was}, more));
            await t.start();
            await page.waitForFunction(() => stateNow()[1] === 'The last start had a problem', null, {timeout: 15000}).catch(() => t.fail(what + ': the last start is not said'));
            await start();
            await t.wait(3200);
            t.is(what + ', at the next start', [await state(), await page.evaluate(() => window.said.filter(x => /could not load/.test(x)).length)], [good, 0]);
            // The payload has looked.
            t.mock({'start.last': last('loading', {user: '00000000', load: '0'})});
            await page.waitForFunction(() => stateNow()[1] === 'GT7 is loading your career', null, {timeout: 5000}).catch(() => t.fail(what + ': loading is not said'));
            t.mock({'start.last': was});
            await page.waitForFunction(() => stateNow()[1] === 'GT7 could not load your career', null, {timeout: 5000}).catch(() => t.fail(what + ': the same trouble once more is not said'));
            t.is(what + ', once more', await state(), bad);
            await stop();
            t.is(what + ', closed', (await state())[0], 'The last start had a problem');
        }
        // Nobody saw it load: the page was not looked at in between.
        await start();
        await t.wait(3000);
        t.is('not yet known', await state(), good);
        await page.evaluate(() => { lastBefore.until = 0; });
        await page.waitForFunction(() => stateNow()[1] === 'GT7 could not load your career', null, {timeout: 5000}).catch(() => t.fail('the same words after ten seconds are not said'));
        return t;
    },
    async advice(b) {
        // Bringing the online career in is advice only when it is further along. It can always be found in Save Data.
        const t = await open(b, 'advice', WIDE, '127.0.0.1'), page = t.page, on = {cars: 9, playSeconds: 30000, earned: 78000, spent: 100, drivenKm: 300}, more = x => Object.assign({}, on, x);
        const home = () => page.textContent('.intro'), again = async () => { await page.evaluate(async () => { await getCareer(); refresh(); }); await t.settle(); };
        const set = (offline, source) => t.mock({'career.users.0.sources': [Object.assign({}, ONLINE, {career: on}, source)], 'career.users.0.offline': Object.assign({}, THERE, offline)});
        const FURTHER = more({cars: 10, playSeconds: 34000, earned: 82750, drivenKm: 340});
        set({career: FURTHER});
        await t.start();
        for (const [what, offline, source, offered] of [
            ['offline is further along', {career: FURTHER}, {}, false], ['further along with fewer cars', {career: more({cars: 5, playSeconds: 34000, earned: 82750, drivenKm: 340})}, {}, false], ['the same', {career: on}, {}, false],
            ['more play time here, more credits there', {career: more({playSeconds: 40000, earned: 50000})}, {}, false], ['the offline career is not read', {career: null}, {}, false], ['no numbers for it', {career: {cars: 3}}, {}, false], ['no numbers for the online one', {}, {career: {cars: 300}}, false],
            ['the online save is not complete', {career: more({playSeconds: 60, earned: 0, drivenKm: 1})}, {missing: 'GARAGE'}, false],
            ['online is further along', {career: more({cars: 12, playSeconds: 60, earned: 0, drivenKm: 1})}, {}, true], ['further along in one, equal in the others', {career: more({drivenKm: 299})}, {}, true], ['an empty offline career', {career: {cars: 0, playSeconds: 90, earned: 0, spent: 0, drivenKm: 0}}, {}, true],
            ['no offline career, and the check is off', NO_OFFLINE, {}, true]]) {
            t.mock({'status.config.career_check': offline === NO_OFFLINE ? 0 : 1});
            set(offline, source);
            await page.evaluate(async () => { takeStatus(await call('/api/status')); await getStart(); });
            await again();
            t.is(what + ', home', /Online career found/.test(await home()), offered);
            t.is(what + ', what it replaces', /take the place of your offline career/.test(await home()), offered && !!offline.career && offline.career.cars > 0);
            await t.keys('Enter');
            const [first, text, main] = await page.evaluate(() => [scr._first.textContent, scr.querySelector('.head').textContent, all(scr, '.btn.main').map(e => e.textContent)]);
            t.is(what + ', Save Data', [first, /Bring it into the offline game/.test(text), main], offered ? ['Import online career', true, ['Import online career']] : ['Back up now', false, []]);
            t.is(what + ', still there', await page.evaluate(() => targets().filter(e => e.textContent.includes('Import online career')).length), 1);
            if (what === 'offline is further along') {
                await t.check('further-along');
                await t.to('Import online career');
                await t.keys('Enter');
                t.has('it works', await t.at(), 'import: Hold to import');
                await t.keys('Escape');
            }
            await t.keys('Escape');
        }
        // Nor in the first words of all.
        for (const [offline, says] of [[FURTHER, false], [more({cars: 1, playSeconds: 60, earned: 0, drivenKm: 1}), true]]) {
            set({career: offline});
            t.mock({'status.config.important': 0, 'status.config.career_check': 1});
            await t.start();
            await page.waitForFunction(() => dlg && dlg.textContent.includes('Welcome'), null, {timeout: 5000});
            t.is('welcome', await page.evaluate(() => /Look at my online career/.test(dlg.textContent)), says);
        }
        return t;
    },
    async next(b) {
        // No offline career: what GT7 does at its next start, all three ways, and why one cannot be taken.
        const t = await open(b, 'next', WIDE, '127.0.0.1'), start = () => { const s = t.mock().start; return [s.import_next, s.new_career]; }, me = NEW_PLAYER.uid;
        const shows = async (what, text) => { await t.page.waitForFunction(x => (dlg || scr).textContent.includes(x), text, {timeout: 15000}).catch(async () => t.fail(`${what}: "${text}" is not in "${await t.page.evaluate(() => (dlg || scr).textContent)}"`)); };
        t.mock({'career.users': [NEW_PLAYER], 'career.foreground': NEW_PLAYER.uid});
        await t.start();
        t.has('home', await t.page.textContent('.intro'), 'GT7 asks at its next start');
        await t.keys('Enter');
        t.has('saves', await t.at(), 'saves: At the next start');
        t.has('its state', await t.at(), 'GT7 asks if you want your online career');
        await t.check('saves');
        await t.keys('Enter');
        t.has('the one in force', await t.at(), 'next: Ask me');
        await t.check('next');
        await t.to('New career');
        await t.keys('Enter');
        await t.becomes('new career', start, [[], [me]]);
        await t.page.waitForFunction(() => cur && cur.querySelector('.val').textContent.includes('\u2713'));
        // Seen from the sofa: white on a disc of colour.
        t.is('tick', await t.page.evaluate(() => { const c = getComputedStyle(cur.querySelector('.tick')); return [c.color, c.backgroundColor, cur.querySelector('.tick').offsetWidth]; }), ['rgb(255, 255, 255)', 'rgb(229, 22, 45)', 42]);
        await t.check('new');
        await t.to('Import my online career');
        await t.keys('Enter');
        await shows('import', 'GT7 imports it at its next start');
        await t.check('import');
        t.is('import', start(), [[me], []]);
        await t.to('Start GT7');
        await t.keys('ArrowRight', 'Enter', 'Escape');
        t.has('state of the import', await t.at(), 'GT7 imports your online career');
        await t.keys('Escape');
        t.has('home', await t.page.textContent('.intro'), 'Import at the next start');
        await t.keys('Enter', 'Enter');
        t.has('the one in force', await t.at(), 'next: Import my online career');
        // Not complete: it stays chosen and says why it cannot work; the way out is open.
        t.mock({'career.users.0.sources.0.missing': 'GARAGE, QUEST, STGDBK'});
        await t.page.evaluate(async () => { await getCareer(); refresh(); });
        await shows('not complete', 'Missing: cars, menu books and 1 other part.');
        t.is('without the names of the game', /GARAGE|STGDBK/.test(await t.page.textContent('.scr')), false);
        await t.keys('Enter');
        t.has('says why', await t.page.evaluate(() => dlg.textContent), 'not complete');
        await t.keys('Enter', 'Escape');
        t.has('on Save Data', await t.at(), 'does not work now');
        await t.keys('Enter');
        await t.to('Ask me');
        t.mock({refuse: 'Could not save import-choice.json.'});
        await t.keys('Enter');
        await shows('not saved', 'That did not work');
        t.is('unchanged', start(), [[me], []]);
        t.mock({refuse: ''});
        await t.keys('Enter');
        await t.to('Ask me');
        await t.keys('Enter');
        await t.becomes('ask again', start, [[], []]);
        // It broke off: GT7 does not ask, and nothing here says that it does.
        t.mock({'career.users.0.sources': [Object.assign({}, ONLINE, {broken: true})]});
        await t.page.evaluate(async () => { await getCareer(); refresh(); });
        await shows('broke off', 'GT7 does not offer it and starts a new career');
        await shows('broke off', 'may offer a whole first copy. Or add a whole copy in Phone or PC.');
        await t.check('broke-off');
        await t.keys('Escape');
        t.has('on Save Data', await t.at(), 'GT7 starts a new career');
        await t.check('broke-off-saves');
        await t.keys('Escape');
        t.is('at home', await t.page.evaluate(() => INTRO.save()[0]), 'The online save broke off');
        await t.check('broke-off-home');
        t.mock({'start.new_career': [me]});
        await t.page.evaluate(async () => { await getStart(); refresh(); });
        t.is('new career chosen, at home', await t.page.evaluate(() => INTRO.save()), ['New career at the next start', 'The online save broke off: its end is missing.']);
        t.mock({'start.new_career': []});
        // A newer GT7 wrote it: the same, with that reason, and the way that works.
        const NEWER = Object.assign({}, ONLINE, {tooNew: 'GMSTATS', fit: {cars: 299, carsOut: 13, booksOut: 4, levelFrom: 90, stylesFirst: 0, stylesPlain: 0}});
        t.mock({'career.users.0.sources': [NEWER]});
        await t.page.evaluate(async () => { await getCareer(); await getStart(); refresh(); });
        t.is('newer, at home', await t.page.evaluate(() => INTRO.save()), ['The online save is from a newer GT7', 'Start a new career, go to the world map and close GT7. Then most of the online one can be imported here.']);
        await t.check('too-new-home');
        t.mock({'start.new_career': [me]});
        await t.page.evaluate(async () => { await getStart(); refresh(); });
        t.is('newer, new career chosen, at home', await t.page.evaluate(() => INTRO.save()), ['New career at the next start', 'The online save comes from a newer version of GT7.']);
        t.mock({'start.new_career': [], 'start.import_next': [me]});
        await t.page.evaluate(async () => { await getStart(); refresh(); });
        t.is('newer, import chosen, at home', await t.page.evaluate(() => INTRO.save()), ['Import at the next start', 'That does not work now. Choose again in Save Data.']);
        t.mock({'start.import_next': []});
        await t.page.evaluate(async () => { await getStart(); refresh(); });
        await t.keys('Enter', 'Enter');
        await shows('newer', 'The online save comes from a newer version of GT7. GT7 does not offer it and starts a new career.');
        await shows('newer', 'Start a new career, go to the world map, close GT7, then import it here: most of it can be brought over.');
        await t.check('too-new');
        // A version that nobody has seen.
        t.mock({'career.users.0.sources': [Object.assign({}, NEWER, {fit: null})]});
        await t.page.evaluate(async () => { await getCareer(); refresh(); });
        await shows('unknown version', 'comes from a newer version of GT7 that GT7 EE does not know yet, so it is not imported.');
        t.is('unknown version, at home', await t.page.evaluate(() => INTRO.save()[1]), 'GT7 EE does not know this version, so it is not offered. GT7 starts a new career.');
        // It broke off, too: a whole copy of it helps.
        t.mock({'career.users.0.sources': [Object.assign({}, ONLINE, {tooNew: 'GMSTATS', broken: true})]});
        await t.page.evaluate(async () => { await getCareer(); refresh(); });
        await shows('newer and broken', 'This online save broke off: its end is missing.');
        t.mock({'career.users.0.sources': []});
        await t.page.evaluate(async () => { await getCareer(); refresh(); });
        await shows('no online save', 'No online career was found on this PS5.');
        await shows('no online save', 'no online career on this PS5 to ask about');
        await t.check('no-online');
        t.mock({'career.users.0.sources': [ONLINE], 'status.gameRunning': 1, 'career.gameRunning': true});
        await t.page.waitForFunction(() => all(scr, '.row.off').length === 3);
        await t.keys('Enter');
        t.has('GT7 runs', await t.page.evaluate(() => dlg.textContent), 'Close it first');
        await t.keys('Enter');
        await t.check('running');
        // GT7 made an offline save, and was closed: nothing to choose any more.
        t.mock({'status.gameRunning': 0, 'career.gameRunning': false, 'career.users.0.offline': THERE});
        await shows('done', 'There is nothing to choose now');
        await t.check('nothing');
        await t.keys('Enter');
        t.is('import is back', await t.at(), 'saves: Import online career');
        // The check is off, or Offline Mode is.
        t.mock({'career.users': [NEW_PLAYER], 'career.foreground': NEW_PLAYER.uid, 'status.config.career_check': 0});
        await t.page.waitForFunction(() => !D.start.enabled, null, {timeout: 15000});
        await t.page.waitForFunction(() => cur.textContent.includes('Import online career') && cur.classList.contains('off'), null, {timeout: 15000});
        await t.keys('Enter');
        t.has('the old way', await t.page.evaluate(() => dlg.textContent), 'play until the world map opens');
        await t.keys('Enter');
        await t.page.evaluate(() => setPatches([], ['offline_mode']));
        await t.saved();
        await t.keys('Enter');
        t.has('Offline Mode is off', await t.page.evaluate(() => dlg.textContent), 'Turn on Offline Mode in Extras first');
        return t;
    },
    async gone(b) {
        // The PS5 deleted the offline save: said, a backup first, and a way on without it.
        const t = await open(b, 'gone', WIDE, '127.0.0.1'), user = () => t.mock().career.users[0], text = () => t.page.evaluate(() => (dlg || scr).textContent);
        const shows = part => t.page.waitForFunction(x => (dlg || scr).textContent.includes(x), part, {timeout: 15000}).catch(async () => t.fail(`"${part}" is not in "${await text()}"`));
        const reload = () => t.page.evaluate(async () => { await getCareer(); await getStart(); refresh(); });
        const GONE = {'career.users.0.offline': LOST, 'career.users.0.expected': true, 'start.last': {result: 'save_gone', user: '1a2b3c4d', load: '0x809f0008', online: '0', import: '0', refused: ''}};
        const saves = async () => { while (await t.page.evaluate(() => !!dlg || scr._name !== 'home')) await t.keys('Escape'); await t.keys('Enter'); };
        t.mock(GONE);
        await t.start();
        t.has('home', await text(), 'The offline save is gone');
        await t.keys('Enter');
        for (const x of ['The offline save is gone. The PS5 deletes a save that it cannot open. The last good backup can take its place', 'GT7 did not find the offline save. Nothing else was changed']) t.has('Save Data', await text(), x);
        t.has('first', await t.at(), 'saves: Restore the last good backup');
        t.is('not as for a new player', (await text()).includes('At the next start'), false);
        await t.check('saves');
        await t.keys('Enter');
        await t.hold('Enter');
        await shows('One step is left: start GT7');
        t.has('who', await text(), 'Play as player_one, or it does not work');
        await t.check('step');
        await t.keys('Enter');
        await t.started();
        t.mock({'status.gameRunning': 0, 'career.gameRunning': false, 'start.last': {result: 'restore_ready', user: '1a2b3c4d', load: '0x809f0008', online: '0', import: '0', refused: ''}});
        await saves();
        await reload();
        await shows('GT7 made room for the backup.');
        t.has('it waits', await t.at(), 'saves: Finish the restore');
        await t.check('waits');
        // The empty save that GT7 made is there: it cannot be kept, GT7 would refuse it.
        t.mock({'career.users.0.offline': Object.assign({}, THERE, {usable: false, career: null, error: 'it holds no gt7save.bin'})});
        await reload();
        t.has('fill it', await text(), 'Put the backup in now');
        t.is('nothing to keep', (await text()).includes('Keep the save'), false);
        // GT7 made a career with a car instead: the player decides.
        t.mock({'career.users.0.offline': Object.assign({}, THERE, {career: {cars: 1, playSeconds: 900, earned: 20000, spent: 0, drivenKm: 12}})});
        await reload();
        t.has('decide', await t.at(), 'saves: Put the backup in now');
        await t.to('Keep the save that is there');
        await t.check('decide');
        await t.to('Put the backup in now');
        await t.keys('Enter');
        await shows('The backup is your offline career now');
        t.is('restored', [user().offline.found, user().offline.career.cars !== 1, user().restoring, user().backups[0].kind], [true, true, '', 'restore']);
        await t.keys('Enter');
        // Without the check at the start GT7 has to make the save by playing.
        t.mock({reset: true});
        t.mock(Object.assign({'status.config.career_check': 0}, GONE));
        await t.start();
        await saves();
        await t.keys('Enter');
        await t.hold('Enter');
        await shows('wait until it has begun a new career, and close it after a minute');
        await t.pick('Do not restore');
        await t.keys('Enter');
        await t.pick('Do not restore');
        await t.keys('Enter');
        await t.page.waitForFunction(() => !dlg);
        t.is('it does not wait', [user().restoring, user().expected], ['', true]);
        // On without it.
        t.mock({'status.config.career_check': 1});
        await t.page.evaluate(async () => { takeStatus(await call('/api/status')); });
        await reload();
        await t.to('Go on without it');
        await t.keys('Enter');
        t.has('what for', await text(), 'For when you deleted it yourself, or want to begin again. Your backups stay.');
        await t.check('go-on');
        await t.pick('Hold to go on');
        await t.hold('Enter');
        await shows('At the next start');
        t.is('gone for good', user().expected, false);
        await t.page.waitForFunction(() => !dlg && !busy);
        t.has('the frame is not on something dim', await t.at(), 'saves: At the next start');
        // No backup at all.
        t.mock({reset: true});
        t.mock(Object.assign({'career.users.0.backups': []}, GONE));
        await t.start();
        await saves();
        t.has('no backup', await text(), 'There is no backup that could take its place');
        t.has('no backup', await t.at(), 'saves: Go on without it');
        return t;
    },
    async goback(b) {
        // Back to the online save, the way out of GT7 EE after it, and the way back in.
        const t = await open(b, 'goback', WIDE, '127.0.0.1'), user = () => t.mock().career.users[0], text = () => t.page.evaluate(() => (dlg || scr).textContent);
        const shows = part => t.page.waitForFunction(x => (dlg || scr).textContent.includes(x), part, {timeout: 15000}).catch(async () => t.fail(`"${part}" is not in "${await text()}"`));
        const reload = () => t.page.evaluate(async () => { await getCareer(); await getStart(); refresh(); });
        const EMPTIED = Object.assign({}, ONLINE, {hasCareer: false, career: {cars: 0, playSeconds: 0, earned: 0, spent: 0, drivenKm: 0}, date: '2026-12-20 10:00'}), COPY = Object.assign({}, ONLINE, {key: 'kept', date: '2026-12-18 20:15'});
        const LATER = Object.assign({}, ONLINE, {career: Object.assign({}, ONLINE.career, {cars: 330}), date: '2026-12-21 10:00'}), sources = (...l) => ({'career.users.0.sources': l});
        const saves = async () => { while (await t.page.evaluate(() => !!dlg || scr._name !== 'home')) await t.keys('Escape'); await t.keys('Enter'); }, entry = 'Go back to the online save';
        t.mock(Object.assign({'start.new_career': ['1a2b3c4d']}, sources(EMPTIED, COPY)));
        await t.start();
        await t.keys('Enter');
        await t.to(entry);
        await t.check('saves');
        await t.keys('Enter');
        t.has('question', await t.at(), 'goback: Hold to go back');
        for (const x of ['of player_one', 'Comes back: first copy', '312 cars', '14 cars', 'made this copy on 18 Dec 2026, before', 'stay as they are', 'on the servers']) t.has('question', await text(), x);
        t.is('days in a sentence', await t.page.evaluate(() => { const day = n => { const d = new Date(Date.now() - n * 864e5); return `${d.getFullYear()}-${d.getMonth() + 1}-${d.getDate()} 12:00:00`; }; return [onDay(day(0)), onDay(day(1)), onDay('2026-09-03 12:00:00')]; }), ['today', 'yesterday', 'on 3 Sep 2026']);
        await t.check('question');
        await t.keys('Enter');
        await t.wait(300);
        t.is('a short press does nothing', t.mock().career.job, null);
        await t.wait(3000);
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'leave' && !dlg && !busy, null, {timeout: 15000});
        t.is('done', [user().offline.found, user().sources.map(x => [x.key, x.career.cars]), user().backups[0].note, user().backups[0].files.length, t.mock().start.new_career], [false, [['live', 312], ['kept', 312]], 'Before going back to the online save', 2, []]);
        for (const x of ['still loaded', 'take it out of that list first', 'If you change your mind', '"Your saved data was removed due to corruption." Nothing is broken', 'it is in Backups']) t.has('the way out', await text(), x);
        await t.check('leave');
        await t.keys('Escape');
        await t.page.waitForFunction(() => D.career.scanned);
        await t.wait(300);
        t.is('back on Save Data, not at the question', await t.page.evaluate(() => [scr._name, stack.length]), ['saves', 1]);
        t.has('GT7 would ask', await text(), 'GT7 asks if you want your online career');
        t.is('not offered twice', (await text()).includes(entry), false);
        await t.check('after');
        // Another idea: the offline career comes back.
        await t.to('Backups');
        await t.keys('Enter');
        t.has('its name', await t.at(), 'backups: ');
        t.has('its name', await text(), 'Before going back to the online save, 14 cars');
        await t.keys('Enter');
        t.has('nothing to back up first', await text(), 'It becomes your offline career again. GT7 has to be started once for that. The online save stays as it is.');
        await t.check('restore');
        await t.hold('Enter');
        await shows('One step is left: start GT7');
        t.is('it waits', [user().offline.found, user().restoring === user().backups[0].id, user().backups.length], [false, true, 13]);
        t.has('how', await text(), 'Press OK, it closes, and the backup goes in by itself');
        await t.check('waiting');
        await t.pick('Later');
        await t.keys('Enter');
        t.mock({'career.users.0.offline': THERE, 'career.users.0.restoring': '', 'career.users.0.expected': true}); // GT7 made a save, the payload put the backup in
        await reload();
        // The online save is the copy now: only the offline career goes. The answer to the request gets lost.
        await saves();
        await t.to(entry);
        t.mock({lose: 'after'});
        await t.keys('Enter');
        t.has('the online save stays', await text(), 'Stays: the online save');
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'leave' && !dlg && !busy, null, {timeout: 25000});
        t.is('nothing was replaced', [user().offline.found, user().backups[0].files.length], [false, 1]);
        // The way out.
        await t.to('Stop it and remove the icon');
        await t.keys('Enter');
        t.has('what it does', await text(), 'Your backups and settings stay');
        await t.check('stop');
        await t.hold('Enter');
        await shows('GT7 now starts as Polyphony made it');
        t.is('the icon', [t.mock().icon, t.mock().drop], [false, true]);
        // Both hold a career, and not the same: the player says which one. The one on the PS5 comes first, that replaces nothing.
        t.mock({reset: true});
        t.mock(sources(LATER, COPY));
        await t.start();
        await t.keys('Enter');
        await t.to(entry);
        await t.keys('Enter');
        t.mock({'career.users.0.backups': user().backups.slice(0, 3)});
        for (const x of ['hold different careers', 'Stays: the online save', '330 cars']) t.has('choice', await text(), x);
        await t.check('choice');
        await t.to('Take');
        await t.keys('ArrowRight');
        await shows('Comes back: first copy');
        t.has('the other one', await text(), '312 cars');
        t.has('where the later one goes', await text(), 'What is replaced goes into the backup too and can be put back from there');
        await t.check('choice-copy');
        await t.keys('ArrowRight');
        await shows('Stays: the online save');
        await t.to('Hold to go back');
        t.mock({failJob: 'GT7 was started. The offline career is still there. Try again.'});
        await t.hold('Enter');
        await shows('That did not work');
        t.has('why', await text(), 'still there');
        t.mock({failJob: ''});
        await t.keys('Enter');
        await t.to('Hold to go back');
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'leave' && !dlg && !busy, null, {timeout: 15000});
        t.is('the later one stays', [user().offline.found, user().sources[0].career.cars], [false, 330]);
        // The other choice, and back again. The choice starts anew at every visit.
        t.mock({reset: true});
        t.mock(Object.assign({'career.users.0.backups': user().backups.slice(0, 3)}, sources(LATER, COPY)));
        await t.start();
        await t.keys('Enter');
        await t.to(entry);
        await t.keys('Enter');
        await t.to('Take');
        await t.keys('ArrowRight');
        await shows('Comes back: first copy');
        await t.keys('Escape');
        await t.to(entry);
        await t.keys('Enter');
        await shows('Stays: the online save');
        await t.to('Take');
        await t.keys('ArrowRight');
        await shows('Comes back: first copy');
        await t.to('Hold to go back');
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'leave' && !dlg && !busy, null, {timeout: 15000});
        t.is('the copy', user().sources[0].career.cars, 312);
        await t.keys('Escape');
        await t.to('Backups');
        await t.keys('Enter');
        await t.keys('Enter');
        t.has('both are in it', await text(), 'The online save of that time is in it, too');
        await t.check('backup-online');
        // The longest text such a button can get.
        await t.keys('Enter');
        t.is('still in one line', await t.page.evaluate(() => [cur.textContent, all(dlg, '.btns .btn').filter(e => e.lastChild.offsetHeight > 50 || e.offsetLeft + e.offsetWidth > dlg.offsetWidth - 60).map(e => e.textContent)]), ['Press again to confirm', []]);
        await t.wait(3100);
        await t.pick('Delete');
        await t.keys('Enter');
        t.has('what is deleted', await text(), 'It holds the offline career and the online save of that time');
        await t.keys('Escape');
        await t.keys('Enter');
        await t.pick('Put its online save back');
        await t.keys('Enter');
        t.has('what happens', await text(), 'What is there now goes into a backup first');
        t.has('whose', await text(), 'Put this online save of player_one back?');
        t.is('no offline career to move', (await text()).includes('moves to Backups'), false);
        await t.check('online-back');
        await t.pick('Hold to put it back');
        await t.hold('Enter');
        await shows('The online save is back');
        t.is('the later one again', [user().sources[0].career.cars, user().backups[0].note], [330, 'The online save before another one took its place']);
        await t.keys('Enter');
        await t.page.waitForFunction(() => D.career.scanned);
        await shows('The online save before another one, about 37 MB'.split(',')[0]);
        // Only GT7 can make an online save.
        t.mock({reset: true});
        t.mock(sources(COPY));
        await t.start();
        await t.keys('Enter');
        await t.to(entry);
        await t.keys('Enter');
        t.has('GT7 first', await text(), 'only GT7 can make one. Start GT7 once, close it and come back');
        await t.keys('Enter');
        // The PS5's own copy holds the only whole career.
        t.mock(sources(EMPTIED, Object.assign({}, ONLINE, {key: 'bu'})));
        await reload();
        await t.to(entry);
        await t.keys('Enter');
        t.has('the own copy', await text(), 'does hold one: it cannot be put back, but Import online career can use it');
        await t.keys('Enter');
        // No online career anywhere, GT7 runs: it says why.
        for (const [set, why] of [[sources(EMPTIED), 'no whole online career'], [sources(Object.assign({}, COPY, {missing: 'GARAGE'})), 'no whole online career'], [Object.assign({'status.gameRunning': 1, 'career.gameRunning': true}, sources(ONLINE)), 'Close it first']]) {
            t.mock({reset: true});
            t.mock(set);
            await t.start();
            await t.keys('Enter');
            await t.to(entry);
            t.is('dim', await t.page.evaluate(() => cur.classList.contains('off')), true);
            await t.keys('Enter');
            t.has('why not', await text(), why);
            await t.keys('Enter');
        }
        // The online save cannot be read: said before anything is replaced.
        t.mock({reset: true});
        t.mock(sources(Object.assign({}, EMPTIED, {career: null, error: 'the console could not open this save'}), COPY));
        await t.start();
        await t.keys('Enter');
        await t.to(entry);
        await t.keys('Enter');
        t.has('unread', await text(), 'could not be read, so nobody knows what is in it. It goes into the backup');
        await t.check('unread');
        // Without an offline career it is there only when offline play has changed the online save.
        t.mock({reset: true});
        t.mock(Object.assign({'career.users.0.offline': NO_OFFLINE}, sources(ONLINE)));
        await t.start();
        await t.keys('Enter');
        t.is('nothing to go back from', /Go back to|Play without/.test(await text()), false);
        t.mock(sources(EMPTIED, COPY));
        await reload();
        await t.to(entry);
        await t.keys('Enter');
        t.has('only the online save', await text(), 'There is no offline career.');
        await t.check('no-offline');
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'leave' && !dlg && !busy, null, {timeout: 15000});
        await saves();
        await t.to('Backups');
        await t.keys('Enter', 'Enter');
        t.has('that backup', await text(), 'It holds no offline career, only the online save of that time.');
        t.is('nothing to restore', (await text()).includes('Hold to restore'), false);
        await t.check('online-backup');
        await saves();
        await t.to('Play without GT7 EE');
        await t.keys('Enter');
        t.has('the way out again', await t.at(), 'leave: ');
        return t;
    },
    async anyway(b) {
        // GT7 refused a part of the save: one start may go on without it.
        const t = await open(b, 'anyway', WIDE, '127.0.0.1');
        t.mock({'start.last': REFUSED});
        await t.start();
        t.has('state', await t.page.textContent('#state'), 'The last start had a problem');
        t.has('home', await t.page.textContent('.intro'), 'could not read it: cars.');
        await t.page.evaluate(() => focusOn(targets()[6]));
        await t.wait(100);
        t.has('at the start place', await t.page.textContent('.intro'), 'could not read one part of the offline save: cars');
        await t.check('home');
        await t.page.evaluate(() => focusOn(targets()[0]));
        await t.keys('Enter');
        t.is('no names of the game', (await t.page.textContent('.scr')).includes('GARAGE'), false);
        await t.check('saves');
        await t.to('Start anyway once');
        await t.keys('Enter');
        await t.check('question');
        t.has('for whom', await t.at(), 'dialog Start for player_one without this part?');
        for (const x of ['cars', 'begins empty', 'older backup that works is the better way: take one from before the trouble', 'that backup stays']) t.has('question', await t.page.evaluate(() => dlg.textContent), x);
        t.has('the better way first', await t.at(), 'Look at the backups');
        await t.keys('ArrowRight', 'Enter');
        await t.wait(300);
        t.is('a short press does nothing', [t.mock().start.anyway, t.mock().career.job], ['', null]);
        await t.wait(3000);
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Start GT7 now'));
        await t.check('ready');
        t.is('permission', t.mock().start.anyway, '1a2b3c4d');
        await t.keys('ArrowRight', 'Enter');
        t.has('waits', await t.page.textContent('.under'), 'goes on without: cars. This counts once.');
        t.is('not offered again', (await t.page.textContent('.scr')).includes('Start anyway once'), false);
        await t.check('waits');
        await t.page.waitForFunction(() => $('state').textContent.includes('Ready')).catch(() => t.fail('the state is not Ready while one start waits'));
        await t.page.evaluate(() => openScreen('backups'));
        await t.settle();
        t.has('the backup', await t.page.textContent('.scr'), 'Before a start without one part');
        // The newest ones hold the very save GT7 refused, and say so.
        t.is('the same save', await t.page.evaluate(() => targets().map(e => /the same save as now/.test(e.textContent)).slice(0, 3)), [true, true, false]);
        await t.keys('Enter');
        t.has('no way back', await t.page.evaluate(() => dlg.textContent), 'the same save you have now, so GT7 would refuse it again');
        await t.check('same');
        await t.keys('Escape');
        // A backup in its place: nothing waits and nothing is refused any more.
        await t.to('23 Dec 2026');
        await t.page.evaluate(() => focusOn(targets()[2]));
        await t.keys('Enter');
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Restored'));
        t.is('forgotten', [t.mock().start.anyway, t.mock().start.last.result], ['', 'none']);
        await t.keys('Enter', 'Escape');
        t.is('nothing left of it', /cars\.|anyway/.test(await t.page.textContent('.under') + await t.page.textContent('.side')), false);
        // Somebody else's save.
        t.mock({'start.last': Object.assign({}, REFUSED, {user: '5e6f7a8b'}), 'career.users.1.offline': UNREAD});
        await t.page.waitForFunction(() => scr.textContent.includes('player_two: GT7 could not read one part'), null, {timeout: 15000});
        t.is('not for this player', (await t.page.textContent('.scr')).includes('Start anyway once'), false);
        // The start itself.
        t.mock({'start.last': REFUSED, 'start.anyway': ''});
        await t.page.waitForFunction(() => scr.textContent.includes('Start anyway once'), null, {timeout: 15000});
        t.mock({'career.users.0.backups': []});
        await t.page.evaluate(async () => { await getCareer(); refresh(); });
        await t.to('Start anyway once');
        await t.keys('Enter');
        t.has('without a backup to go to', await t.at(), 'Hold to allow it once');
        t.is('none is praised', /better way/.test(await t.page.evaluate(() => dlg.textContent)), false);
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Start GT7 now'));
        await t.keys('Enter');
        await t.started();
        t.is('GT7 runs', t.mock().status.gameRunning, 1);
        await t.keys('Enter');
        // It stops at another part: the next permission covers both, and the page names both.
        t.mock({'status.gameRunning': 0, 'career.gameRunning': false, 'start.last': Object.assign({}, REFUSED, {load: '0xe7050025', refused: 'menu books (QUEST)'})});
        await t.page.waitForFunction(() => scr.textContent.includes('offline save: menu books') && !scr.querySelector('.off'), null, {timeout: 15000});
        await t.to('Start anyway once');
        await t.keys('Enter');
        t.has('the only backup is the same save', await t.at(), 'Hold to allow it once');
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Start GT7 now'));
        t.has('both', await t.page.evaluate(() => dlg.textContent), 'It goes on without: cars and menu books.');
        // The payload is just getting ready again: no restart, a new try.
        t.mock({'status.engineRunning': false, away: true});
        await t.keys('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Try again in a moment'), null, {timeout: 15000});
        t.has('state', await t.page.evaluate(() => stateNow()[1]), 'Getting ready');
        t.mock({away: false});
        await t.keys('Enter');
        await t.started();
        return t;
    },
    async trouble(b) {
        // An offline save that is damaged is one thing, one that cannot be read right now another. Online saves that are refused.
        const t = await open(b, 'trouble', WIDE, '127.0.0.1'), text = () => t.page.textContent('.scr');
        const again = async () => { await t.page.evaluate(async () => { await getCareer(); refresh(); }); await t.settle(); };
        t.mock({'career.users.0.offline': UNREAD, 'career.auto.error': 'The offline save could not be read right now: the console could not open it. This does not mean that it is damaged.'});
        await t.start();
        t.has('home', await t.page.textContent('.intro'), 'could not be read right now');
        let rescans = 0;
        t.page.on('request', r => { if (r.url().endsWith('?rescan=1')) rescans++; });
        await t.keys('Enter');
        t.has('not read', await t.page.textContent('.career.b'), 'does not mean that it is damaged. It is read again by itself.');
        t.is('calm', [/Restore/.test(await text()), await t.page.evaluate(() => all(scr, '.under b').length)], [false, 0]);
        await t.check('not-read');
        t.has('not first on what cannot be used', await t.at(), 'Back up now');
        await t.to('Import online career');
        await t.keys('Enter');
        t.has('import says why', await t.page.evaluate(() => dlg.textContent), 'could not be read right now');
        await t.keys('Enter');
        await t.to('Back up now');
        await t.keys('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('not checked'));
        t.has('a backup of it', await t.page.evaluate(() => dlg.textContent), 'does not mean that it is damaged');
        await t.check('backup-not-read');
        await t.keys('Enter');
        await t.wait(1500);
        t.is('read again, not all the time', rescans, 1);
        t.mock({'career.users.0.offline.error': 'the console could not close its copy. Restart the console'});
        await again();
        t.has('a restart helps', await t.page.textContent('.career.b'), 'Restart the PS5.');
        // GT7 could not open it either, or it stays that way for minutes: the backup is offered, and nothing says any more that it comes by itself.
        const card = () => t.page.textContent('.career.b'), closed = last('load_failed', {load: '0x809f000f'}), long = Object.assign({}, UNREAD, {unreadSeconds: 200});
        t.mock({'start.last': closed});
        await t.page.evaluate(async () => { await getStart(); refresh(); });
        t.has('after a refused start a restart still comes first', await card(), 'Restart the PS5.');
        // Busy, and a copy of GT7 that cannot use saves at all: no backup helps there.
        for (const load of ['0x809f0003', '0x809f0001']) {
            t.mock({'career.users.0.offline': UNREAD, 'start.last': last('load_failed', {load})});
            await again();
            await t.page.evaluate(async () => { await getStart(); refresh(); });
            t.has(load + ' is no trouble of the save', await card(), 'It is read again by itself.');
        }
        for (const [what, offline, start, text_] of [['GT7 could not either', UNREAD, closed, 'Neither GT7 nor this page could open this save.'], ['for minutes', long, last('loaded'), 'could not be read for several minutes']]) {
            t.mock({'career.users.0.offline': offline, 'start.last': start, 'career.users.0.backups': t.mock({reset: true}).career.users[0].backups});
            await t.page.evaluate(() => getStart());
            await again();
            t.has(what, await card(), text_);
            t.has(what, await card(), 'he last good backup can take its place.');
            t.is(what + ', not by itself', /by itself/.test(await card()), false);
            t.has(what, await t.page.evaluate(() => targets()[1].textContent), 'Restore the last good backup');
            t.has(what + ', home', await t.page.evaluate(() => INTRO.save().join(' ')), 'cannot be opened A backup can take its place.');
            t.has(what + ', import', await t.page.evaluate(() => noOffline(saveUser())), 'he last good backup can take its place.');
        }
        await t.check('stuck');
        // Only backups of GT7Patcher: nobody knows what they hold, but one may work.
        const all_ = t.mock().career.users[0].backups;
        t.mock({'career.users.0.backups': all_.filter(x => !x.kind)});
        await again();
        t.has('of GT7Patcher', await card(), 'backup of GT7Patcher may be able to take its place.');
        t.is('and what else helps', (await t.page.evaluate(() => targets().map(e => e.textContent).slice(1, 3))), ['Restore a backup', 'What you can do']);
        t.has('home says so', await t.page.evaluate(() => INTRO.save()[1]), 'may be able to take its place. See what you can do.');
        await t.check('of-gt7patcher');
        await t.to('What you can do');
        await t.keys('Enter');
        t.has('it opens', await t.page.evaluate(() => dlg.textContent), 'gt7offline');
        await t.keys('Enter');
        await t.to('Restore a backup');
        await t.keys('Enter');
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Restored'));
        await t.keys('Enter');
        t.is('restored', t.mock().career.users[0].offline.usable, true);
        // Damaged: the newest backup with a career in it is offered first.
        t.mock({'career.users.0.offline': DAMAGED, 'career.users.0.backups': all_, 'career.auto.error': 'The offline save cannot be read: it is damaged (cut in a record). Restore a backup before you play on.'});
        await again();
        t.has('damaged', await t.page.textContent('.career.b'), 'This save is damaged. The last good backup can take its place.');
        t.is('not the other text', /right now/.test(await text()), false);
        t.has('a copy was made', await t.page.textContent('.under'), 'A copy of the damaged save is in Backups.');
        t.is('said once, without details', /was not made|cut in/.test(await text()), false);
        await t.to('Restore the last good backup');
        await t.check('damaged');
        await t.keys('ArrowDown', 'Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('This save is damaged'));
        await t.check('backup-damaged');
        await t.keys('ArrowRight', 'Enter');
        await t.keys('Escape');
        t.has('home', await t.page.textContent('.intro'), 'The offline save is damaged');
        await t.keys('Enter');
        t.is('first', await t.at(), 'saves: Restore the last good backup');
        const good = t.mock().career.users[0].backups.filter(x => x.career && x.kind !== 'damaged')[0];
        await t.keys('Enter');
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Restored'));
        t.is('the newest good one', t.mock().career.users[0].offline.career, good.career);
        await t.keys('Enter');
        // Until the new save is read, nobody calls it damaged.
        t.is('not the old text', /damaged/.test(await text()), false);
        await t.page.waitForFunction(() => scr._first.textContent.includes('Import online career'));
        t.mock({'career.users.0.offline': DAMAGED, 'career.users.0.backups': []});
        await again();
        t.has('no backup', await text(), 'There is no backup that could take its place.');
        await t.check('no-backup');
        await t.to('What you can do');
        await t.keys('Enter');
        for (const x of ['gt7offline', 'only that one', 'online career is a save of its own', 'Do not delete the data of GT7 in the PS5 settings. Your online career may go with it.']) t.has('what helps', await t.page.evaluate(() => dlg.textContent), x);
        await t.check('no-way-back');
        await t.keys('Enter');
        t.mock({'career.users.0.offline': long, 'career.users.0.sources': []});
        await again();
        await t.keys('Enter');
        t.has('a restart first', await t.page.evaluate(() => dlg.textContent), 'Restart the PS5 and start GT7 once more.');
        t.is('no online career to speak of', /can be imported/.test(await t.page.evaluate(() => dlg.textContent)), false);
        await t.check('no-way-back-stuck');
        await t.keys('Enter');
        // Online saves: refused ones come last, and each says why.
        const whole = {found: true, usable: true, date: '2026-12-23 11:19', from: 'save', career: ONLINE.career, error: ''}, first = Object.assign({}, ONLINE, {key: 'kept', career: Object.assign({}, ONLINE.career, {cars: 300})});
        t.mock({'career.users.0.offline': whole, 'career.users.0.sources': [Object.assign({}, ONLINE, {missing: 'PROGRESS'}), first, Object.assign({}, ONLINE, {key: 'bu', newer: 'GAMECTX'})], kept: ', QUEST, STGDBK'});
        await again();
        t.has('the one that works', await t.page.textContent('.career.a'), '300 cars');
        await t.to('Import online career');
        await t.keys('Enter', 'ArrowDown');
        t.has('from the copy', await t.page.evaluate(() => cur.textContent), 'First copy');
        await t.keys('ArrowRight');
        await t.page.waitForFunction(() => scr.textContent.includes('not complete. Missing: progress.'));
        await t.check('not-complete');
        await t.keys('ArrowUp', 'Enter');
        t.has('refused', await t.page.evaluate(() => dlg.textContent), 'Missing: progress.');
        await t.keys('Enter', 'ArrowDown', 'ArrowRight');
        await t.page.waitForFunction(() => scr.textContent.includes('comes from a newer GT7'));
        await t.check('newer');
        await t.keys('ArrowRight');
        await t.page.waitForFunction(() => !scr.querySelector('.btn.off'));
        await t.keys('ArrowUp');
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'home' && $('note').classList.contains('y'), null, {timeout: 15000});
        t.has('what stayed', await t.page.textContent('#note'), 'they stay from the offline career: menu books and 1 other part.');
        t.is('nothing else to say', (await t.page.textContent('#note')).includes('Left out'), false);
        await t.check('import-done');
        t.mock({'career.users.0.sources': [Object.assign({}, ONLINE, {newer: 'GAMECTX'})]});
        await again();
        await t.keys('Enter');
        await t.to('Import online career');
        await t.keys('Enter');
        t.has('none that works', await t.page.evaluate(() => dlg.textContent), 'comes from a newer GT7');
        await t.keys('Enter');
        t.mock({'career.users.0.sources': [Object.assign({}, ONLINE, {tooNew: 'GAMECTX', newer: 'GAMECTX'})]});
        await again();
        await t.keys('Enter');
        t.has('for no GT7 1.71', await t.page.evaluate(() => dlg.textContent), 'GT7 EE does not know yet');
        // One that can be converted: what comes over and what does not, before and after.
        const fit = {cars: 299, carsOut: 13, booksOut: 4, levelFrom: 90, stylesFirst: 0, stylesPlain: 0};
        t.mock({'career.users.0.sources': [Object.assign({}, ONLINE, {tooNew: 'GAMECTX, PROGRESS', fit})]});
        await t.keys('Enter');
        await again();
        await t.to('Import online career');
        await t.keys('Enter');
        const said = await t.page.textContent('.under');
        t.has('before', said, 'This career is from a newer GT7. 299 of 312 cars are brought over. Left out: 13 cars that GT7 1.71 does not have, 4 menu books of the newer GT7, notes that only the newer GT7 knows. Collector level 90 becomes 70. A part that only the newer GT7 has may be missing or wrong. Your online save is not changed.');
        t.has('the cars that come', said, '300 cars become 299 cars');
        await t.check('convert');
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'home' && $('note').classList.contains('y'), null, {timeout: 15000});
        t.has('after', await t.page.textContent('#note'), '299 cars came over. Left out: 13 cars that GT7 1.71 does not have');
        t.has('the way back', await t.page.textContent('#note'), 'Undo the import is in Save Data.');
        await t.check('convert-done');
        // Cars without a style of their own, in a save of 1.71.
        t.mock({'career.users.0.sources': [Object.assign({}, ONLINE, {fit: {cars: 312, carsOut: 0, booksOut: 0, levelFrom: 0, stylesFirst: 2, stylesPlain: 1}})]});
        await again();
        await t.keys('Enter');
        await t.to('Import online career');
        await t.keys('Enter');
        t.has('styles, before', await t.page.textContent('.under'), '3 cars had the paint and wheels of another car in the online save. They get the old look back, or a plain one.');
        t.is('nothing of a newer GT7', /newer GT7|Left out/.test(await t.page.textContent('.under')), false);
        await t.check('styles');
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'home' && $('note').classList.contains('y'), null, {timeout: 15000});
        t.has('styles, after', await t.page.textContent('#note'), '2 cars got the old look back from the first copy of the online save, 1 car got a plain one: choose paint and wheels again.');
        return t;
    },
    async lost(b) {
        // The connection breaks while a save job starts or runs: the page asks what became of it before it says anything.
        const t = await open(b, 'lost', WIDE, '127.0.0.1'), says = x => t.page.waitForFunction(x => dlg && dlg.textContent.includes(x), x, {timeout: 25000}).catch(async () => t.fail(`"${x}" is not in "${await t.page.evaluate(() => (dlg || scr).textContent)}"`));
        const imports = () => t.mock().career.users[0].backups.filter(x => x.note === 'Before the online career was moved in').length;
        t.offline = true;
        await t.start();
        await t.keys('Enter', 'Enter');
        t.mock({lose: 'after'});
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'home' || dlg, null, {timeout: 15000});
        t.is('the import went on', [await t.page.evaluate(() => !!dlg), imports()], [false, 1]);
        await t.page.waitForFunction(() => $('note').textContent.includes('Done. Your online career is in the offline game now.'));
        // The same for the undo. Then one that never arrived: nothing happened, and it says so.
        await t.keys('Enter');
        await t.to('Undo the import');
        t.mock({lose: 'after'});
        await t.keys('Enter');
        await t.hold('Enter');
        await says('The import is undone');
        await t.keys('Enter');
        await t.page.waitForFunction(() => D.career.scanned);
        await t.to('Import online career');
        t.mock({lose: 'before'});
        await t.keys('Enter');
        await t.hold('Enter');
        await says('before the PS5 got this, so nothing was changed');
        t.is('no second import', imports(), 1);
        await t.check('not-begun');
        await t.keys('Enter');
        // The payload was started again: its jobs are gone, and nobody knows how far this one came.
        t.mock({lose: 'after', 'status.token': 'e'.repeat(32), slow: 15});
        await t.page.evaluate(() => { D.status.token = 'e'.repeat(32); });
        await t.to('Back up now');
        await t.keys('Enter');
        await t.page.waitForFunction(() => D.career.job && D.career.job.kind === 'backup', null, {timeout: 15000});
        t.mock({'career.job': null, 'status.token': 'f'.repeat(32)});
        await says('was started again while the saves were being worked on');
        await t.keys('Enter');
        // No answer for long: the player can leave, and hears of the end.
        t.mock({slow: 20});
        await t.to('Back up now');
        await t.keys('Enter');
        await t.page.waitForFunction(() => D.career.job && D.career.job.kind === 'backup', null, {timeout: 15000});
        await t.keys('Escape');
        t.has('stays while there are answers', await t.at(), 'dialog Backing up');
        t.mock({drop: true});
        await says('The PS5 does not answer');
        await t.check('no-answer');
        await t.keys('Escape');
        t.has('free again', await t.at(), 'saves: ');
        t.mock({drop: false});
        await t.page.waitForFunction(() => $('note').textContent.includes('Backing up: done.'), null, {timeout: 25000});
        // The same on the import screen.
        t.mock({slow: 10});
        await t.page.waitForFunction(() => D.career.scanned && !jobRuns(), null, {timeout: 25000});
        await t.to('Import online career');
        await t.keys('Enter');
        await t.hold('Enter');
        await t.page.waitForFunction(() => D.career.job && D.career.job.kind === 'move' && D.career.job.step > 1, null, {timeout: 25000});
        t.mock({drop: true});
        await t.page.waitForFunction(() => $('note').textContent.includes('The PS5 does not answer'), null, {timeout: 25000});
        await t.check('import-no-answer');
        await t.keys('Escape');
        t.has('free again', await t.at(), 'saves: ');
        t.mock({drop: false});
        await t.page.waitForFunction(() => $('note').textContent.includes('Done. Your online career'), null, {timeout: 25000});
        // An answer that is cut after its head is lost, too.
        await t.page.waitForFunction(() => D.career.scanned && !jobRuns(), null, {timeout: 25000});
        t.mock({slow: 1});
        t.is('a cut answer', await t.page.evaluate(() => {
            const real = window.fetch;
            window.fetch = async (path, o) => { const r = await real(path, o); if (o.method !== 'POST') return r; window.fetch = real; return {ok: true, status: 200, text: () => Promise.reject(TypeError('Failed to fetch'))}; };
            return runJob('/api/career/backup', {uid: '1a2b3c4d'}, () => {}).then(j => j.state, e => e.message);
        }), 'done');
        // The payload's own refusal is not a lost answer.
        t.mock({slow: 1});
        await t.page.evaluate(() => { D.career.job = null; });
        t.mock({'status.gameRunning': 1});
        t.is('refused', await t.page.evaluate(() => runJob('/api/career/backup', {uid: '1a2b3c4d'}, () => {}).then(() => '', e => e.message)), 'GT7 is running. Close it first.');
        return t;
    },
    async twopages(b) {
        // The page is open twice: what was changed on one is not undone by the other.
        const t = await open(b, 'twopages', WIDE, '127.0.0.1'), other = set => { const s = t.mock().own; Object.assign(s, set); t.mock({own: s, revision: t.mock().revision + 1}); }, now = () => t.mock().own;
        await t.start();
        other({events: {1001273: 40000}});
        await t.page.evaluate(() => { modsAt = 1e12; own.rates.CustomRace = 2; modsSaver.later(); });
        await t.saved();
        t.is('both stay', [now().rates, now().events], [{CustomRace: 2}, {1001273: 40000}]);
        t.is('and show', await t.page.evaluate(() => [own.events, $('saved').textContent]), [{1001273: 40000}, '\u2713 Saved']);
        // The same value: the one changed last. A value taken away here goes, a new one there stays.
        other({events: {1001273: 50000}, rates: {CustomRace: 1.2, ArcadeSingle: 1.1}});
        await t.page.evaluate(() => { own.rates.CustomRace = 2.5; delete own.events[1001273]; own.events[1001264] = 30000; modsSaver.later(); });
        await t.saved();
        t.is('value by value', [now().rates, now().events], [{CustomRace: 2.5, ArcadeSingle: 1.1}, {1001264: 30000}]);
        // Changed again while the first change is on its way.
        const posts = t.mock().modsPosts;
        await t.page.evaluate(async () => { own.rates.CustomRace = 2.6; modsSaver.later(); const p = modsSaver.now(); own.rates.CustomRace = 2.7; modsSaver.later(); await p; });
        await t.saved();
        t.is('the last one', [now().rates.CustomRace, t.mock().modsPosts], [2.7, posts + 2]);
        // The main switch on one page, a value on the other.
        t.mock({flags: {rates: false, events: false, roulette: false}, revision: t.mock().revision + 1});
        await t.page.evaluate(() => { own.rates.CustomRace = 1.9; modsSaver.later(); });
        await t.saved();
        t.is('the switch stays', [t.mock().flags.events, now().rates.CustomRace], [false, 1.9]);
        // Without a change here the page follows by itself, also with GT7 closed; at once when it comes back into view.
        await t.page.evaluate(() => { modsAt = performance.now(); });
        other({rates: {CustomRace: 3}});
        await t.page.waitForFunction(() => own.rates.CustomRace === 3, null, {timeout: 14000}).catch(() => t.fail('the page does not follow a change made on another one'));
        await t.page.evaluate(() => { modsAt = careerAt = performance.now() + 1e6; });
        other({rates: {CustomRace: 1}});
        await t.page.evaluate(() => document.dispatchEvent(new Event('visibilitychange')));
        await t.page.waitForFunction(() => own.rates.CustomRace === 1, null, {timeout: 5000}).catch(() => t.fail('the page does not look again when it comes back into view'));
        // Two imports, and the question to undo the second is open on both pages: pressed twice it still takes back only that one.
        const ends = () => t.page.waitForFunction(() => D.career.scanned && !jobRuns(), null, {timeout: 15000}), user = () => t.mock().career.users[0];
        await t.page.evaluate(async () => { for (let i = 0; i < 2; i++) await runJob('/api/career/move', {uid: '1a2b3c4d', source: 'live'}, () => {}); });
        const [second, first_] = t.mock().marks.slice().reverse();
        t.is('two imports', [user().lastImport, !!first_], [second, true]);
        await t.page.evaluate(() => openScreen('saves'));
        await ends();
        await t.settle();
        await t.to('Undo the import');
        await t.keys('Enter');
        await t.page.evaluate(async id => { await call('/api/career/restore', form({id})); while ((await call('/api/career/job')).state !== 'done') await new Promise(r => setTimeout(r, 50)); await getCareer(); }, second);
        t.is('undone on the other page', user().lastImport, first_);
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('undone'), null, {timeout: 15000});
        t.is('the first import stays', user().lastImport, first_);
        await t.keys('Enter');
        await ends();
        // One player only: no names in the titles.
        t.mock({'career.users': t.mock().career.users.slice(0, 1)});
        await t.page.evaluate(async () => { await getCareer(); openScreen('import'); });
        await t.wait(500);
        t.is('no name needed', await t.page.textContent('.scr h1'), 'Import online career');
        return t;
    },
    async starts(b) {
        // Every value of the last start and of the launch has a sentence, and one nobody knows breaks nothing.
        const t = await open(b, 'starts', WIDE, '127.0.0.1');
        await t.start();
        const see = async (set, text) => { t.mock(set); await t.page.waitForFunction(x => $('state').textContent.includes(x), text, {timeout: 15000}).catch(async () => t.fail(`"${text}" does not show, it says "${await t.page.textContent('#state')}"`)); };
        const results = [['loading', 'before the career was loaded'], ['asking', 'so it comes again'], ['loaded', 'loaded the offline career'], ['imported', 'imported the online career'], ['new_career', 'began a new career'], ['not_asked', 'could not show its question'],
            ['online_unreadable', 'no complete online save'], ['online_broken', 'its end is missing. GT7 did not import it and began a new career'], ['online_newer', 'comes from a newer version of GT7, so GT7 began a new career. Most of a career of 1.72 or 1.73 can be brought over: go to the world map, close GT7, then import it here.'], ['load_failed', 'could not read the offline save'], ['import_failed', 'could not import'], ['something_new', 'not known']];
        await t.page.evaluate(() => openScreen('saves'));
        await t.settle();
        for (const [result, text] of results) {
            t.mock({'start.last': last(result)});
            await t.page.evaluate(async () => { await getStart(); refresh(); });
            t.has(result, await t.page.textContent('.under'), text);
            t.is(result + ', colour', await t.page.evaluate(() => !!scr.querySelector('.under b')), /failed/.test(result));
        }
        await t.check('last-start');
        for (const [more, text] of [[{load: '0x809f0003'}, 'still busy'], [{load: '0x809f0001'}, 'sce_sys/keystone is missing'], [{result: 'import_failed', import: '0x110'}, 'from a newer GT7'], [{result: 'import_failed', import: '0x310'}, 'not complete'], [{result: 'import_failed', import: '0x400'}, 'broke off: its end is missing. GT7 did not import it. Nothing was changed']]) {
            t.mock({'start.last': last('load_failed', more)});
            await t.page.evaluate(async () => { await getStart(); refresh(); });
            t.has(JSON.stringify(more), await t.page.textContent('.under'), text);
        }
        t.mock({'start.last': last('imported'), 'career.users.0.offline': NO_OFFLINE});
        await t.page.evaluate(async () => { await getCareer(); await getStart(); refresh(); });
        t.has('closed before the map', await t.page.textContent('.under'), 'was not saved');
        await t.keys('Escape');
        await t.page.evaluate(() => focusOn(targets()[6]));
        const launch = (stage, failed) => ({'status.launch': {requests: 1, pid: 5, stage, failed: failed || ''}});
        const intro = async text => t.page.waitForFunction(x => scr.querySelector('.intro').textContent.includes(x), text, {timeout: 5000}).catch(async () => t.fail(`home: "${text}" is not in "${await t.page.textContent('.intro')}"`));
        // As the payload has them: launch_stages in src/engine.c.
        await see(Object.assign(launch('launch request received'), {'status.gameRunning': 1, 'career.gameRunning': true, 'start.last': last('none')}), 'GT7 is starting');
        await see(launch('installing split wheel offsets'), 'GT7 is starting');
        const engine = fs.readFileSync(path.join(__dirname, '../src/engine.c'), 'utf8');
        for (const stage of ['not GT7', 'unsupported game version', 'game module unavailable', 'saved configuration unavailable', 'patch generation failed', 'patch write failed', 'the other copy of GT7', 'a backports folder keeps the patches out', 'GT7 is locked by the PS5']) {
            t.is('a stage of the payload: ' + stage, engine.includes(`"${stage}"`), true);
            await see(launch('saved patches applied'), 'running with your settings');
            await see(launch(stage), 'without your settings');
            await intro('without your settings');
        }
        await t.check('settings-not-in');
        await see(launch('patch write failed', 'More wheel offsets could not be installed'), 'not everything is on');
        await see(launch('runtime loader install failed', 'Race Display and More wheel offsets could not be installed'), 'not everything is on');
        await see(launch('all patches disabled'), 'everything is turned off');
        // Left out because of Car DLC is as chosen: no problem, now or after GT7 was closed.
        t.is('the words for a lost hook', engine.includes(`"${STUCK}"`), true);
        t.is('the words of the payload', LEFT_OUT.map(x => engine.includes(`"${x}"`)), [true, true]);
        for (const words of LEFT_OUT) {
            await see(launch('patch write failed'), 'without your settings');
            await see(launch('saved patches applied', words), 'running with your settings');
            await intro(words + '.');
            t.is('not red', await t.page.evaluate(() => stateNow()[0]), 'good');
        }
        // The longest reasons there are.
        const words = fs.readFileSync(path.join(__dirname, '../src/overlay.h'), 'utf8').replace(/" where "/g, 'internal drive');
        for (const [i, reason] of OVERLAYS.entries()) {
            t.is('the words for an overlay', words.includes(`"${reason}"`), true);
            await see(launch('a backports folder keeps the patches out', reason), 'without your settings');
            await intro(reason + '.');
            await t.check('overlay' + (i || ''));
        }
        await see(launch('the other copy of GT7', 'GT7 EE is set to PPSA01317, this is PPSA01316. Close GT7 and restart the PS5: then it takes this one'), 'without your settings');
        await intro('this is PPSA01316');
        await t.check('other-copy');
        // A copy that firmware 14 locks: said in whole, while it runs and after it, and no word of changed files or the file cleaner.
        const locked = 'This copy of GT7 is locked by the PS5 on firmware 14 (disc or PS Store copy). Nothing went in, so Offline Mode is not on';
        t.is('the words for a locked copy', engine.includes(`"${locked}"`), true);
        await see(launch('GT7 is locked by the PS5', locked), 'without your settings');
        await intro(locked + '.');
        await t.check('locked-copy');
        await see({'status.gameRunning': 0, 'career.gameRunning': false}, 'The last start had a problem');
        await intro(locked + '.');
        t.is('a locked copy is no changed one', await t.page.evaluate(() => [misfit(), refused(), startAgain()]), [false, false, false]);
        await t.check('locked-copy-closed');
        await see(Object.assign(launch('saved patches applied', LEFT_OUT[0]), {'status.gameRunning': 1, 'career.gameRunning': true}), 'running with your settings');
        await see({'status.gameRunning': 0, 'career.gameRunning': false}, 'Ready, GT7 is closed');
        await intro('Everything is ready');
        await see(Object.assign(launch('all patches disabled'), {'status.gameRunning': 1, 'career.gameRunning': true}), 'everything is turned off');
        await see(launch('something new'), 'running with your settings');
        // The launch hook did not report this start (gt7_engine_launch_status): the one before says nothing about it.
        // Nor what the career did then.
        const unknown = requests => ({'status.launch': {requests, pid: 0, stage: 'waiting for a launch request', failed: ''}});
        await see(Object.assign(unknown(1), {'start.last': REFUSED}), 'GT7 is starting');
        await intro('GT7 is starting');
        await see({}, 'GT7 is running unchanged');
        await intro('Your settings are not in');
        await t.check('unchanged');
        // The payload was loaded while GT7 ran: the settings can be those of the one before.
        await see(unknown(0), 'GT7 is running, settings not known');
        await intro('started before GT7 EE, or without it');
        await t.check('settings-not-known');
        t.mock({'start.last': last('none')});
        await see(launch('game module unavailable', 'The console does not answer. Restart the PS5'), 'restart the PS5');
        await see(launch('closed: patches only in part', 'The patches went in only in part. Close GT7 and start it again'), 'Do not play');
        await intro('Close GT7');
        await t.check('half-in');
        await see(Object.assign(launch('closed: patches only in part', 'The patches went in only in part, so GT7 was closed. Start it again'), {'status.gameRunning': 0, 'career.gameRunning': false}), 'GT7 was closed, start it again');
        await intro('had to be closed');
        await t.check('closed');
        // Not the known copy: closed, or it has to be by hand.
        await see(Object.assign(launch('closed: places of GT7 do not fit', 'This GT7 is not the copy that GT7 EE knows and could not be closed. Close it now to protect your online career'), {'status.gameRunning': 1, 'career.gameRunning': true}), 'Close GT7 now');
        await intro('could not be closed');
        await t.check('not-known-open');
        await see(Object.assign(launch('closed: places of GT7 do not fit', 'This GT7 is not the copy that GT7 EE knows. It was closed to protect your online career'), {'status.gameRunning': 0, 'career.gameRunning': false}), 'GT7 was closed, this copy is not known');
        await intro('had to be closed');
        await t.check('not-known-closed');
        // The one in a backports folder is not known: no cleaner for it. The page says it before the next start, too.
        const folder = 'The eboot.bin in a backports folder is not the one that GT7 EE knows. GT7 was closed to protect your online career';
        const unseen = 'A drive took too long to answer, so GT7 was not checked and was closed to protect your online career. Wait a moment, then start it again';
        t.is('the words of the payload', [folder, unseen, 'closed: a drive did not answer'].map(x => engine.includes(`"${x}"`)), [true, true, true]);
        await see(launch('closed: places of GT7 do not fit', folder), 'this copy is not known');
        await intro('The eboot.bin in a backports folder');
        await t.page.evaluate(() => startGame());
        await t.settle();
        t.is('what to do', await t.page.evaluate(() => [dlg.textContent.includes('Take that file out of the folder'), dlg.textContent.includes('Another'), [...dlg.querySelectorAll('.btn')].map(x => x.textContent)]), [true, false, ['Report', 'Start GT7', 'Close']]);
        await t.check('folder-closed');
        await t.page.evaluate(() => closeDialog());
        await t.settle();
        await see(Object.assign(launch('waiting for a launch request'), {'status.hook.problem': OVERLAYS[1]}), 'GT7 gets no settings now');
        await intro(OVERLAYS[1] + '.');
        await see(Object.assign(launch('closed: a drive did not answer', unseen), {'status.hook.problem': ''}), 'GT7 was closed, start it again');
        await intro('was not checked');
        t.is('no other copy', await t.page.evaluate(() => misfit()), false);
        await t.check('unseen-closed');
        // The career while GT7 starts.
        await see(Object.assign(launch('saved patches applied'), {'status.gameRunning': 1, 'career.gameRunning': true, 'start.last': last('loading')}), 'loading your career');
        await see({'start.last': last('asking')}, 'asking about your career');
        await see({'start.last': last('loaded')}, 'running with your settings');
        await see({'status.gameRunning': 0, 'career.gameRunning': false}, 'Ready');
        await see({'status.gameRunning': 1, 'career.gameRunning': true, 'start.last': REFUSED}, 'could not load your career');
        await see({'status.gameRunning': 0, 'career.gameRunning': false}, 'The last start had a problem');
        await intro('was not loaded');
        return t;
    },
    async home(b) {
        const t = await open(b, 'home', WIDE, '127.0.0.1');
        await t.start();
        t.is('start', await t.at(), 'home: Save Data');
        await t.check('home');
        // Into every place and back to the same one.
        for (const [key, name, screen] of [['ArrowUp', 'Balance', 'balance'], ['ArrowRight', 'Race Display', 'hud'], ['ArrowRight', 'Game Settings', 'settings'], ['ArrowDown', 'Extras', 'extras'], ['ArrowLeft', 'Help', 'help']]) {
            await t.keys(key);
            t.is('move', await t.at(), 'home: ' + name);
            await t.keys('Enter');
            t.has('opened', await t.at(), screen + ': ');
            await t.keys('Escape');
            t.is('back', await t.at(), 'home: ' + name);
        }
        await t.keys('ArrowLeft', 'Enter');
        await t.started();
        await t.check('started');
        await t.keys('Enter');
        t.has('state', await t.page.textContent('#state'), 'GT7 is running');
        await t.keys('Enter');
        t.has('second start', await t.at(), 'dialog GT7 is running');
        await t.keys('Escape');
        t.mock({'status.launch.failed': 'Offline Mode could not be checked'});
        await t.page.waitForFunction(() => $('state').textContent.includes('not everything'));
        t.has('failed patch', await t.page.textContent('.intro'), 'could not be checked');
        await t.check('failed-patch');
        t.mock({'status.gameRunning': 0, 'status.launch.failed': '', startGame: false, 'status.engineRunning': false, 'status.engineActive': false});
        await t.page.waitForFunction(() => $('state').textContent.includes('Turned off'));
        await t.keys('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('did not start'));
        await t.check('not-started');
        return t;
    },
    async saves(b) {
        const t = await open(b, 'saves', WIDE, '127.0.0.1');
        await t.start();
        await t.keys('Enter');
        t.is('focus', await t.at(), 'saves: Import online career');
        await t.check('saves');
        await t.keys('Enter');
        await t.check('import');
        t.has('whose', await t.page.textContent('.scr h1'), 'Import online career of player_one');
        // A short press must not import.
        await t.keys('Enter');
        t.is('armed', await t.at(), 'import: Press again to confirm');
        await t.wait(3100);
        t.is('disarmed', await t.at(), 'import: Hold to import');
        t.mock({slow: 8});
        const start_ = await t.page.locator('.btn', {hasText: 'Hold to import'}).boundingBox();
        await t.hold('Enter');
        await t.wait(500);
        // The button is gone, not only out of sight.
        await t.page.mouse.move(start_.x + 40, start_.y + 20, {steps: 4});
        await t.page.mouse.down();
        await t.wait(1000);
        await t.page.mouse.up();
        t.is('no hidden button', await t.page.evaluate(() => [!!dlg, scr.querySelectorAll('.f').length]), [false, 0]);
        await t.keys('Escape');
        t.is('stays while it runs', await t.page.evaluate(() => scr._name + scr._busy), 'importtrue');
        if (shots) await t.page.screenshot({path: `${shots}/saves-import-runs.jpg`, type: 'jpeg', quality: 70});
        // It ends on the home screen with a message, no question.
        await t.page.waitForFunction(() => scr._name === 'home' && $('note').classList.contains('y'), null, {timeout: 15000});
        await t.wait(600);
        await t.check('import-done');
        t.has('text', await t.page.textContent('#note'), 'Done. Your online career is in the offline game now.');
        t.is('home after an import', await t.page.evaluate(() => [stack.length, !!dlg]), [0, false]);
        t.is('on Save Data', await t.at(), 'home: Save Data');
        await t.keys('Enter');
        t.has('undo offered', await t.page.textContent('.scr'), 'Undo the import');
        t.mock({slow: 1});
        await t.to('Undo the import');
        await t.keys('Enter');
        await t.check('undo');
        t.has('whose', await t.at(), 'dialog Undo the import of player_one?');
        t.has('what it costs', await t.page.evaluate(() => dlg.textContent), 'What you played since the import goes with it.');
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('undone'));
        await t.keys('Enter');
        t.is('undo gone', (await t.page.textContent('.scr')).includes('Undo the import'), false);
        await t.page.waitForFunction(() => !D.career.scanning && D.career.scanned, null, {timeout: 15000});
        await t.to('Back up now');
        await t.keys('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Backed up'));
        await t.keys('Enter');
        await t.to('Backups');
        await t.keys('Enter');
        await t.check('backups');
        await t.keys('PageDown', 'ArrowDown', 'Enter');
        await t.check('backup');
        await t.keys('ArrowRight', 'Enter');
        t.has('delete', await t.at(), 'dialog Delete this backup of player_one?');
        await t.keys('Enter');
        for (const [what, ms] of [['a button that asks again', 400], ['and its first text', 3100]]) { await t.wait(ms); await t.rest(); t.is(what, await t.page.evaluate(frame), ''); }
        const before = t.mock().career.users[0].backups.length;
        await t.hold('Enter');
        await t.becomes('one less', () => t.mock().career.users[0].backups.length, before - 1);
        await t.page.waitForFunction(() => !dlg);
        t.mock({failJob: 'The new save could not be written. Nothing was changed.'});
        await t.keys('Enter');
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('Nothing was changed'));
        await t.keys('Enter', 'Escape');
        t.is('focus is back', await t.at(), 'saves: Backups');
        await t.keys('ArrowDown', 'Enter');
        await t.check('transfer');
        await t.keys('Escape');
        t.mock({'status.gameRunning': 1, 'career.gameRunning': true, 'career.auto.error': "The console still has GT7's save open. The backup is tried again."});
        await t.page.waitForFunction(() => scr.textContent.includes('GT7 is running') && scr.textContent.includes('was not made'));
        await t.check('running');
        await t.to('Back up now');
        await t.keys('Enter');
        t.has('refused', await t.page.textContent('.dlg'), 'Close it first');
        await t.keys('Enter');
        await t.to('Player');
        await t.keys('ArrowRight');
        await t.page.waitForFunction(() => scr.textContent.includes('None yet'));
        await t.check('second-player');
        return t;
    },
    async balance(b) {
        const t = await open(b, 'balance', WIDE, '127.0.0.1');
        await t.start();
        await t.keys('ArrowUp', 'Enter');
        await t.check('balance');
        await t.keys('i');
        if (shots) { await t.wait(350); await t.page.screenshot({path: `${shots}/balance-info.jpg`, type: 'jpeg', quality: 70}); }
        t.has('explanation', await t.page.textContent('#info'), 'real money');
        await t.keys('Escape');
        t.has('still here', await t.at(), 'balance: Apply');
        // The lines below say what is true at once, on a screen that is not left.
        const lines = () => t.page.evaluate(() => all(scr, '.row small').slice(1, 4).map(e => e.textContent)), fair = await lines();
        t.has('races', fair[0], ' of 272 races pay more');
        t.has('custom', fair[2], '1.5 times the credits');
        await t.keys('Enter');
        const plain = ['What each race pays', 'The odds of each ticket', '0.6 times the credits, game default 0.6'];
        t.is('lines, off', await lines(), plain);
        await t.saved();
        await t.wait(1800);
        t.is('lines, still off', await lines(), plain);
        t.is('off', t.mock().flags, {rates: false, events: false, roulette: false});
        await t.check('off');
        await t.keys('Enter');
        await t.saved();
        t.is('on', t.mock().flags.events, true);
        t.is('lines, on', await lines(), fair);
        await t.keys('ArrowDown', 'Enter');
        await t.wait(300);
        await t.check('world');
        await t.keys('ArrowRight', 'Enter');
        await t.check('europe');
        await t.keys('Enter');
        const id = await t.page.evaluate(() => MAPS.regions[1].tracks[0].races[0].id);
        await t.keys('ArrowUp', 'ArrowUp');
        await t.saved();
        const s = t.mock(), value = s.own.events[id];
        t.is('own prize', value > 0 && Object.keys(s.own.events).length, 1);
        t.is('collected', s.modsPosts <= 4, true);
        await t.keys('r');
        await t.saved();
        t.is('balanced again', t.mock().own.events, {});
        await t.keys('ArrowRight', 'ArrowDown');
        await t.check('track');
        // Never under the game's prize, never over twice Balance.
        for (const key of ['ArrowDown', 'ArrowUp']) {
            await t.down(key);
            await t.wait(3500);
            await t.up(key);
            const r = await t.page.evaluate(() => { const x = MAPS.regions[1].tracks[0].races[1]; return [x.game, prize(x), 2 * x.fair]; });
            if (r[1] < r[0] || r[1] > r[2]) t.fail('prize out of its limits: ' + r);
        }
        await t.saved();
        await t.keys('Escape', 'Escape', 'ArrowLeft', 'Enter');
        await t.check('americas');
        await t.keys('Escape', 'ArrowRight', 'ArrowRight', 'Enter');
        await t.check('asia');
        await t.keys('Escape', 'Escape');
        t.has('focus is back', await t.at(), 'balance: World Circuits');
        t.mock({cut: ['World Circuits 1001103: 900000 to 60000']});
        await t.keys('ArrowDown', 'ArrowDown', 'Enter', 'ArrowRight');
        await t.saved();
        t.is('rate', t.mock().own.rates, {CustomRace: 1.6});
        t.has('limit message', await t.page.textContent('#note'), 'World Touring Car 900, Autopolis');
        await t.check('custom');
        await t.keys('Escape');
        await t.check('balance-own');
        t.mock({refuse: 'The settings could not be written.'});
        await t.to('Remove my own values');
        await t.keys('Enter');
        await t.hold('Enter');
        await t.page.waitForFunction(() => $('saved').textContent === 'Not saved');
        t.has('error', await t.page.textContent('#note'), 'could not be written');
        await t.page.waitForFunction(() => own.rates.CustomRace).catch(() => {});
        t.is('old value shown', await t.page.evaluate(() => own.rates), {CustomRace: 1.6});
        return t;
    },
    async tickets(b) {
        const t = await open(b, 'tickets', WIDE, '127.0.0.1');
        await t.start();
        await t.keys('ArrowUp', 'Enter', 'ArrowDown', 'ArrowDown', 'Enter');
        await t.check('tickets');
        await t.keys('ArrowRight', 'ArrowDown');
        t.has('move', await t.at(), 'tickets: 5-Star Ticket');
        for (let id = 1; id <= 6; id++) {
            await t.page.evaluate(i => focusOn(targets()[i - 1]), id);
            await t.keys('Enter');
            await t.check('ticket-' + id);
            // Every slider to its end: the odds always add up to 100.
            const n = await t.page.evaluate(() => targets().length);
            for (let i = 0; i < n; i++) { await t.keys('ArrowRight', 'ArrowRight', 'ArrowRight'); await t.keys('ArrowDown'); }
            const sum = await t.page.evaluate(id => own.tickets[id] && own.tickets[id].rates.reduce((a, x) => a + x, 0), id);
            t.is('sum of ticket ' + id, sum, 100);
            await t.keys('Escape');
            t.has('focus is back', await t.at(), `tickets: ${id}-Star Ticket`);
        }
        await t.saved();
        t.is('saved', Object.keys(t.mock().own.roulette).length, 6);
        // The same from the game's own tickets, some of which lack a prize.
        await t.keys('Escape', 'ArrowUp', 'ArrowUp', 'ArrowUp', 'Enter', 'Enter');
        await t.wait(300);
        await t.saved();
        t.is('own tickets gone', t.mock().own.roulette, {});
        await t.to('Tickets');
        await t.keys('Enter', 'ArrowDown', 'ArrowRight', 'ArrowRight', 'Enter');
        await t.check('game-ticket');
        await t.keys('ArrowDown', 'ArrowRight', 'ArrowRight');
        await t.saved();
        t.is('a new prize', t.mock().own.roulette[6], {values: [0, 500000, 1000000, 2000000, 0, 0, 3, -1, -1, -1, 0, 0], rates: [0, 38, 20, 2, 0, 0, 40, 0, 0, 0, 0, 0]});
        return t;
    },
    async settings(b) {
        const t = await open(b, 'settings', WIDE, '127.0.0.1');
        await t.start();
        const config = async () => t.mock().status.config;
        await t.keys('ArrowUp', 'ArrowRight', 'ArrowRight', 'Enter', 'ArrowRight', 'ArrowRight');
        await t.saved();
        let c = await config();
        t.is('region Europe', [c.preset, c.language, c.units, c.power], [2, 2, 1, 1]);
        await t.check('settings');
        await t.keys('ArrowDown', 'Enter');
        t.has('list', await t.at(), 'dialog Language: English (UK)');
        await t.check('languages');
        await t.keys('ArrowDown', 'ArrowDown', 'Enter');
        await t.saved();
        c = await config();
        t.is('language', [c.language, c.preset], [19, 0]);
        await t.to('Flag');
        await t.keys('Enter');
        t.is('as in the game first', await t.at(), 'flag: As in the game');
        await t.keys('ArrowRight', 'ArrowRight', 'ArrowRight');
        t.is('by letter', await t.at(), 'flag: Canada');
        await t.keys('ArrowRight', 'ArrowLeft');
        await t.check('flags');
        await t.keys('ArrowDown', 'Enter');
        await t.saved();
        t.is('flag', (await config()).country, 6);
        t.has('back with the flag', await t.page.evaluate(() => cur.textContent), 'Chile');
        await t.keys('Enter');
        t.is('the one in use first', await t.at(), 'flag: Chile');
        await t.keys('Escape');
        await t.keys('Escape', 'ArrowDown', 'Enter');
        await t.check('extras');
        t.has('how the movie is skipped', await t.page.textContent('.scr'), 'Hold Circle to skip it');
        t.is('every option has a switch', (await t.page.evaluate(() => EXTRAS.map(x => x.id))).concat('race_info_display').sort(), require('../patches/manifest.json').map(x => x.source).sort());
        await t.to('More wheel offsets');
        await t.keys('Enter');
        await t.to('Downshift at any speed');
        await t.check('extras-downshift');
        await t.keys('Enter');
        await t.saved();
        t.is('downshift on', (await config()).patches.includes('downshift_any_speed'), true);
        await t.keys('Enter');
        await t.saved();
        t.is('downshift off', (await config()).patches.includes('downshift_any_speed'), false);
        await t.to('Quick dealer');
        await t.keys('Enter');
        await t.to('Car DLC');
        await t.keys('i');
        // Neither the answer to the last change nor the next look at the payload closes it.
        await t.saved();
        await t.wait(1800);
        t.has('explanation', await t.page.evaluate(() => info ? info.textContent : ''), 'those three are off');
        await t.keys('Escape', 'Enter');
        await t.check('dlc-question');
        for (const x of ['More wheel offsets and Flag', '37 cars in a test', 'may not take them out', 'a backup from before']) t.has('question', await t.page.textContent('.dlg'), x);
        t.is('backup first', [await t.at(), (await config()).patches.includes('unlock_vehicle_dlcs')], ['dialog Turn Car DLC on?: Back up, then turn on', false]);
        // The backup does not work: the switch stays off.
        t.mock({'career.users.0.offline.usable': false});
        await t.keys('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('This save is damaged'), null, {timeout: 15000});
        await t.pick('Close');
        await t.keys('Enter');
        t.is('still off', (await config()).patches.includes('unlock_vehicle_dlcs'), false);
        t.mock({'career.users.0.offline.usable': true});
        await t.to('Car DLC');
        await t.keys('Enter', 'Enter');
        await t.page.waitForFunction(() => patch('unlock_vehicle_dlcs') && !dlg, null, {timeout: 15000});
        await t.saved();
        t.is('a backup by hand', t.mock().career.users[0].backups.slice(0, 2).map(x => x.kind), ['manual', 'manual']);
        c = await config();
        t.is('with DLC', [c.patches.includes('unlock_vehicle_dlcs'), c.patches.includes('wheel_offset_custom'), c.country], [true, false, -1]);
        await t.check('extras-dlc');
        await t.to('More wheel offsets');
        await t.keys('Enter');
        t.has('blocked', await t.page.textContent('.dlg'), 'together with Car DLC');
        await t.keys('Enter');
        await t.to('Car DLC');
        await t.keys('Enter');
        await t.wait(150);
        await t.saved();
        c = await config();
        // While GT7 runs no backup can be made, without an offline career there is none to make: said, and nothing but the switch is left.
        await t.to('Car DLC');
        for (const [set, why] of [[{'status.gameRunning': 1, 'career.gameRunning': true}, 'It cannot be made now. GT7 is running.'], [{'status.gameRunning': 0, 'career.gameRunning': false, 'career.users.0.offline': LOST}, 'There is no offline career yet.']]) {
            t.mock(set);
            await t.page.evaluate(async () => { takeStatus(await call('/api/status')); await getCareer(); refresh(); });
            await t.settle();
            await t.keys('Enter');
            t.has('no backup', await t.page.textContent('.dlg'), why);
            t.is('no backup', await t.page.evaluate(() => all(dlg, '.btn').map(e => e.textContent)), ['Turn on', 'Cancel']);
            await t.check('dlc-no-backup');
            await t.pick('Cancel');
            await t.keys('Enter');
        }
        t.is('without DLC', [c.patches.includes('unlock_vehicle_dlcs'), c.patches.includes('wheel_offset_custom'), c.country >= 0], [false, true, true]);
        await t.to('Offline Mode');
        await t.keys('Enter');
        await t.saved();
        t.is('dealer goes with Offline Mode', (await config()).patches.filter(x => /offline|store/.test(x)), []);
        t.mock({'status.config.patches': (await config()).patches.concat('free_photo_camera'), 'status.freeCamera': {available: true, normalMultiplier: 6, fastMultiplier: 12, verticalMultiplier: 1}});
        await t.page.waitForFunction(() => scr.textContent.includes('Replay camera speed'));
        await t.to('Up and down');
        await t.check('camera');
        await t.keys('ArrowRight', 'ArrowRight');
        await t.saved();
        t.is('camera', t.mock().status.freeCamera.verticalMultiplier, 3);
        await t.keys('Escape', 'ArrowUp', 'ArrowLeft', 'Enter', 'Enter');
        await t.saved();
        await t.page.waitForFunction(() => D.hud && !scr.querySelector('.row.off'));
        await t.check('hud');
        await t.keys('ArrowDown', 'Enter');
        await t.page.waitForFunction(() => !hudBusy);
        const shown_ = async () => t.mock().hud.visible.filter(x => !x.enabled).map(x => x.identifier).sort();
        t.is('one item off', await shown_(), ['position_lap_counter']);
        t.is('faded out of the picture', await t.page.evaluate(() => all(scr, '.hi.gone').length), 1);
        // Parts of one thing go together.
        await t.to('Fastest lap');
        await t.keys('Enter');
        await t.page.waitForFunction(() => !hudBusy);
        t.is('three parts', await shown_(), ['fastest_lap', 'fastest_lap_2', 'fastest_lap_3', 'position_lap_counter']);
        await t.to('ABS light');
        await t.check('hud-small');
        await t.to('Round speedometer');
        await t.check('hud-bumper');
        // The two groups of four lamps as the game has them, seen on the console.
        t.is('lamps', await t.page.evaluate(() => { const l = hudItems().filter(x => x.place[2] === 22), row = (left, top) => l.filter(x => (x.place[0] < 500) === left && (x.place[1] < 510) === top).sort((a, b) => a.place[0] - b.place[0]).map(x => x.ids[0]); return [row(true, true), row(true, false), row(false, true), row(false, false)]; }),
            [['abs_indicator', 'handbrake_indicator'], ['auto_drive_auto_brake_icon', 'auto_drive_auto_steer_icon'], ['lights_indicator', 'counter_steer_indicator'], ['tcs_indicator', 'asm_indicator']]);
        // Every item of the payload has a switch, a sentence and a place in the picture.
        t.is('nothing is missing', await t.page.evaluate(() => { const l = D.hud.raceInfoDisplay, ids = [].concat(...HUD_GROUPS.map(g => [].concat(...g[2].map(i => i[0])))); return l.visible.concat(l.hidden).map(x => x.identifier).filter(x => x && x !== 'ungrouped' && !ids.includes(x)); }), []);
        t.is('inside the picture', await t.page.evaluate(() => all(scr, '.hi').filter(g => { const a = g.querySelector('.spot').getBoundingClientRect(), b = g.querySelector('.dr').getBoundingClientRect(); return b.left < a.left - 3 || b.right > a.right + 3 || b.top < a.top - 3 || b.bottom > a.bottom + 3; }).map(g => hudItems()[g.dataset.i].name)), []);
        const over = await t.page.evaluate(() => { const l = hudItems().map(x => [x.name, x.view, x.place]), out = []; l.forEach((a, i) => l.slice(i + 1).forEach(b => { if (a[1] && b[1] && a[1] !== b[1]) return; const p = a[2], q = b[2]; if (Math.min(p[0] + p[2], q[0] + q[2]) - Math.max(p[0], q[0]) > 0 && Math.min(p[1] + p[3], q[1] + q[3]) - Math.max(p[1], q[1]) > 0) out.push(a[0] + ' / ' + b[0]); })); return out; });
        t.is('no place twice', over, []);
        return t;
    },
    async report(b) {
        // The report: read, copied and saved on a PC, the way to it from every refusal of a copy of GT7. On the PS5 only the address and the text.
        const t = await open(b, 'report', {...WIDE, acceptDownloads: true}, '192.168.1.50'), page = t.page, first = 'GT7 Enhanced Edition report 1\n';
        const MISFIT = 'This GT7 is not the copy that GT7 EE knows. It was closed to protect your online career', ready = () => page.waitForFunction(() => scr._name === 'report' && !scr.querySelector('.row.off') && scr.querySelector('textarea').value.length > 100);
        const text = () => page.evaluate(() => scr.querySelector('textarea').value);
        await t.start();
        await page.evaluate(() => openScreen('help'));
        await t.settle();
        await t.to('Report a problem');
        await t.keys('Enter');
        await ready();
        await t.check('report');
        t.is('text', (await text()).startsWith(first), true);
        if (b.ps5) {
            t.has('the address', await page.textContent('.scr .clip'), 'http:// and the address of this PS5 and :7210');
            t.is('in the text at once', await page.evaluate(() => [cur.className.includes('report'), $('keys').textContent.includes('Read')]), [true, true]);
            await t.keys('ArrowLeft');
            t.is('the way back to it is said', await page.evaluate(() => [cur.className.includes('report'), $('keys').textContent.includes('Read the report')]), [false, true]);
            await t.keys('ArrowRight');
            t.is('Right', await page.evaluate(() => cur.className.includes('report')), true);
            t.is('nothing to copy here', await page.evaluate(() => scr.textContent.includes('Copy report')), false);
        }
        // The whole of it can be read with the keys.
        await page.evaluate(() => focusOn(scr.querySelector('.report')));
        await t.keys('ArrowDown', 'ArrowDown', 'ArrowDown');
        await page.waitForFunction(() => { const a = scr.querySelector('textarea'); return a.scrollTop + a.clientHeight >= a.scrollHeight - 2; });
        t.is('still in the text', await page.evaluate(() => cur.className.includes('report')), true);
        await t.check('read');
        if (!b.ps5) {
            // On a PC a backup has one button more.
            await page.evaluate(() => { const u = saveUser(), b = u.backups[1]; b.files.push({name: 'sdimg_sce_sdmemory', size: 4e7}); backupMenu(u, b); });
            await t.keys('Enter');
            t.is('five buttons in one line', await page.evaluate(() => [all(dlg, '.btn').length, all(dlg, '.btns .btn').filter(e => e.lastChild.offsetHeight > 50 || e.offsetLeft + e.offsetWidth > dlg.offsetWidth - 60).map(e => e.textContent)]), [5, []]);
            await t.keys('Escape');
            t.is('no secure address', await page.evaluate(() => [isSecureContext, !navigator.clipboard]), [false, true]);
            await t.keys('ArrowLeft');
            await t.to('Copy report');
            await page.evaluate(() => { document.addEventListener('copy', () => { window.copied = getSelection().toString() || document.activeElement.value; }); });
            await t.keys('Enter');
            t.is('copied', await page.evaluate(() => window.copied === scr.querySelector('textarea').value), true);
            t.has('says so', await page.textContent('#note'), 'The report is copied');
            await page.evaluate(() => { window.copied = ''; document.execCommand = () => false; });
            await t.wait(250);
            await page.mouse.click(300, 385);
            t.has('refused', await page.textContent('#note'), 'copy it by hand');
            await t.wait(400);
            t.is('selected', await page.evaluate(() => { const a = document.activeElement; return !!a.value && a.selectionEnd - a.selectionStart === a.value.length; }), true);
            await t.to('Save as file');
            const [file] = await Promise.all([page.waitForEvent('download'), t.keys('Enter')]);
            t.is('name', file.suggestedFilename(), 'gt7-ee-report.txt');
            t.is('saved', require('fs').readFileSync(await file.path(), 'utf8'), await text() + '\n');
        }
        await t.keys('Escape');
        t.has('back', await t.at(), 'help: Report a problem');
        // A copy that does not fit: Help has the report first, Start GT7 says it and leads there.
        t.mock({'status.launch.failed': MISFIT, 'status.launch.stage': 'closed: places of GT7 do not fit', 'cleaner.shadowmount': 0});
        await page.waitForFunction(() => scr.textContent.includes('the report says where'));
        t.is('first in Help', await page.evaluate(() => targets()[0].querySelector('.t').firstChild.textContent), 'Report a problem');
        await t.check('help-misfit');
        await t.keys('Escape');
        await page.evaluate(() => focusOn(all(scr, '.pav')[6]));
        await t.keys('Enter');
        t.has('start', await t.at(), 'dialog This copy of GT7 does not fit: Clean the files');
        t.has('every start', await page.evaluate(() => dlg.textContent), 'Restart the PS5 and load only this one.');
        await t.check('misfit');
        t.is('not started', t.mock().status.gameRunning, 0);
        await t.keys('ArrowRight', 'Enter');
        await ready();
        t.has('the reason', await text(), 'Reason: This GT7 is not the copy');
        await t.keys('Escape', 'Enter');
        await t.keys('Enter');
        t.has('the cleaner', await t.at(), 'cleaner: Clean the files on this PS5');
        await t.keys('Escape', 'Enter');
        await t.keys('ArrowRight', 'ArrowRight', 'Enter');
        await t.becomes('started all the same', () => t.mock().status.gameRunning, 1);
        await t.started();
        await t.keys('Enter');
        t.mock({'status.launch.failed': '', 'status.launch.stage': 'unsupported game version'});
        await page.waitForFunction(() => misfit() && !D.status.launch.failed);
        await t.keys('Enter');
        t.has('another version', await page.evaluate(() => dlg.textContent), 'is not version 01.710.000');
        t.is('nothing to clean or start', await page.evaluate(() => all(dlg, '.btn').map(e => e.textContent)), ['Report', 'Close']);
        await t.keys('Escape');
        if (b.ps5) return t;
        // The file cleaner refuses a file: the report is right there and says how the file differs. A name of a folder or a person never gets in.
        await page.evaluate(() => openScreen('cleaner'));
        await t.settle();
        await t.check('cleaner');
        t.is('no report yet', await page.evaluate(() => scr.textContent.includes('Send a report')), false);
        const eboot = Buffer.alloc(0x5000);
        eboot.writeUInt32BE(0x7f454c46, 0);
        eboot.writeUInt32LE(64, 0x20);
        eboot.writeUInt16LE(1, 0x38);
        [[1, 0], [5, 4], [0x4000, 8], [0x1000, 32]].forEach(([v, at_]) => eboot.writeUInt32LE(v, 64 + at_));
        const choose = async files => { const [picker] = await Promise.all([page.waitForEvent('filechooser'), page.evaluate(() => all(scr, '.row').filter(r => titleOf(r) === 'Choose files')[0]._go())]); await picker.setFiles(files); };
        await choose([{name: 'eboot.bin', mimeType: '', buffer: eboot}, {name: 'player_one.txt', mimeType: '', buffer: Buffer.from('player_one')}]);
        await page.waitForFunction(() => scr.textContent.includes('Not known yet') && scr.textContent.includes('The cleaner does not know these files yet'));
        await t.check('refused');
        t.has('said where the clean files are made', await page.evaluate(() => all(scr, '.row').filter(r => titleOf(r) === 'Make clean files')[0].textContent), 'Not possible yet: the cleaner does not know 1 file of this copy. Nothing was changed. Please send a report');
        await t.to('Send a report');
        await t.keys('Enter');
        await ready();
        t.has('the file', await text(), 'Game files:\neboot.bin: not known, 20480 bytes, SHA-256 ' + require('crypto').createHash('sha256').update(eboot).digest('hex') + '\n  program: laid out differently, parts 0+1000');
        t.is('no other name', /player_one/.test(await text()), false);
        // A file that the package builder put in: fine as it is.
        await t.keys('Escape');
        const [right, sprx] = [Buffer.alloc(100, 1), 'right.sprx'];
        await page.evaluate(([size, sha256]) => { $('clean-manifest').textContent = JSON.stringify(Object.assign(embedded('clean-manifest'), {files: embedded('clean-manifest').files.map(f => /right/.test(f.path) ? Object.assign(f, {inputs: [{size, sha256, packer: true}]}) : f)})); D.files = {}; stack.pop(); scr.remove(); openScreen('cleaner'); }, [100, require('crypto').createHash('sha256').update(right).digest('hex')]);
        await t.settle();
        await choose([{name: sprx, mimeType: '', buffer: right}]);
        await page.waitForFunction(() => scr.textContent.includes('From the package builder, nothing to do') && scr.textContent.includes('Nothing to clean in these files'));
        await t.check('from-builder');
        t.is('no report for it', await page.evaluate(() => all(scr, '.row').some(r => /^Send a report/.test(r.textContent))), false);
        t.has('in the report', await page.evaluate(() => filesReport()), 'right.sprx: clean, 100 bytes');
        // Everything differs, in every file, and long logs: still short enough for one message.
        const long = await page.evaluate(() => {
            const files = embedded('clean-manifest').files, differ = Array.from({length: 1491}, (x, i) => [i, 0xffffffff - i]);
            files.forEach(f => { D.files[f.path] = {kind: 'unsupported', size: 1e10, sha256: 'f'.repeat(64)}; });
            D.files['eboot.bin'].program = {blocks: 1491, differ};
            D.report = 'x'.repeat(5000);
            return [reportText().length, filesReport().length, filesReport().includes('077:ffffff88\n  map: ' + 'f'.repeat(372) + 'e'), filesReport().trim().split('\n').length];
        });
        t.is('fits', [long[0] <= 8000, long[1] <= 3900, long[2]], [true, true, true]);
        return t;
    },
    async cleaner(b) {
        // One button on the PS5 for a copy with an old patch: from the refusal to the next start, and out again.
        const t = await open(b, 'cleaner', WIDE, b.ps5 ? '127.0.0.1' : '192.168.1.50'), page = t.page, MISFIT = 'This GT7 is not the copy that GT7 EE knows. It was closed to protect your online career';
        const says = text => page.waitForFunction(x => scr._name === 'cleaner' && scr.querySelector('.row').textContent.includes(x), text, {timeout: 15000}), line = () => page.evaluate(() => stateNow()[1]);
        const buttons = () => page.evaluate(() => all(dlg, '.btn').map(e => e.textContent));
        t.mock({'status.launch': {requests: 1, pid: 123, stage: 'closed: places of GT7 do not fit', failed: MISFIT}, slow: 6, cleanOpen: true});
        await t.start();
        await page.waitForFunction(() => D.cleaner);
        await page.evaluate(() => focusOn(all(scr, '.pav')[6]));
        await t.keys('Enter');
        t.is('offered first', [await t.at(), await buttons()], ['dialog This copy of GT7 does not fit: Clean the files', ['Clean the files', 'Report', 'Start GT7', 'Close']]);
        t.has('the way out', await page.evaluate(() => dlg.textContent), 'take GT7 EE out of the autoload and restart the PS5');
        await t.check('offer');
        await t.keys('Enter');
        await says('Copying the game files');
        t.has('at the top', await line(), 'GT7 opens and closes by itself');
        await t.check('copying');
        await says('Checking the files');
        // The refusal of that start is no news, only a GT7 that stays open is.
        t.is('said meanwhile', await page.evaluate(() => [0, 1].map(gameRunning => {
            const was = D.status, before = $('note').textContent;
            takeStatus({...was, launch: {...was.launch, failed: ''}});
            takeStatus({...was, gameRunning, launch: {...was.launch, failed: 'Refused ' + gameRunning}});
            const text = $('note').textContent;
            D.status = was;
            return text === before ? '' : text;
        })), ['', 'Refused 1.']);
        t.has('at the top', await line(), 'Working on the game files, ');
        await says('Making the clean files');
        await t.check('making');
        await says('Close GT7 now');
        t.is('at the top', await line(), 'Close GT7 now, then the clean files go in');
        await t.check('close-now');
        await t.keys('Escape');
        t.is('on the home screen', await page.evaluate(() => INTRO.start()[0]), 'Close GT7 now');
        await page.evaluate(() => openScreen('cleaner'));
        await t.settle();
        t.is('not taken out while it works', await page.evaluate(() => scr.textContent.includes('Take the clean files out')), false);
        t.mock({'status.gameRunning': 0, 'career.gameRunning': false});
        await says('Start GT7 again');
        await page.waitForFunction(() => scr.textContent.includes('Take the clean files out'));
        t.is('at the top', await line(), 'The clean files are in, start GT7 again');
        await t.check('done');
        await page.evaluate(() => focusOn(scr.querySelector('.row')));
        await t.keys('Enter');
        await t.becomes('started, no question', () => t.mock().status.gameRunning, 1);
        await t.started();
        await t.keys('Enter');
        await says('Clean the files on this PS5');
        t.is('fits now', await page.evaluate(() => misfit()), false);
        t.has('in the report', await page.evaluate(() => reportText()), 'eboot.bin: known, can be cleaned, 110575987 bytes');
        // Out again: not while GT7 runs, and only when it is held.
        await t.to('Take the clean files out');
        await t.keys('Enter');
        t.has('says so', await page.evaluate(() => dlg.textContent), 'Close GT7 first');
        await t.hold('Enter');
        await page.waitForFunction(() => dlg && dlg.textContent.includes('GT7 is running. Close it first.'));
        await t.settle();
        await t.keys('Enter');
        t.mock({'status.gameRunning': 0, 'career.gameRunning': false});
        await page.waitForFunction(() => !running());
        await t.to('Take the clean files out');
        await t.keys('Enter');
        await t.check('take-out');
        await t.hold('Enter');
        await says('The clean files are out.');
        t.is('gone', await page.evaluate(() => [scr.textContent.includes('Take the clean files out'), cur === scr.querySelector('.row')]), [false, true]);
        // Not while GT7 runs: the PS5 starts it itself.
        t.mock({'status.gameRunning': 1, 'career.gameRunning': true});
        await says('Close GT7 first');
        await t.keys('Enter');
        t.has('close it first', await t.at(), 'dialog Not now');
        await t.keys('Enter');
        // A file it does not know, and the way to the report.
        t.mock({'status.gameRunning': 0, 'career.gameRunning': false, cleanOpen: false, cleanEnds: {state: 'failed', error: 'The cleaner does not know this copy of GT7 yet (eboot.bin), so nothing was changed. Please send the report, then the copy can be added.', files: [{path: 'eboot.bin', kind: 'unsupported', size: 5, sha256: 'cd'.repeat(32)}]}});
        await says('One minute, no PC');
        await page.evaluate(() => focusOn(scr.querySelector('.row')));
        await t.keys('Enter');
        await says('does not know this copy of GT7 yet (eboot.bin)');
        await t.check('unknown');
        t.has('the way to the report', await t.at(), 'cleaner: This copy is not known yet');
        t.has('in the report', await page.evaluate(() => reportText()), 'eboot.bin: not known, 5 bytes, SHA-256 ' + 'cd'.repeat(32));
        // A PS5 or a copy it is not for.
        t.mock({'cleaner.blocked': 'Below firmware 13.00 GT7 must not have its eboot.bin in a backports folder', 'cleaner.state': 'idle'});
        await says('Below firmware 13.00');
        await t.keys('Enter');
        t.has('refused', await page.evaluate(() => dlg.textContent), 'Below firmware 13.00');
        await t.keys('Enter');
        t.mock({'status.launch.failed': MISFIT, 'status.launch.stage': 'closed: places of GT7 do not fit'});
        await page.waitForFunction(() => misfit());
        await page.evaluate(() => startGame());
        await t.keys('Enter');
        await t.settle();
        t.is('not started for it', [await page.evaluate(() => scr._name + !!dlg), t.mock().status.gameRunning, t.mock().cleaner.state], ['cleanerfalse', 0, 'idle']);
        t.mock({'cleaner.blocked': ''});
        // Without ShadowMountPlus.
        t.mock({'cleaner.state': 'clean'});
        await says('No other GT7 mod, made by someone else, is in them.');
        await t.check('clean-already');
        t.mock({'cleaner.shadowmount': 0, 'cleaner.state': 'idle'});
        await says('it is not running');
        await t.keys('Enter');
        t.has('refused', await t.at(), 'dialog Not now');
        await t.keys('Enter');
        // Another version cannot be cleaned.
        t.mock({'status.launch.failed': '', 'status.launch.stage': 'unsupported game version'});
        await page.waitForFunction(() => otherVersion());
        await page.evaluate(() => startGame());
        t.is('another version', await buttons(), ['Report', 'Start GT7', 'Close']);
        return t;
    },
    async help(b) {
        const t = await open(b, 'help', WIDE, '127.0.0.1');
        t.releases = [{tag_name: 'v9.1.0', name: '9.1.0', body: 'Small fixes.'}, {tag_name: 'v1.0.0', body: ''}, {tag_name: 'v10.0.0', prerelease: true}];
        await t.start(4400);
        t.has('update', await t.page.textContent('#ver'), '9.1.0 is available');
        // A test version comes before the release of the same number.
        const V = ['1.0.0', '1.1.0-test1', '1.1.0-test2', '1.1.0', '1.1.2', '1.2.0-test1', '1.10.0'];
        t.is('order of versions', await t.page.evaluate(v => v.every((a, i) => v.every((b, j) => newer(a, 'v' + b) === i > j)), V), true);
        t.is('no version', await t.page.evaluate(() => ['1.1', '1.1.0-beta', '1.1.0-test', '', 'v2'].some(x => newer(x, '1.0.0') || newer('9.0.0', x))), false);
        await t.page.evaluate(() => focusOn(targets()[5]));
        await t.keys('Enter');
        await t.check('help');
        for (const [row, name] of [['Version 9.1.0', 'update'], ['How it works', 'guide'], ['File cleaner', 'cleaner'], ['Report a problem', 'report'], ['Credits', 'about']]) {
            await t.to(row);
            await t.keys('Enter');
            t.has('opened', await t.at(), name + ': ');
            await t.check(name);
            await t.keys('Escape');
            t.has('focus is back', await t.at(), 'help: ' + row);
        }
        await t.to('Turn off');
        await t.keys('Enter', 'Enter');
        await t.becomes('off', () => t.mock().status.engineActive, false);
        await t.page.waitForFunction(() => !dlg && !D.status.engineActive);
        await t.settle();
        await t.keys('Enter');
        await t.becomes('on', () => t.mock().status.engineActive, true);
        await t.page.waitForFunction(() => D.status.engineActive);
        // On firmware 14 the icon comes only when the player says so.
        t.mock({icon: false});
        await t.to('Put the icon back');
        await t.keys('Enter');
        await t.becomes('icon at once', () => t.mock().icon, true);
        t.mock({icon: false, 'status.iconOnRequest': true});
        await t.page.waitForFunction(() => D.status.iconOnRequest);
        await t.keys('Enter');
        await t.page.waitForFunction(() => dlg);
        await t.check('icon-on-request');
        await t.keys('Escape');
        t.is('no icon without a yes', t.mock().icon, false);
        await t.keys('Enter', 'Enter');
        await t.becomes('icon after a yes', () => t.mock().icon, true);
        await t.page.waitForFunction(() => !dlg);
        await t.settle();
        t.offline = true;
        await t.to('Stop the payload');
        await t.keys('Enter');
        await t.hold('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('is stopped'));
        await t.check('stopped');
        return t;
    },
    async connection(b) {
        const t = await open(b, 'connection', WIDE, '127.0.0.1');
        t.mock({'status.config.important': 0});
        await t.start(1000);
        t.has('welcome', await t.at(), 'dialog Welcome');
        await t.check('welcome');
        await t.keys('Enter');
        await t.wait(400);
        t.has('to the saves', await t.at(), 'saves: ');
        await t.saved();
        t.is('only once', t.mock().status.config.important, 1);
        t.offline = true;
        t.mock({drop: true});
        await t.page.waitForFunction(() => $('state').textContent.includes('No connection'), null, {timeout: 8000});
        await t.check('lost');
        t.mock({drop: false, 'status.token': 'b'.repeat(32)});
        await t.page.waitForFunction(() => !$('state').textContent.includes('No connection'), null, {timeout: 8000});
        // A payload that was started again has another token; nothing is lost.
        await t.keys('Escape', 'ArrowDown', 'ArrowRight');
        t.mock({'status.token': 'c'.repeat(32)});
        await t.page.evaluate(() => config({speed: 1}));
        await t.saved();
        t.is('saved with the new token', t.mock().status.config.speed, 1);
        return t;
    },
    async input(b) {
        const t = await open(b, 'input', WIDE, '127.0.0.1');
        await t.page.addInitScript(() => { window.pad = {id: 'made up', mapping: 'standard', axes: [0, 0, 0, 0], buttons: Array.from({length: 18}, () => ({pressed: false}))}; navigator.getGamepads = () => [window.pad]; });
        await t.start();
        // The page looks at the pad once a frame: a press lasts until it was seen.
        const button = (n, on) => t.page.evaluate(([n, on]) => new Promise(seen => { window.pad.buttons[n].pressed = on; requestAnimationFrame(() => requestAnimationFrame(seen)); }), [n, on]);
        const tap = async n => { await button(n, true); await t.wait(60); await button(n, false); await t.settle(); };
        await tap(12);
        t.is('pad up', await t.at(), 'home: Balance');
        await tap(0);
        t.has('pad cross', await t.at(), 'balance: Apply');
        // The browser sends the same press as a key and as a button, in either order.
        // Timed inside the page: from here a busy PC makes a second press or a hold of it.
        const both = padFirst => t.page.evaluate(async padFirst => {
            const wait = ms => new Promise(go => setTimeout(go, ms)), key = type => dispatchEvent(new KeyboardEvent(type, {key: 'ArrowDown'})), pad = on => { window.pad.buttons[13].pressed = on; };
            if (padFirst) { pad(true); await wait(40); key('keydown'); await wait(40); pad(false); await wait(20); key('keyup'); }
            else { key('keydown'); key('keyup'); pad(true); await wait(60); pad(false); }
        }, padFirst);
        await both(true);
        await t.wait(60);
        await t.settle();
        t.has('pad then key', await t.at(), 'balance: World Circuits');
        await t.wait(250);
        await both(false);
        await t.wait(60);
        await t.settle();
        t.has('key then pad', await t.at(), 'balance: Tickets');
        // Circle as a button and as the browser's step back.
        await button(1, true);
        await t.wait(40);
        await button(1, false);
        await t.page.evaluate(() => history.back());
        await t.wait(700);
        t.is('one step back', await t.at(), 'home: Balance');
        await t.page.keyboard.press('Enter');
        await t.wait(600);
        await t.page.evaluate(() => history.back());
        await t.wait(700);
        t.is('the browser goes back one screen', await t.at(), 'home: Balance');
        // A press during a transition is remembered, one only.
        await t.page.keyboard.press('Enter');
        await t.page.keyboard.press('ArrowDown');
        await t.page.keyboard.press('ArrowDown');
        await t.wait(900);
        t.has('one press remembered', await t.at(), 'balance: World Circuits');
        // Holding runs down the list, letting go stops it.
        await t.keys('Escape');
        await t.page.evaluate(() => openScreen('extras'));
        await t.wait(600);
        await button(13, true);
        await t.wait(1000);
        await button(13, false);
        const held = await t.at();
        await t.wait(400);
        t.is('stops', await t.at(), held);
        t.is('moved on', held.includes('Offline Mode'), false);
        // The stick, and a hold with the pad.
        await t.page.evaluate(() => { window.pad.axes[1] = -1; });
        await t.wait(60);
        await t.page.evaluate(() => { window.pad.axes[1] = 0; });
        await t.settle();
        t.is('stick', (await t.at()) !== held, true);
        await tap(1);
        await t.page.evaluate(() => { focusOn(targets()[0]); openScreen('import'); });
        await t.wait(600);
        await button(0, true);
        await t.wait(1050);
        await button(0, false);
        await t.page.waitForFunction(() => scr._name === 'home' && $('note').classList.contains('y'), null, {timeout: 6000});
        await t.wait(600);
        // Mouse: moving onto something selects it, a click on the bar sets it, the wheel scrolls.
        await t.to('Start GT7');
        await t.keys('Enter');
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('GT7 is starting'));
        await t.keys('Enter');
        t.is('on the start place', await t.at(), 'home: Start GT7');
        await t.page.evaluate(() => openScreen('custom'));
        await t.wait(700);
        const bar = await t.page.evaluate(() => { const r = scr.querySelectorAll('.bar')[1].getBoundingClientRect(); return [r.left, r.top + r.height / 2, r.width]; });
        await t.page.mouse.move(bar[0] - 60, bar[1]);
        await t.page.mouse.move(bar[0] - 40, bar[1]);
        await t.wait(80);
        t.has('mouse over', await t.at(), 'custom: Arcade races');
        await t.page.mouse.click(bar[0] + bar[2] - 1, bar[1]);
        t.is('click on the bar', await t.page.evaluate(() => own.rates.ArcadeSingle), 3);
        await t.saved();
        await t.page.evaluate(() => openScreen('extras'));
        await t.wait(700);
        await t.page.mouse.wheel(0, 300);
        await t.wait(100);
        t.is('wheel', await t.page.evaluate(() => scr.querySelector('.inner')._sy > 100), true);
        // Frames of a transition.
        const slow = await t.page.evaluate(() => new Promise(done => { const l = []; let last_ = performance.now(); goBack(); requestAnimationFrame(function f(t) { l.push(t - last_); last_ = t; if (l.length < 40) requestAnimationFrame(f); else done(Math.max(...l.slice(1))); }); }));
        console.log(`input: longest frame of going back ${slow.toFixed(1)} ms`);
        const keys = await t.page.context().newPage();
        await keys.goto(t.page.url() + 'keys');
        await keys.keyboard.press('Enter');
        t.has('key test page', await keys.textContent('#log'), 'keydown  key "Enter"');
        return t;
    },
    async states(b) {
        const t = await open(b, 'states', WIDE, '127.0.0.1');
        await t.start();
        // Every state shows at the upper right within about two seconds, on whatever screen.
        const see = async (set, text, mood) => {
            t.mock(set);
            const t0 = Date.now();
            try { await t.page.waitForFunction(x => $('state').textContent.includes(x) && $('state').lastChild.style.opacity !== '0', text, {timeout: 4000}); } catch (e) { t.fail(`state "${text}" does not show, it says "${await t.page.textContent('#state')}"`); return; }
            if (Date.now() - t0 > 2600) t.fail(`state "${text}" took ${Date.now() - t0} ms`);
            t.is('colour of ' + text, await t.page.evaluate(() => $('state').firstChild.className), mood);
        };
        const job = {id: 9, kind: 'backup', dry: false, uid: '1a2b3c4d', state: 'running', step: 1, steps: 2, percent: 40, name: 'Backing up the offline save', result: null, error: ''};
        for (const screen of ['home', 'extras', 'saves', 'track']) {
            await t.page.evaluate(n => { leave(scr); stack.length = 0; if (n !== 'home') stack.push({name: 'home', index: 0}); mount(n, n === 'track' ? [1, 3] : undefined); }, screen);
            await see({'status.gameRunning': 0, 'status.launch': {requests: 0, pid: 0, stage: '', failed: ''}}, 'Ready, GT7 is closed', 'good');
            await see({'status.launch.stage': 'launch request received'}, 'GT7 is starting', 'busy');
            await see({'status.gameRunning': 1, 'career.gameRunning': true, 'status.launch': {requests: 1, pid: 5, stage: 'saved patches applied', failed: ''}}, 'GT7 is running with your settings', 'good');
            if (screen === 'extras') t.has('says when it counts', await t.page.textContent('.scr .head'), 'after you close it');
            if (screen === 'saves') { t.is('dim', await t.page.evaluate(() => all(scr, '.btn.off').map(e => e.textContent)), ['Import online career', 'Back up now', 'Go back to the online save']); await t.check('running'); }
            if (screen === 'home') { await t.page.waitForFunction(() => scr.querySelector('.pav.off')); t.is('start is dim', await t.page.textContent('.pav.off em'), 'Start GT7'); await t.check('running'); }
            await see({'status.launch.failed': 'More wheel offsets could not be installed'}, 'not everything is on', 'bad');
            await see({'status.launch': {requests: 1, pid: 0, stage: '', failed: ''}}, 'GT7 is starting', 'busy');
            await t.page.evaluate(() => { unreportedAt -= 10000; });
            await see({}, 'GT7 is running unchanged', 'warn');
            await see({'status.launch.requests': 0}, 'GT7 is running, settings not known', 'warn');
            await see({'status.gameRunning': 0, 'career.gameRunning': false, 'career.auto.running': true}, 'Making a backup', 'busy');
            await see({'career.auto.running': false, 'career.job': job}, 'Working on the saves, 40 %', 'busy');
            if (screen === 'saves') t.is('dim while a job runs', await t.page.evaluate(() => all(scr, '.btn.off').length), 3);
            await see({'career.job': Object.assign({}, job, {state: 'done'}), 'status.gameRunning': -1}, 'Not known', 'warn');
            await see({'status.gameRunning': 0, 'status.engineRunning': false, 'status.engineActive': false}, 'Turned off', 'warn');
            await see({'status.engineActive': true}, 'Getting ready', 'warn');
            await see({'status.hook.problem': 'The launch hook is not in: kstuff does not answer. GT7 EE keeps trying'}, 'the launch hook is not in', 'bad');
            if (screen === 'home') t.is('why', await t.page.evaluate(() => INTRO.start()), ['Not ready', 'The launch hook is not in: kstuff does not answer. GT7 EE keeps trying.']);
            await see({'status.hook.problem': 'Setting up the home-screen icon went wrong. Restart the PS5'}, 'Restart the PS5', 'bad');
            // That one counts for whatever is started next, so also while GT7 runs.
            await see({'status.hook.problem': STUCK}, 'start nothing before', 'bad');
            await see({'status.hook.problem': '', 'status.engineRunning': true, 'status.gameRunning': 1, 'career.gameRunning': true, 'status.launch': {requests: 1, pid: 5, stage: 'saved patches applied', failed: ''}}, 'GT7 is running with your settings', 'good');
            await see({'status.hook.problem': STUCK, 'status.engineRunning': false}, 'start nothing before', 'bad');
            if (screen === 'home') t.is('why, with GT7', await t.page.evaluate(() => INTRO.start()), ['GT7 is running', STUCK + '.']);
            await see({'status.hook.problem': '', 'status.engineRunning': true, 'status.gameRunning': 0, 'career.gameRunning': false}, 'Ready', 'good');
        }
        t.offline = true;
        await see({drop: true}, 'No connection', 'bad');
        await t.check('no-connection');
        await see({drop: false}, 'Ready', 'good');
        return t;
    },
    async align(b) {
        // Every item of every screen by keys: the frame sits on it and it is in full view.
        const t = await open(b, 'align', WIDE, '127.0.0.1');
        t.mock({'status.config.patches': ['offline_mode', 'race_info_display'], 'status.config.units': 1, 'status.config.country': 3, 'status.freeCamera': {available: true, normalMultiplier: 6, fastMultiplier: 12, verticalMultiplier: 1}});
        await t.start();
        const player = more => ({'career.foreground': NEW_PLAYER.uid, 'career.users': [Object.assign({}, NEW_PLAYER, more)]}), refused = more => ({'career.users.0.sources': [Object.assign({}, ONLINE, more)]});
        const states = [[player({}), ['saves', 'next']], [Object.assign({'start.import_next': [NEW_PLAYER.uid]}, player({})), ['next']], [Object.assign({'start.new_career': [NEW_PLAYER.uid]}, player({sources: []})), ['next', 'saves']],
            [player({sources: [Object.assign({}, ONLINE, {missing: 'GARAGE'})]}), ['next']], [{'status.gameRunning': 1, 'career.gameRunning': true}, ['saves', 'import']], [{'start.last': REFUSED}, ['saves']], [{'start.last': REFUSED, 'start.anyway': '1a2b3c4d'}, ['saves']],
            [{'career.users.0.offline': UNREAD}, ['saves']], [{'career.users.0.offline': Object.assign({}, UNREAD, {unreadSeconds: 200}), 'career.users.0.backups': []}, ['saves', 'import']], [{'career.users.0.offline': DAMAGED, 'career.users.0.lastImport': 'x'}, ['saves', 'import']], [refused({missing: 'GARAGE'}), ['saves', 'import']], [refused({newer: 'GAMECTX'}), ['import']],
            [{'career.users.0.sources': [ONLINE, Object.assign({}, ONLINE, {key: 'kept', career: {cars: 1}})]}, ['saves', 'goback']], [refused({key: 'kept'}), ['goback', 'leave']], [refused({missing: 'GARAGE'}), ['goback']],
            [{'career.users.0.offline': LOST, 'career.users.0.expected': true}, ['saves']], [{'career.users.0.offline': LOST, 'career.users.0.restoring': '1a2b3c4d-PPSA01317-0'}, ['saves']], [{'career.users.0.restoring': '1a2b3c4d-PPSA01317-0'}, ['saves']], [{'status.gameRunning': 1, 'career.gameRunning': true}, ['goback', 'leave']]];
        const r = await t.page.evaluate(async ([frameSource, states]) => {
            const frame_ = new Function('return ' + frameSource)(), out = [];
            let count = 0;
            const still = document.createElement('style');
            still.textContent = '*{transition:none!important;animation:none!important}';
            document.head.appendChild(still);
            const settle = () => new Promise(go => requestAnimationFrame(() => requestAnimationFrame(go)));
            const check = async where => {
                await settle();
                let w = frame_();
                if (w) { await new Promise(go => setTimeout(go, 60)); w = frame_(); }
                count++;
                if (w) out.push(`${where} "${cur ? cur.textContent.slice(0, 30) : ''}": ${w}`);
            };
            const walk = async (where, list_, twice) => {
                for (let i = 0; i < 260; i++) await new Promise(go => (busy ? setTimeout(go, 5) : go()));
                await check(where);
                for (const d of list_) for (let before = null, n = targets().length; before !== cur && n--;) { before = cur; move(d); await check(where + ' ' + d); }
                // And straight to every single one, in both directions.
                const l = twice ? targets() : [];
                for (const e of l.concat(l.slice().reverse())) { focusOn(e); await check(where); }
            };
            const show = async (name, arg, keys, twice) => {
                closeDialog();
                scr.remove();
                stack.length = 0;
                if (name !== 'home') stack.push({name: 'home', index: 0});
                mount(name, arg);
                await new Promise(go => setTimeout(go, 230));
                await walk(name + (arg == null ? '' : ' ' + arg), keys, twice);
            };
            for (const n of ['home', 'saves', 'import', 'backups', 'transfer', 'balance', 'tickets', 'custom', 'hud', 'settings', 'flag', 'extras', 'help', 'guide', 'about', 'cleaner', 'report', 'world']) await show(n, undefined, n === 'hud' || n === 'flag' ? 'du' : 'dudr', true);
            for (let i = 0; i < 3; i++) { await show('region', i, 'dulr'); for (let k = 0; k < MAPS.regions[i].tracks.length; k++) await show('track', [i, k], 'rl'); }
            for (let id = 1; id <= 6; id++) await show('ticket', id, 'dud');
            // Save Data and the choice for the next start, in each state they have.
            for (const [set, screens] of states) {
                await fetch('/mock', {method: 'POST', body: JSON.stringify(Object.assign({reset: true}, set))});
                careerAt = startAt = 0;
                rescanAt = 1e12;
                await look(); // all of it is known before the walk
                for (const n of screens) await show(n, undefined, 'dudr', true);
                const ask = screens[0] === 'saves' && targets().filter(e => e.textContent === 'Start anyway once')[0];
                if (ask) { ask._go(); await new Promise(go => setTimeout(go, 250)); await walk('start anyway', 'rlr'); }
            }
            await fetch('/mock', {method: 'POST', body: '{"reset": true}'});
            await getCareer();
            // Dialogs: the long list, and one with several buttons.
            await show('settings', undefined, '');
            targets()[1]._go();
            await new Promise(go => setTimeout(go, 250));
            await walk('language list', 'dud');
            await show('backups', undefined, '');
            targets()[2]._go();
            await new Promise(go => setTimeout(go, 250));
            await walk('backup dialog', 'rlr');
            return {count, out: out.slice(0, 12), wrong: out.length};
        }, [frame.toString(), states]);
        r.out.forEach(x => t.fail(x));
        if (r.wrong > 12) t.fail(`${r.wrong} in all`);
        console.log(`align: ${r.count} places checked`);
        return t;
    },
    async changes(b) {
        // Lists that change under the selection, the window's size, keys that are held.
        const t = await open(b, 'changes', WIDE, '127.0.0.1');
        await t.start();
        const sits = async what => { await t.wait(60); await t.rest(); const w = await t.page.evaluate(frame); if (w) t.fail(`${what}: ${w} at ${await t.at()}`); };
        const reload = () => t.page.evaluate(async () => { await getCareer(); refresh(); });
        await t.page.evaluate(() => openScreen('backups'));
        await t.wait(600);
        await t.keys('PageDown', 'PageDown');
        const l = t.mock().career.users[0].backups, users_ = n => ({'career.users.0.backups': n});
        await sits('last backup');
        t.mock(users_(l.slice(0, 5)));
        await reload();
        await sits('list got shorter');
        await t.keys('ArrowUp', 'ArrowUp');
        const on = await t.at();
        t.mock(users_([Object.assign({}, l[0], {id: '1a2b3c4d-PPSA01317-new', date: '2026-12-23 23:59:00'})].concat(l.slice(0, 5))));
        await reload();
        await sits('a new one on top');
        t.is('still on the same backup', await t.at(), on);
        t.mock(users_([]));
        await reload();
        await sits('list is empty');
        await t.keys('Escape');
        t.mock({'career.users.0.lastImport': 'x', 'career.users.0.backups': l});
        await t.page.evaluate(() => openScreen('saves'));
        await t.wait(600);
        await reload();
        await t.to('Undo the import');
        t.mock({'career.users.0.lastImport': ''});
        await reload();
        await sits('the selected button went away');
        // While a screen comes in, its items rise into place: the frame is not seen before its item is there. On a slow machine too.
        // And with a browser that takes only real matrices.
        await t.page.evaluate(() => { const Real = DOMMatrix; window.DOMMatrix = class extends Real { constructor(x) { if (x === 'none') throw SyntaxError('none'); super(x); } }; });
        t.is('an item that is there already', await t.page.evaluate(() => { ring.classList.remove('y'); try { frameLands(scr); } catch (e) { return e.message; } return ring.classList.contains('y'); }), true);
        const slow = await t.page.context().newCDPSession(t.page);
        for (const rate of [1, 12]) {
            await slow.send('Emulation.setCPUThrottlingRate', {rate});
            for (const [n, arg] of [['import'], ['saves'], ['extras'], ['tickets'], ['track', [1, 3]]]) {
                const off = await t.page.evaluate(([n, arg]) => new Promise(done => {
                    scr.remove(); stack.length = 0; stack.push({name: 'home', index: 0}); mount('home');
                    setTimeout(() => {
                        openScreen(n, arg);
                        const t0 = performance.now();
                        let worst = 0, seen = 0; // the time the frame was first there
                        requestAnimationFrame(function look_() {
                            if (scr._name === n && cur && getComputedStyle(ring).opacity > .1) { seen = seen || performance.now(); worst = Math.max(worst, Math.abs(cur.getBoundingClientRect().top - 7 - ring.children[0].getBoundingClientRect().top)); }
                            if (performance.now() - (seen || t0) < (seen ? 500 : 9000)) requestAnimationFrame(look_); else done([Math.round(worst), seen > 0]);
                        });
                    }, 700);
                }), [n, arg]);
                if (off[0] > 2 || !off[1]) t.fail(`opening ${n}, ${rate} times slower: the frame is ${off[0]} off its item${off[1] ? '' : ', never seen'}`);
            }
        }
        await slow.send('Emulation.setCPUThrottlingRate', {rate: 1});
        // The window changes its size, and becomes narrow and wide again.
        for (const [w, h] of [[1366, 640], [1920, 1080], [1000, 620], [600, 900], [1540, 700], [2560, 1080], [1920, 1080]]) { await t.page.setViewportSize({width: w, height: h}); await sits(`window ${w} x ${h}`); }
        // The stage follows the window's shape from 16:9 to 2.2:1, with bars beyond that.
        for (const [w, h, wide] of [[1600, 900, 1600], [1800, 900, 1800], [1540, 700, 1540], [2100, 700, 1540], [1200, 900, 1200]]) {
            await t.page.setViewportSize({width: w, height: h});
            await t.wait(150);
            t.is(`stage in ${w} x ${h}`, await t.page.evaluate(() => Math.round(stage.getBoundingClientRect().width)), wide);
        }
        await t.page.setViewportSize({width: 1920, height: 1080});
        await sits('and back');
        // A held key: before every step the frame has reached the item before it.
        await t.page.evaluate(() => { stack.length = 0; stack.push({name: 'home', index: 0}); scr.remove(); mount('flag'); });
        await t.wait(600);
        await t.page.evaluate(() => { window.late = []; window.realAct = act; act = a => { if (repeats > 2) window.late.push(frame_distance()); realAct(a); }; window.frame_distance = () => { const a = ring.children[0].getBoundingClientRect(), c = cur.getBoundingClientRect(); return Math.round(Math.abs(a.top - c.top + 7)); }; });
        await t.keys('ArrowDown');
        await t.down('ArrowDown');
        await t.wait(2200);
        await t.up('ArrowDown');
        const late = await t.page.evaluate(() => window.late);
        if (late.length < 8 || late.filter(x => x > 25).length > 1) t.fail('the frame is behind while a key is held: ' + late);
        await sits('after holding');
        // The key goes up outside the window: nothing keeps running.
        await t.down('ArrowUp');
        await t.wait(700);
        if (t.pad) t.pad.away('up');
        await t.page.evaluate(() => dispatchEvent(new Event('blur')));
        const there = await t.at();
        await t.wait(500);
        t.is('stops with the window', await t.at(), there);
        await t.up('ArrowUp');
        await t.keys('ArrowDown');
        await sits('and goes on');
        return t;
    },
    async fuzz(b) { return fuzz(b, 'fuzz', WIDE, Number(process.env.SEED || 1)); },
    async fuzzsmall(b) { return fuzz(b, 'fuzzsmall', {viewport: {width: 1366, height: 640}}, Number(process.env.SEED || 1) + 1000); },
    async players(b) {
        // Save Data is about the one who plays now, until somebody else is chosen there.
        const t = await open(b, 'players', WIDE, '127.0.0.1'), title = () => t.page.evaluate(() => scr.querySelector('.side .row').textContent), again = async () => { await t.page.evaluate(async () => { await getCareer(); refresh(); }); await t.settle(); };
        const two = Object.assign({}, NEW_PLAYER, {offline: THERE});
        t.mock({'career.users.1': two, 'career.foreground': two.uid});
        await t.start();
        await t.keys('Enter');
        t.is('the one who plays', await title(), 'PlayerPlaying nowplayer_two');
        t.is('and the item that works', await t.at(), 'saves: Import online career');
        await t.to('Player');
        await t.keys('ArrowRight');
        t.is('another one', await title(), 'Playerplayer_two is playing nowplayer_one');
        await t.check('another');
        await t.to('Backups');
        await t.keys('Enter');
        t.has('stays below', await t.page.textContent('.scr h1'), 'Backups of player_one');
        await t.keys('Escape');
        t.has('and on the way back', await title(), 'player_one');
        await t.keys('Escape', 'Enter');
        t.is('not the next time', await title(), 'PlayerPlaying nowplayer_two');
        // Somebody else signs in at the PS5 while the page is open.
        t.mock({'career.foreground': '1a2b3c4d'});
        await again();
        t.is('changed at the PS5', await title(), 'PlayerPlaying nowplayer_one');
        // Nothing to import and nothing to back up: neither is the first thing.
        t.mock({'career.users.1': Object.assign({}, NEW_PLAYER, {sources: [], uid: '5e6f7a8b'}), 'career.foreground': '5e6f7a8b', 'status.config.career_check': 0});
        await t.page.evaluate(() => getStart());
        await again();
        await t.keys('Escape', 'Enter');
        t.is('both are dim', await t.page.evaluate(() => all(scr, '.btn.off').map(e => e.textContent)), ['Import online career', 'Back up now']);
        t.is('first what can be used', await t.at(), 'saves: Backups');
        // Without saves of GT7: the others are shown, and it says so.
        t.mock({'career.foreground': '0badcafe'});
        await again();
        t.is('somebody without saves', await title(), 'PlayerNot playing nowplayer_one');
        await t.keys('Escape');
        t.has('at home, too', await t.page.textContent('.intro'), 'The player at the PS5 has no saves of GT7 yet. Here are those of player_one.');
        t.mock({'career.foreground': ''});
        await again();
        await t.keys('Enter');
        t.is('not known', await title(), 'Playerplayer_one');
        // An online save that a look into the game has left empty is no career to import; the copy from before is.
        const empty = Object.assign({}, ONLINE, {career: {cars: 0, playSeconds: 0, earned: 0, spent: 0, drivenKm: 0}}), copy = Object.assign({}, ONLINE, {key: 'kept'});
        t.mock({'career.users.0.sources': [empty, copy]});
        await again();
        t.has('the copy', await t.page.textContent('.career.a'), '312 cars');
        t.mock({'career.users.0.sources': [empty]});
        await again();
        await t.keys('Escape', 'Enter');
        t.is('not first', await t.at(), 'saves: Back up now');
        await t.to('Import online career');
        await t.keys('Enter');
        t.has('empty', await t.page.evaluate(() => dlg.textContent), 'an empty career: no cars and no credits earned');
        await t.keys('Enter', 'Escape');
        t.is('home does not offer it', /Online career found/.test(await t.page.textContent('.intro')), false);
        return t;
    },
    async controller(b) {
        // The controller in the PS5's browser. Cross is a click where the cursor rests.
        const t = await open({browser: b.browser, ps5: true}, 'controller', WIDE, '127.0.0.1'), {down, up, tap} = t.pad, page = t.page;
        const place = text => page.evaluate(x => { const r = targets().filter(e => e.textContent.includes(x))[0].getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; }, text);
        const stick = async (x, y) => { await page.mouse.move(x, y, {steps: 5}); await t.wait(60); };
        // Hidden: an empty picture for the PS5's browser, "none" for the others.
        const pointer = () => page.evaluate(() => getComputedStyle(cur || document.body).cursor.replace(/^url\("data:image\/png[^)]*\), none$/, 'none')), press = async (n, ms) => { await tap(n, ms); await t.settle(); };
        const go = async (name, arg) => { await page.evaluate(([n, a]) => { scr.remove(); stack.length = 0; stack.push({name: 'home', index: 0}); mount(n, a); }, [name, arg]); await t.wait(400); };
        await t.start();
        const history = await page.evaluate(() => window.history.length);
        const fills = () => page.evaluate(() => { const r = stage.getBoundingClientRect(); return [r.left, r.top, r.width, r.height].map(Math.round); });
        t.is('the whole window', await fills(), [0, 0, 1540, 700]);
        t.is('the frame leads from the start', await pointer(), 'none');
        t.is('the picture is empty', await page.evaluate(async () => {
            const picture = new Image(), g = document.createElement('canvas').getContext('2d');
            picture.src = /url\("([^"]+)"/.exec(getComputedStyle(cur).cursor)[1];
            await picture.decode();
            g.drawImage(picture, 0, 0);
            return [picture.width, picture.height, g.getImageData(0, 0, 16, 16).data.every(x => x < 8)]; // this browser adds a little noise
        }), [16, 16, true]);
        t.has('the way out is named', await page.textContent('#keys'), 'Leave');
        await press('cross');
        t.is('Cross opens the place in front', await t.at(), 'saves: Import online career');
        await press('circle');
        await press('up');
        await press('cross');
        // A press of a normal length is one step, though the browser reports it three times.
        await press('down', 130);
        t.has('one step', await t.at(), 'balance: World Circuits');
        // The stick moves the cursor onto another item, the D-pad takes the lead again: the cursor is where it was, Cross means the frame.
        await stick(...await place('Custom and arcade races'));
        t.has('the cursor selects', await t.at(), 'balance: Custom and arcade races');
        t.is('and shows', await pointer(), 'pointer');
        await press('up');
        await press('up');
        t.is('hidden again', await pointer(), 'none');
        await press('cross');
        t.has('the frame, not the cursor', await t.at(), 'world: AMERICAS');
        await press('circle');
        t.has('back', await t.at(), 'balance: World Circuits');
        // The cursor leads: Cross means what is under it, and nothing where nothing is.
        await stick(...await place('Tickets'));
        await press('cross');
        t.has('under the cursor', await t.at(), 'tickets: ');
        await press('circle');
        await stick(1000, 600);
        await stick(1000, 630);
        const there = await t.at();
        await press('cross');
        t.is('nothing there', await t.at(), there);
        // A page that changes under a cursor at rest is not the stick.
        await press('up');
        const above = await t.at();
        await page.mouse.move(1001, 631);
        t.is('a jitter is not the stick', [await pointer(), await t.at()], ['none', above]);
        // Holding, with the cursor on something else.
        await go('import');
        await stick(...await place('Take it from'));
        await press('up');
        await press('cross');
        t.is('short: not yet', [await t.at(), t.mock().career.job], ['import: Press again to confirm', null]);
        await t.wait(3200);
        await down('cross');
        await t.wait(600);
        t.is('it fills', await page.evaluate(() => !!holding), true);
        await up('cross');
        await t.wait(600);
        t.is('let go too soon', t.mock().career.job, null);
        // Twice in a hurry: the second press falls on the screen that opens. It must not hold what is never let go.
        await go('saves');
        await tap('cross', 40);
        await tap('cross', 40);
        await t.wait(1600);
        t.is('nobody held it', [await t.at(), t.mock().career.job], ['import: Hold to import', null]);
        await down('cross');
        await t.wait(1100);
        await up('cross');
        await page.waitForFunction(() => scr._name === 'home' && $('note').classList.contains('y'), null, {timeout: 9000});
        t.is('imported', t.mock().career.job.kind, 'move');
        // The D-pad held in a long list: calm at first, then faster, and it ends with the button.
        await go('flag');
        await page.evaluate(() => { window.steps = []; const real = move; move = d => { window.steps.push(performance.now()); real(d); }; });
        await down('down');
        await t.wait(3000);
        await up('down');
        const ran = await page.evaluate(() => window.steps), gaps = ran.slice(1).map((x, i) => x - ran[i]);
        console.log(`controller: ${ran.length} rows in 3 s`);
        if (gaps[0] < 340 || Math.min(...gaps) < 70 || gaps.slice(1, 7).some(x => x < 100 || x > 190) || ran.length < 22 || ran.length > 31) t.fail('held D-pad: ' + gaps.map(Math.round));
        await t.wait(500);
        t.is('it stops', await page.evaluate(() => window.steps.length), ran.length);
        await down('up');
        await t.wait(700);
        t.pad.away('up');
        await t.wait(1300);
        const lost = await page.evaluate(() => window.steps.length);
        await t.wait(500);
        t.is('a button that never came up does not run on', await page.evaluate(() => window.steps.length), lost);
        await up('up');
        // The other buttons: the page takes one only where it has a meaning, the rest is the browser's.
        await go('flag');
        t.did.length = 0;
        await press('r1');
        t.is('R1', await page.evaluate(() => targets().indexOf(cur)), 6);
        await press('l1');
        await t.wait(150);
        t.is('L1 is no step back', [await page.evaluate(() => targets().indexOf(cur)), await page.evaluate(() => scr._name), t.did], [0, 'flag', []]);
        await go('track', [1, 3]);
        await press('r1');
        t.is('R1 on the cards', await page.evaluate(() => targets().indexOf(cur)), 5);
        await press('up');
        await press('triangle');
        t.is('Triangle', [await page.evaluate(() => Object.keys(own.events).length), t.did], [0, []]);
        await go('balance');
        await press('square');
        t.has('Square', await page.textContent('#info'), 'GT7 is tuned towards');
        await press('square');
        t.is('and away', await page.evaluate(() => !info), true);
        for (const n of ['options', 'l2', 'r2', 'l3', 'r3']) await press(n);
        t.is("the browser's own", t.did, ['F3', 'F7', 'F8', 'F9', 'F10']);
        // Triangle never loads the page again: with nothing to put back it does nothing, on every screen, in a dialog and while the screen changes.
        t.did.length = 0;
        const triangle = async what => {
            const was = await t.at();
            await press('triangle');
            t.is('Triangle, ' + what, [await t.at(), t.did, await page.evaluate(() => /M8 2l6/.test($('keys').innerHTML))], [was, [], false]);
        };
        for (const name of ['balance', 'extras', 'saves', 'help', 'flag']) { await go(name); await triangle(name); }
        await page.evaluate(() => dialog('Title', 'Text', [['Close', closeDialog]]));
        await t.wait(300);
        await triangle('in a dialog');
        await page.evaluate(() => { closeDialog(); note('A message'); });
        await t.wait(400);
        await triangle('beside a message');
        await go('balance');
        await page.evaluate(() => { window.presses = 0; const real = act; act = a => { if (a === 'tri') window.presses++; real(a); }; openScreen('custom'); });
        await tap('triangle', 30);
        await t.wait(600);
        t.is('Triangle while the screen changes', [await page.evaluate(() => [scr._name, window.presses, !!cur._reset]), t.did], [['custom', 1, true], []]);
        // The right stick is a wheel: it moves the list with the frame, and the frame stays in sight.
        await go('extras');
        await page.mouse.wheel(0, 330);
        await t.wait(400);
        const at = await t.at();
        t.is('the frame came along', [at === 'extras: Offline Mode', await page.evaluate(frame)], [false, '']);
        await press('down');
        t.is('and goes on from there', [await t.at() === at, await page.evaluate(frame)], [false, '']);
        // Zoomed in, the page keeps the look that is made for the controller.
        await page.setViewportSize({width: 880, height: 400});
        await t.wait(300);
        t.is('zoom', await page.evaluate(() => phone), false);
        await page.setViewportSize(PS5.viewport);
        // Leaving. One Circle too many on the way home does not.
        await t.wait(300);
        t.did.length = 0;
        await tap('circle', 40);
        await tap('circle', 40);
        await t.wait(500);
        t.is('at home', [await t.at(), t.did], ['home: Save Data', []]);
        t.is('no history of its own, or the browser refuses to close the page', await page.evaluate(() => history.length), history);
        await press('l1');
        await t.wait(150);
        t.is('L1 at home goes nowhere', await t.at(), 'home: Save Data');
        t.did.length = 0;
        await page.evaluate(() => config({speed: 1}));
        await press('circle');
        await t.becomes('Circle closes the page', () => t.did.slice().sort(), ['Escape', 'close']);
        t.is('saved before', t.mock().status.config.speed, 1);
        await page.waitForFunction(() => dlg && dlg.textContent.includes('choose Close Card'), null, {timeout: 4000});
        await t.check('did-not-close');
        await press('cross');
        return t;
    },
    async forms(b) {
        // tests/form_cases.txt: the page encodes as written there, and the mock takes what the payload takes. The same file goes through the payload's code in test_saves.c and test_http.py.
        const t = await open(b, 'forms', WIDE, 'localhost');
        await t.start();
        const cases = fs.readFileSync(path.join(__dirname, 'form_cases.txt'), 'utf8').split(/\r?\n/).filter(l => l && l[0] !== '#').map(l => l.split(' | '));
        t.is('cases', cases.length > 70 && cases.every(c => c.length === 4 && /^(yes|no)$/.test(c[1])), true);
        for (const [route, known, body, fields] of cases) {
            if (fields !== '-') t.is('the page sends', await t.page.evaluate(o => form(o), JSON.parse(fields)), body);
            t.mock({reset: true});
            t.mock({'status.config.patches': ['free_photo_camera']});
            const code = await t.page.evaluate(async ([route, body]) => {
                const at = '/api/' + route, headers = {'X-GT7-Token': D.status.token}, up = route === 'career/upload';
                const r = await fetch(up || route === 'career/download' ? at + '?' + body : at, route === 'career/download' ? {} : {method: 'POST', headers, body: up ? 'x' : body});
                await r.text();
                return r.status;
            }, [route, body]);
            t.is(`${route} ${body}`, code !== (route === 'career/download' ? 404 : 400), known === 'yes');
        }
        // An added file, imported by the buttons.
        t.mock({reset: true});
        t.mock({'career.users.0.sources.1.newer': ''});
        await t.start();
        await t.page.evaluate(() => { sourceAt = '1a2b3c4d mine:old_copy'; openScreen('import'); });
        await t.settle();
        await t.wait(300);
        t.is('ready', await t.at(), 'import: Hold to import');
        await t.hold('Enter');
        await t.page.waitForFunction(() => scr._name === 'home' && $('note').classList.contains('y') || dlg, null, {timeout: 15000});
        t.has('imported', await t.page.evaluate(() => dlg ? dlg.textContent : $('note').textContent), 'Done. Your online career is in the offline game now.');
        t.is('the career of the file', t.mock().career.users[0].offline.career.cars, 290);
        // A file belongs to the player who was chosen when it was added, and is offered to nobody else.
        const TWO = [Object.assign({}, NEW_PLAYER, {uid: '1a2b3c4d', name: 'player_one', offline: Object.assign({}, THERE, {career: Object.assign({}, THERE.career, {cars: 249})}), sources: []}),
            Object.assign({}, NEW_PLAYER, {offline: THERE, sources: []})], SMALL = Object.assign({}, ONLINE, {career: {cars: 9, playSeconds: 3600, earned: 73750, spent: 1, drivenKm: 9}});
        const sources = i => t.mock().career.users[i].sources.map(x => x.key), words = () => t.page.evaluate(() => scr.textContent), warned = () => t.page.evaluate(() => (scr.querySelector('.under b') || {}).textContent || '');
        const show = async (screen, player) => {
            await t.page.evaluate(async ([screen, player]) => { await getCareer(); stack.length = 0; if (screen !== 'home') stack.push({name: 'home', index: 0}); scr.remove(); userAt = player; sourceAt = ''; mount(screen); }, [screen, player]);
            await t.settle();
            await t.wait(300);
        };
        t.mock({'career.users': TWO});
        await show('transfer', NEW_PLAYER.uid);
        await t.page.evaluate(() => upload(new File(['x'], 'sdimg_sce_sdmemory'), saveUser()));
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('The file is on the PS5'), null, {timeout: 15000});
        t.has('for whom', await t.page.evaluate(() => dlg.textContent), 'for player_two.');
        await t.keys('Enter');
        t.is('whose file', [sources(0), sources(1)], [[], ['mine:sdimg_sce_sdmemory']]);
        await t.page.waitForFunction(() => scr.querySelectorAll('.row').length === 3, null, {timeout: 15000});
        await t.check('added');
        if (!b.ps5) t.has('whom it is for', await words(), 'Add an online save for player_two');
        await show('transfer', '1a2b3c4d');
        t.is('not on the list of the other', await t.page.evaluate(() => scr.querySelectorAll('.row').length), 2);
        t.mock({'career.users.1.sources': [Object.assign({}, SMALL, {key: 'mine:sdimg_sce_sdmemory'})]});
        await show('saves', '1a2b3c4d');
        t.is('not offered to the other', [(await words()).includes('9 cars, '), await t.page.evaluate(() => sourcesOf(saveUser()).length + '' + bestSource(saveUser()))], [false, '0undefined']);
        await show('import', '1a2b3c4d');
        t.has('nothing to import', await words(), 'No online career found');
        await show('import', NEW_PLAYER.uid);
        t.has('what it does', await words(), 'player_two: 14 cars become 9 cars\nFrom: File sdimg_sce_sdmemory\nNew: 9 cars, 1 hour');
        t.is('fewer cars', await warned(), 'You would have 5 cars fewer than now.');
        await t.check('import-fewer');
        // Removed for this player only.
        await show('transfer', NEW_PLAYER.uid);
        await t.to('sdimg_sce_sdmemory');
        await t.keys('Enter');
        await t.hold('Enter');
        await t.becomes('removed', () => sources(1), []);
        // A file without a player: everybody sees it, and it has to be chosen, by each player anew.
        const HAND = Object.assign({}, SMALL, {key: 'add:by_hand'}), choice_ = () => t.page.evaluate(() => [scr.querySelector('.under').textContent.includes('9 cars'), scr.querySelector('.btn').classList.contains('off')]);
        t.mock({'career.users.0.sources': [HAND], 'career.users.1.sources': [HAND]});
        await show('saves', '1a2b3c4d');
        t.is('not taken by itself', await t.page.evaluate(() => [scr.querySelector('.card').textContent.includes('None found'), bestSource(saveUser()) || null]), [true, null]);
        await t.to('Import online career');
        await t.keys('Enter');
        t.is('nothing chosen', await choice_(), [false, true]);
        await t.check('import-choose');
        await t.to('Take it from');
        await t.keys('ArrowRight');
        await t.wait(500);
        t.has('chosen', await words(), 'player_one: 249 cars become 9 cars\nFrom: File by_hand, without a player');
        t.is('far fewer', [await warned(), await choice_()], ['You would have 240 cars fewer than now.', [true, false]]);
        t.has('the frame stays', await t.at(), 'import: Take it from');
        await t.check('import-by-hand');
        await t.page.evaluate(id => { userAt = id; redraw(); }, NEW_PLAYER.uid);
        await t.wait(500);
        t.is('not the choice of the other', await choice_(), [false, true]);
        // With an online save there as well, that one is it. A few cars fewer is no warning.
        t.mock({'career.users.0.sources': [HAND, Object.assign({}, ONLINE, {career: Object.assign({}, ONLINE.career, {cars: 240})})]});
        await show('import', '1a2b3c4d');
        t.has('this PS5', await words(), 'player_one: 249 cars become 240 cars\nFrom: This PS5');
        t.is('no warning', await warned(), '');
        t.mock({'career.users.0.sources': [HAND, Object.assign({}, SMALL, {key: 'mine:' + 'Sdimg_sce_memory'.repeat(4)})]});
        await show('import', '1a2b3c4d');
        t.has('the own file by itself', await words(), 'From: File Sdimg_sce_memorySdimg');
        await t.check('import-long-name');
        // One backup, to a PC.
        t.mock({reset: true});
        await show('home', '');
        const got = t.page.waitForEvent('download', {timeout: 10000}).then(d => d.suggestedFilename(), e => 'nothing: ' + e.message.split('\n')[0]);
        await t.page.evaluate(() => { location.href = '/api/career/download?' + form({id: saveUser().backups[1].id, file: 'sdimg_gt7offline'}); });
        t.is('download', await got, 'sdimg_gt7offline');
        return t;
    },
    async phone(b) {
        const t = await open(b, 'phone', PHONE, 'localhost');
        await t.start();
        const tap = async text => { const home = t.page.locator('.pav', {hasText: text}).locator('.ic'); if (await home.count()) await home.tap(); else await t.page.locator((await t.page.$('.dlg.in') ? '.dlg.in' : '.scr') + ' .f', {hasText: text}).first().tap(); await t.settle(); await t.wait(250); };
        const back = async () => { await t.page.tap('#back'); await t.settle(); await t.wait(250); };
        await t.check('home');
        await tap('Save Data');
        await t.check('saves');
        await tap('Phone or PC');
        await t.check('transfer');
        await t.page.evaluate(() => upload({name: 'movie.mkv', size: 6e8}, saveUser()));
        t.has('too large', await t.page.evaluate(() => dlg.textContent), 'It is too large');
        await tap('Close');
        await t.page.evaluate(() => upload(new File(['x'], 'sdimg copy.bin'), saveUser()));
        await t.page.waitForFunction(() => dlg && dlg.textContent.includes('The file is on the PS5'));
        await tap('Close');
        await t.page.waitForFunction(() => scr.textContent.includes('sdimg_copy.bin'), null, {timeout: 15000});
        await back();
        await tap('Backups');
        await t.check('backups');
        await tap('Made by you');
        await t.check('backup');
        await tap('Cancel');
        await back();
        await tap('Import online career');
        await t.check('import');
        const box_ = await t.page.locator('.btn', {hasText: 'Hold to import'}).boundingBox();
        const touch = await t.page.context().newCDPSession(t.page), point = [{x: box_.x + 60, y: box_.y + 20}];
        await touch.send('Input.dispatchTouchEvent', {type: 'touchStart', touchPoints: point});
        await t.wait(1000);
        await touch.send('Input.dispatchTouchEvent', {type: 'touchEnd', touchPoints: []});
        await t.page.waitForFunction(() => scr._name === 'home' && $('note').classList.contains('y'), null, {timeout: 6000});
        await t.wait(600);
        await t.check('import-done');
        t.has('home', await t.at(), 'home: ');
        await tap('Balance');
        await t.check('balance');
        await t.page.tap('.i');
        await t.wait(300);
        await t.check('explanation');
        await tap('Close');
        await tap('World Circuits');
        await t.check('world');
        await tap('Europe'.toUpperCase());
        await t.check('europe');
        await tap('Nürburgring');
        await t.check('track');
        const id = await t.page.evaluate(() => MAPS.regions[1].tracks.filter(x => x[0] === 'Nürburgring')[0].races[0].id);
        await t.page.locator('.race .step').nth(1).tap();
        await t.saved();
        t.is('step', Object.keys(t.mock().own.events), [String(id)]);
        await back();
        await back();
        await back();
        await tap('Tickets');
        await t.check('tickets');
        await tap('6-Star');
        await t.check('ticket');
        await back();
        await back();
        await tap('Custom and arcade');
        await t.check('custom');
        await back();
        await back();
        for (const name of ['Race Display', 'Game Settings', 'Extras', 'Help']) { await tap(name); if (name === 'Race Display') { await tap('Choose what is shown'); await t.page.waitForFunction(() => D.hud && !scr.querySelector('.row.off')); } await t.check(name.toLowerCase().replace(' ', '-')); if (name === 'Game Settings') { await tap('Flag'); await t.check('flag'); await tap('Austria'); await t.saved(); t.is('flag', t.mock().status.config.country, 1); } if (name !== 'Help') await back(); }
        await tap('File cleaner');
        await t.check('cleaner');
        await back();
        await tap('Report a problem');
        await t.page.waitForFunction(() => scr._name === 'report' && scr.querySelector('textarea').value.length > 100);
        await t.check('report');
        await t.page.evaluate(() => { document.addEventListener('copy', () => { window.copied = document.activeElement.value; }); });
        await tap('Copy report');
        t.is('copied', await t.page.evaluate(() => window.copied === scr.querySelector('textarea').value), true);
        await back();
        await tap('How it works');
        await t.check('guide');
        t.has('the online career', await t.page.textContent('.scr'), 'the career in the online save stays as it is');
        await back();
        await back();
        t.mock({'start.last': REFUSED, 'career.users.0.offline': DAMAGED});
        await t.page.evaluate(async () => { await getCareer(); await getStart(); refresh(); });
        await t.check('home-refused');
        await tap('Save Data');
        await t.check('damaged');
        await tap('Start anyway once');
        await t.check('start-anyway');
        await tap('Cancel');
        t.mock({'career.users': [NEW_PLAYER], 'career.foreground': NEW_PLAYER.uid, 'start.last': last('new_career')});
        await t.page.evaluate(async () => { await getCareer(); await getStart(); refresh(); });
        await tap('At the next start');
        await t.check('next');
        await tap('New career');
        await t.becomes('new career', () => t.mock().start.new_career, [NEW_PLAYER.uid]);
        await back();
        await back();
        // The offline save is gone, and a backup that holds more than one save.
        t.mock({reset: true});
        t.mock({'career.users.0.offline': LOST, 'career.users.0.expected': true, 'career.users.0.backups': t.mock().career.users[0].backups.slice(0, 2),
            'career.users.0.backups.0.files': ['sdimg_gt7offline', 'sdimg_sce_sdmemory', 'sdimg_sce_bu_sce_sdmemory'].map(name => ({name, size: 5e7}))});
        await t.start();
        await tap('Save Data');
        await t.check('gone');
        await tap('Go on without it');
        await t.check('go-on');
        await tap('Cancel');
        await tap('Backups');
        await tap('Automatic');
        await t.check('backup-all');
        await tap('Download');
        t.is('downloads', await t.page.evaluate(() => all(dlg, '.btn').map(e => e.textContent)), ['Offline career', 'Online save', "The PS5's own copy of the online save", 'Cancel']);
        await t.check('downloads');
        await tap('Cancel');
        await tap('Automatic');
        const [file] = await Promise.all([t.page.waitForEvent('download'), tap('Download').then(() => tap('Online save'))]);
        t.is('the file', file.suggestedFilename(), 'sdimg_sce_sdmemory');
        t.mock({'career.users.0.restoring': '1a2b3c4d-PPSA01317-0'});
        await back();
        await t.page.evaluate(async () => { await getCareer(); refresh(); });
        await t.check('waits');
        await tap('Finish the restore');
        await t.check('step');
        await tap('Later');
        t.mock({reset: true});
        await t.start();
        await tap('Help');
        t.mock({cleanOpen: true});
        await tap('File cleaner');
        await t.page.waitForFunction(() => scr.textContent.includes('One minute, no PC'));
        await tap('Clean the files on this PS5');
        await t.page.waitForFunction(() => scr.textContent.includes('Close GT7 now'));
        await t.check('clean-here');
        await back();
        await tap('How it works');
        // Turning the window wide shows the other layout on the same screen.
        await t.page.setViewportSize({width: 1600, height: 900});
        await t.wait(300);
        t.is('wide', await t.page.evaluate(() => [phone, scr._name]), [false, 'guide']);
        return t;
    },
};

(async () => {
    const names = args.length ? args : Object.keys(PARTS).concat(Object.keys(PARTS).filter(n => !['input', 'controller', 'phone', 'fuzzsmall'].includes(n)).map(n => n + '@ps5')), began = Date.now();
    const browser = await chromium.launch({executablePath: process.env.BROWSER, headless: true});
    // Not all at once: a press that takes too long on a busy PC becomes a hold.
    const line = names.slice(), next = async () => {
        const n = line.shift();
        if (!n) return;
        const t0 = Date.now();
        try { const [part, ps5] = n.split('@'), t = await PARTS[part]({browser, ps5: !!ps5}); await t.close(); console.log(`${n}: ${((Date.now() - t0) / 1000).toFixed(0)} s`); } catch (e) { failures++; console.log(`FAIL ${n} stopped: ${e.cause || ''} ${e.message.split('\n').slice(0, 3).join(' ')} ${(e.stack.match(/test_page\.js:\d+/g) || []).slice(-3).join(' ')}`); }
        await next();
    };
    await Promise.all(Array.from({length: 16}, next));
    await browser.close();
    console.log(failures ? `${failures} failures` : `page tests passed in ${((Date.now() - began) / 1000).toFixed(0)} s`);
    process.exit(failures ? 1 : 0);
})();
