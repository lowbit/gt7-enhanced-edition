// SPDX-License-Identifier: GPL-3.0-only
// Race Display: a drawn race screen next to the switches. The part in focus is lit, a part that is off fades out.
const T = (x, y, size, s, end) => `<text x="${x}" y="${y}" font-size="${size}"${end ? ` text-anchor="${end}"` : ''}>${s}</text>`;
const lineOf = d => `<path d="${d}"/>`, solid = (x, y, w, h, o) => `<rect class="so" x="${x}" y="${y}" width="${w}" height="${h}" opacity="${o || 1}"/>`;
const lamp = (x, y, s) => `<circle cx="${x + 9}" cy="${y + 9}" r="9"/>${T(x + 9, y + 12, 8, s, 'middle')}`;
const gauge = (x, y, r, a, b, s) => { // an arc from a to b degrees, clockwise from the top, with a needle
    const p = (d, q) => `${(x + q * Math.sin(d * Math.PI / 180)).toFixed(1)} ${(y - q * Math.cos(d * Math.PI / 180)).toFixed(1)}`;
    return lineOf(`M${p(a, r)}A${r} ${r} 0 ${b - a > 180 ? 1 : 0} 1 ${p(b, r)}M${x} ${y}L${p(a + (b - a) * .4, r * .8)}`) + (s ? T(x, y + r * .62, r > 40 ? 13 : 9, s, 'middle') : '');
};
const NAMES = ['A. Bauer', 'M. Rossi', 'J. Novak', 'S. Lind', 'T. Moreau', 'You', 'K. Sato', 'P. Silva'];

/* Every switch: identifiers of the payload (parts of one thing go together), name, what it shows, place [x, y, w, h] on a screen of 1000 x 562, drawing.
   The places follow the game's own screen; the ones nobody could look at yet are listed in the project's notes. */
const HUD_GROUPS = [
    ['Top and sides', '', [
        [['position_lap_counter'], 'Position and lap', 'Your place, the number of cars and the lap', [16, 18, 178, 46], solid(20, 22, 38, 38, .35) + T(39, 48, 20, '6', 'middle') + T(68, 34, 10, 'POSITION') + T(68, 54, 17, '/ 12') + T(154, 34, 10, 'LAP') + T(154, 54, 17, '1/2')],
        [['leaderboard'], 'Leaderboard', 'All drivers in order, with the gaps between them', [16, 86, 150, 174], NAMES.map((n, i) => solid(20, 90 + i * 21, 142, 18, i === 5 ? .5 : .16) + T(30, 103 + i * 21, 11, i + 1, 'middle') + T(46, 103 + i * 21, 11, n)).join('')],
        [['current_lap_time_2'], 'Lap time in the middle', 'The time of the lap you are driving, at the top', [434, 122, 132, 26], solid(440, 126, 120, 18, .22) + T(500, 141, 17, '1:39.633', 'middle')],
        [['sector_time'], 'Sector time', 'How much faster or slower you were in the last part of the track', [454, 152, 92, 22], T(500, 168, 14, '- 0.214', 'middle')],
        [['race_information_block'], 'Race messages', 'Notices in the race, for example low fuel or a pit stop', [366, 184, 268, 40], solid(370, 188, 260, 32, .2) + T(500, 209, 14, 'Fuel is running low', 'middle')],
        [['times_block'], 'Times in the messages', 'The times shown together with a message', [414, 228, 172, 26], T(500, 246, 14, 'Pit stop 0:24.8', 'middle')],
        [['track_map'], 'Track map', 'The whole track with all cars, at the upper right', [828, 12, 72, 118], lineOf('M850 24C846 40 852 50 850 60L838 78L862 92L884 126L890 110L888 60C880 48 868 36 864 22Z') + '<circle class="so" cx="850" cy="60" r="4"/>'],
        [['wind_speed'], 'Wind', 'How strong the wind is and where it comes from', [828, 134, 72, 24], lineOf('M836 140L846 150M846 143V150H839') + T(856, 151, 13, '2.7 m/s')],
        [['lap_time_list'], 'Lap time list', 'The times of the laps you have finished', [894, 194, 100, 48], [1, 2].map(i => solid(898, 176 + i * 22, 18, 18, .3) + T(907, 189 + i * 22, 11, i, 'middle') + T(990, 189 + i * 22, 12, '1:3' + (9 - i) + '.402', 'end')).join('')],
        [['current_lap_time'], 'Running lap in the list', 'The lap you are driving, as the first line of the list', [894, 170, 100, 22], solid(898, 173, 18, 17, .6) + T(907, 186, 11, '3', 'middle') + T(990, 186, 12, '0:42.433', 'end')],
        [['fastest_lap', 'fastest_lap_2', 'fastest_lap_3'], 'Fastest lap', 'A notice with the name and time when somebody drives the fastest lap', [854, 248, 140, 40], solid(858, 252, 132, 32, .2) + T(866, 265, 10, 'FASTEST LAP') + T(866, 280, 12, 'A. Bauer 1:37.8')],
        [['car_info'], 'Car name', 'Maker and name of the car', [846, 330, 148, 46], solid(850, 334, 140, 38, .2) + T(860, 350, 11, 'MAKER') + T(860, 366, 13, 'Name of the car')],
        [['total_race_time'], 'Total race time', 'The time since the start, at the lower left', [16, 530, 100, 24], T(20, 548, 17, '1:39.633')],
    ]],
    ['Bottom, behind the car', 'chase', [
        [['race_indicator'], 'Speed and gear', 'Speed, gear and engine speed in the middle, with the brake warning', [394, 494, 212, 60], lineOf('M400 500H600L586 548H414Z') + T(462, 532, 22, '186', 'middle') + T(462, 545, 9, 'km/h', 'middle') + lineOf('M496 508V544') + T(524, 541, 34, '5', 'middle')],
        [['steering_meter'], 'Steering', 'How far you steer, a mark above the speed', [436, 480, 128, 12], lineOf('M440 490Q500 480 560 490') + solid(512, 480, 4, 10)],
        [['accelerator_meter'], 'Accelerator', 'How far you press the accelerator', [620, 494, 28, 60], solid(625, 512, 7, 38) + lineOf('M625 498H632V550H625Z') + T(641, 528, 10, 'A', 'middle')],
        [['brake_position_bar'], 'Brake', 'How far you press the brake', [352, 494, 28, 60], solid(368, 534, 7, 16) + lineOf('M368 498H375V550H368Z') + T(359, 528, 10, 'B', 'middle')],
        [['fuel_gauge'], 'Fuel or battery', 'What is left in the tank or in the battery of an electric car', [244, 498, 60, 54], gauge(274, 530, 22, -80, 80) + T(252, 546, 9, 'E') + T(291, 546, 9, 'F')],
        [['hybrid_indicator'], 'Hybrid', 'Charge of the electric motor of a hybrid car', [244, 478, 60, 16], lineOf('M250 482H298V490H250Z') + solid(250, 482, 30, 8, .7)],
        [['boost_meter', 'whole_hud_container_2'], 'Boost', 'Pressure of the turbo', [700, 494, 60, 60], gauge(730, 524, 24, -130, 130, 'x100')],
        [['damage_info'], 'Tyres and damage', 'The car from above, damaged parts turn red', [180, 490, 56, 64], lineOf('M200 500Q208 494 216 500V544Q208 550 200 544Z') + [[188, 498], [222, 498], [188, 528], [222, 528]].map(p => solid(p[0], p[1], 6, 18)).join('')],
        [['track_wetness_bar'], 'Track wetness', 'How wet the track is', [138, 494, 34, 60], lineOf('M166 498V550M160 498H166M160 524H166M160 550H166') + solid(162, 536, 4, 14) + T(148, 529, 11, 'W', 'middle')],
        [['abs_indicator'], 'ABS light', 'Lights up while the anti-lock brakes work', [308, 500, 22, 22], lamp(310, 502, 'ABS')],
        [['handbrake_indicator'], 'Handbrake', 'Shows that the handbrake is pulled', [330, 500, 22, 22], lamp(332, 502, 'P')],
        [['auto_drive_auto_brake_icon'], 'Automatic brake', 'Shows that the game brakes for you', [308, 526, 22, 22], lamp(310, 528, 'AB')],
        [['auto_drive_auto_steer_icon'], 'Automatic steering', 'Shows that the game steers for you', [330, 526, 22, 22], lamp(332, 528, 'AS')],
        [['lights_indicator'], 'Headlights', 'Shows that your headlights are on', [652, 500, 22, 22], lamp(654, 502, 'HL')],
        [['counter_steer_indicator'], 'Counter steering light', 'Lights up while the game helps you to steer against a slide', [674, 500, 22, 22], lamp(676, 502, 'CS')],
        [['tcs_indicator'], 'TCS light', 'Lights up while traction control stops the wheels from spinning', [652, 526, 22, 22], lamp(654, 528, 'TCS')],
        [['asm_indicator'], 'ASM light', 'Lights up while stability control keeps the car straight', [674, 526, 22, 22], lamp(676, 528, 'ASM')],
        [['brake_assist_indicator'], 'Brake help', 'Tells you when to brake', [608, 470, 24, 20], lineOf('M612 486A9 9 0 0 1 628 486') + T(620, 487, 11, '!', 'middle')],
        [['drs_indicator', 'whole_hud_container_3'], 'DRS', 'Shows when the rear wing can open for more speed', [394, 470, 40, 18], lineOf('M398 473H430V485H398Z') + T(414, 483, 9, 'DRS', 'middle')],
        [['nos_indicator', 'whole_hud_container_5'], 'Nitrous', 'What is left of the nitrous oxide', [566, 470, 40, 18], lineOf('M570 473H602V485H570Z') + T(586, 483, 9, 'NOS', 'middle')],
        [['mfd_display'], 'Info panel', 'The panel at the lower right you switch with the direction buttons: map, tyres, fuel and more', [834, 430, 156, 104], lineOf('M838 480H986M912 440V516M912 436C930 430 940 446 984 440') + T(912, 530, 12, 'Track Map', 'middle') + T(842, 530, 12, '&lt;') + T(976, 530, 12, '&gt;')],
        [['mfd_navigation_dots', 'whole_hud_container_4'], 'Dots of the info panel', 'Which page of the panel you are on', [872, 538, 80, 14], [0, 1, 2, 3, 4].map(i => `<circle class="so" cx="${884 + i * 14}" cy="545" r="3" opacity="${i ? .4 : 1}"/>`).join('')],
    ]],
    ['Bottom, bumper camera', 'bumper', [
        [['analogue_speedometer'], 'Round speedometer', 'The large dial on the left, only in the bumper camera', [272, 408, 130, 130], gauge(337, 473, 60, -135, 135, 'km/h')],
        [['analogue_tachometer'], 'Round rev counter', 'The large dial on the right, only in the bumper camera', [598, 408, 130, 130], gauge(663, 473, 60, -135, 135, 'x1000 rpm')],
        [['battery_meter'], 'Round battery meter', 'Takes the place of the rev counter in electric cars, only in the bumper camera', [732, 438, 60, 70], gauge(762, 474, 26, -135, 135, '80 %')],
        [['blind_side_indicator'], 'Cars beside you', 'Marks on both sides when a car is next to you, only in the bumper camera', [232, 330, 536, 60], lineOf('M250 340L238 360L250 380M750 340L762 360L750 380') + solid(254, 340, 5, 40) + solid(741, 340, 5, 40)],
        [['mfd_navigation_dots_bumper'], 'Dots of the info panel, bumper camera', 'Which page of the panel you are on', [452, 540, 96, 14], [0, 1, 2, 3, 4].map(i => `<circle class="so" cx="${472 + i * 14}" cy="547" r="3" opacity="${i ? .4 : 1}"/>`).join('')],
    ]],
];

let hudBusy = false;
// The switches the payload has, with their state: {ids, name, text, view, place, drawing, enabled}
function hudItems() {
    const h = D.hud && D.hud.raceInfoDisplay, on = {}, out = [];
    if (h) h.visible.concat(h.hidden).forEach(x => { if (x.identifier) on[x.identifier] = x.enabled; });
    HUD_GROUPS.forEach(g => g[2].forEach(i => {
        const ids = h ? i[0].filter(id => id in on) : i[0];
        if (ids.length) out.push({ids, name: i[1], text: i[2], group: g[0], view: g[1], place: i[3], drawing: i[4], enabled: !h || ids.every(id => on[id])});
    }));
    return out;
}
async function setHud(item, on, change) {
    const known = D.hud.raceInfoDisplay.visible.concat(D.hud.raceInfoDisplay.hidden).filter(x => item.ids.indexOf(x.identifier) >= 0);
    hudBusy = true;
    showSaved('saving');
    try {
        for (const x of known) {
            await call('/api/live/hud/visibility', JSON.stringify({identifier: x.identifier, enabled: on}), 'application/json');
            x.enabled = on;
        }
        showSaved('saved');
    } catch (e) {
        change(!on);
        showSaved('failed', 'Not saved');
        note('This was not saved. ' + e.message);
    }
    hudBusy = false;
    shown();
}

function hudPicture(items) {
    const p = el('hudpic st', `<svg viewBox="0 0 1000 562">
<defs><linearGradient id="sky" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#1c2027"/><stop offset="1" stop-color="#30353d"/></linearGradient></defs>
<rect width="1000" height="562" fill="url(#sky)"/><path fill="#20242a" d="M0 250L120 205L260 235L420 180L610 228L760 190L1000 240V562H0Z"/><path fill="#15171b" d="M0 562V430L470 262H530L1000 430V562Z"/>
<path fill="none" stroke="#3b4048" stroke-width="4" stroke-dasharray="26 22" d="M500 562V268"/>
<g class="only chase"><path fill="#0c0d10" d="M420 452V400Q424 378 444 372L458 344Q500 334 542 344L556 372Q576 378 580 400V452H556V462H540V452H460V462H444V452Z"/><path fill="#e5162d" d="M428 398H458V408H428ZM542 398H572V408H542Z"/></g>
<g class="only bumper"><path fill="none" stroke="#5b606a" stroke-width="1.500" d="M400 376H600L586 424H414Z"/><path fill="none" stroke="#5b606a" stroke-width="1.500" d="M430 432H570V528H430Z"/></g>
${items.map((x, i) => `<g class="hi ${x.view ? 'only ' + x.view : ''}" data-i="${i}"><rect class="spot" x="${x.place[0]}" y="${x.place[1]}" width="${x.place[2]}" height="${x.place[3]}" rx="3"/><g class="dr">${x.drawing}</g></g>`).join('')}<g class="lens"><rect rx="4"/><g></g></g></svg>`);
    const parts = all(p, '.hi'), lens = p.querySelector('.lens'), glass = lens.firstChild, enlarged = lens.lastChild;
    let at = -1;
    p.set = (i, on) => { parts[i].classList.toggle('gone', !on); if (i === at) enlarged.style.opacity = on ? 1 : 0; };
    // Small parts are shown larger, above their place.
    const enlarge = i => {
        const small = i >= 0 && items[i].place[2] <= 64 && items[i].place[3] <= 64;
        lens.classList.toggle('y', small);
        if (!small) return;
        const [x, y, w, h] = items[i].place, k = Math.min(3.2, 130 / Math.max(w, h)), W = w * k + 24, H = h * k + 24;
        const left = Math.max(10, Math.min(990 - W, x + w / 2 - W / 2)), top = y - H - 14;
        [['x', left], ['y', top], ['width', W], ['height', H]].forEach(a => glass.setAttribute(a[0], a[1]));
        enlarged.setAttribute('transform', `translate(${left + 12 - x * k} ${top + 12 - y * k}) scale(${k})`);
        enlarged.innerHTML = items[i].drawing;
        enlarged.style.opacity = items[i].enabled ? 1 : 0;
    };
    p.light = i => {
        at = i;
        enlarge(i);
        parts.forEach((x, k) => x.classList.toggle('lit', k === i));
        p.classList.toggle('bumper', i >= 0 && items[i].view === 'bumper');
    };
    items.forEach((x, i) => p.set(i, x.enabled));
    p.light(-1);
    return p;
}

SCREENS.hud = () => {
    const s = el(), on = patch('race_info_display'), items = hudItems(), picture = hudPicture(items), rows = [];
    s._sig = () => [patch('race_info_display'), patch(DLC), !!D.hud, hudItems().map(x => x.enabled)].join();
    s.appendChild(head('Race Display', 'Choose what you see while driving. It shows at once, also in a race. The picture shows where each part is.'));
    const main = toggle('Choose what is shown', on ? 'Off brings everything back' : 'Turn this on, then start GT7', on, v => {
        setPatches(v ? ['race_info_display'] : [], v ? [] : ['race_info_display']);
        hudAt = 0;
        redraw();
    });
    main._focus = () => picture.light(-1);
    if (patch(DLC)) blocked(main, WITH_DLC);
    rows.push(main);
    items.forEach((x, i) => {
        if (!i || items[i - 1].group !== x.group) rows.push(el('group st', x.group));
        const show = v => { x.enabled = v; picture.set(i, v); if (r._set) r._set(v); };
        const r = toggle(x.name, x.text, x.enabled, v => { x.enabled = v; picture.set(i, v); setHud(x, v, show); });
        if (!on || !D.hud) lock(r, patch(DLC) ? WITH_DLC : 'Turn on "Choose what is shown" first, then start GT7.');
        r._focus = () => picture.light(i);
        rows.push(r);
    });
    s.appendChild(picture);
    s.appendChild(list(rows, 'left'));
    return s;
};
