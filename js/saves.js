// SPDX-License-Identifier: GPL-3.0-only
/* From the files that were chosen to the new save. A save is {kind: 'online' or 'offline', name, size, date, career, data}.
   A file that cannot be used is a problem: {code, name, slot?, parts?}; the page has the words for the codes. */
const Saves = (() => {
    const FILE = {online: 'memory.dat', offline: 'gt7save.bin'};
    const MAX_SAVE = 0x8000000, MAX_ZIPS = 20; // 128 MiB; GT7's memory.dat has 32
    const base = path => path.split('/').pop();
    // The game's names for the parts of a save, where a player knows what they are.
    const PART = {GARAGE: 'cars', PROGRESS: 'progress', QUEST: 'menu books', GMSTATS: 'statistics', EVTRECIV: 'event results', OPTION: 'settings', INVITEIV: 'invitations', GIFTIV: 'gifts', PAINTIV: 'paints',
        RACEASST: 'driving assists', SCAPES: 'Scapes', DRIVERIV: 'driver', STYLEIV: 'styles', WHEELIV: 'wheels'};
    // "GARAGE, QUEST, STGDBK" as "cars, menu books and 1 other part"
    function partWords(names) {
        const words = names.filter(n => PART[n]).map(n => PART[n]), rest = names.length - words.length;
        if (rest) words.push(`${rest} ${words.length ? 'other ' : ''}part${rest > 1 ? 's' : ''}`);
        return words.length > 1 ? words.slice(0, -1).join(', ') + ' and ' + words[words.length - 1] : words.join('');
    }

    // Which save a file belongs to, by its name.
    const slotOf = name => /memory/i.test(name) ? 'online' : /gt7(save|offline)/i.test(name) ? 'offline' : undefined;

    // A copy that broke off can have zeros where the rest should be. The list of records then stops inside one, which ends in a long run of zeros; the last record of a whole save does not.
    function brokenOff(records) {
        const last = records.length ? records[records.length - 1].body : [];
        return last.length >= 128 && last.subarray(-128).every(b => !b);
    }

    // One file, not a ZIP: a save, or a problem is thrown.
    function look(data, name, date) {
        const kind = Career.kindOf(data, name), no = (code, more) => { throw Object.assign({code, name, slot: slotOf(name)}, more); };
        if (kind === 'closed') no('container');
        if (kind === 'empty') no('empty', {slot: 'online'});
        if (kind !== 'online' && kind !== 'offline') no(kind);
        // Some save tools give their files no date; the system then shows one from before the game.
        const save = {kind, name, size: data.length, date: date > Date.UTC(2022, 2) ? date : null, data};
        if (kind === 'offline') {
            let records;
            try { records = Career.parseOffline(data); } catch (e) { no('damaged', {slot: kind}); }
            if (brokenOff(records)) no('damaged', {slot: kind});
            if (!Career.find(records, 'GARAGE')) no('bare', {slot: kind});
            // The new save has only the records of this one, so none of the important ones may be gone.
            if (Career.missing({records}).length) no('damaged', {slot: kind});
            save.career = Career.stats(records);
            return save;
        }
        const online = Career.parseMemory(data);
        save.career = Career.stats(online.records);
        // The start was written over, and a garage lies further back: it can be read once the offline save is there.
        if (!Career.find(online.records, 'GARAGE') && Career.hasGarage(data)) return save;
        whole(online, null, no);
        return save;
    }
    // Is this online career one that can be taken?
    function whole(online, offline, no) {
        const garage = Career.find(online.records, 'GARAGE');
        if (!garage && online.cut || brokenOff(online.records)) no('damaged', {slot: 'online'});
        if (!Career.hasCareer(online.records) || Career.stats(online.records).cars === 0) no('empty', {slot: 'online'});
        const gone = Career.missing(online, offline);
        if (gone.length) no('missing', {slot: 'online', parts: partWords(gone)});
    }

    // Everything in the chosen files that is a save of GT7: {saves, problem}. problem: what was wrong with another file, when it matters.
    async function read(files) {
        const saves = [], problems = [];
        let zips = 0;
        const add = save => { if (!saves.some(s => s.kind === save.kind && s.size === save.size && s.data.every((b, i) => b === save.data[i]))) saves.push(save); };
        async function zip(blob, name) {
            if (++zips > MAX_ZIPS) throw {code: 'zip', name, slot: slotOf(name)};
            let list;
            try { list = await Zip.list(blob); } catch (e) { throw {code: 'zip', name}; }
            const wanted = list.filter(f => /^(memory.*\.dat|gt7save.*\.bin|.*\.zip)$/i.test(base(f.path)) && f.size <= MAX_SAVE);
            if (!wanted.length) throw {code: list.some(f => /^sdimg_/.test(base(f.path))) ? 'container' : 'nothing', name, slot: slotOf(name)};
            for (const f of wanted) {
                await attempt(async () => {
                    let data;
                    try { data = await f.open(); } catch (e) { throw {code: 'zip', name}; }
                    if (Zip.isZip(data)) await zip(new Blob([data]), base(f.path));
                    else add(Object.assign(look(data, base(f.path), f.date), {from: `${name}, ${f.path}`}));
                });
            }
        }
        async function attempt(work) {
            try { await work(); } catch (e) { if (!e.code) throw e; problems.push(e); }
        }
        for (const file of files) {
            await attempt(async () => {
                let head, data;
                try {
                    head = new Uint8Array(await file.slice(0, 64).arrayBuffer());
                    if (!Zip.isZip(head) && !Career.isClosed(head) && file.size <= MAX_SAVE) data = new Uint8Array(await file.arrayBuffer());
                } catch (e) { throw {code: 'unread', name: file.name}; }
                if (Zip.isZip(head)) return zip(file, file.name);
                if (!data) throw {code: Career.isClosed(head) ? 'container' : 'other', name: file.name, slot: slotOf(file.name)};
                add(look(data, file.name, file.lastModified || null));
            });
        }
        // Files that have nothing to do with GT7 count only when there is nothing else.
        const telling = problems.filter(p => ['nothing', 'other'].indexOf(p.code) < 0 && !saves.some(s => !p.slot || s.kind === p.slot));
        return {saves, problem: telling[0] || (saves.length ? null : problems[0]) || null};
    }

    // Both saves together: throws a problem, or gives {online (with its career), data (the new gt7save.bin)}.
    function join(online, offline) {
        const no = (code, more) => { throw Object.assign({code, name: online.name, slot: 'online'}, more); };
        const target = Career.parseOffline(offline.data), source = Career.parseMemory(online.data, target);
        whole(source, target, no);
        let made;
        try { made = Career.merge(source.records, target); } catch (e) { throw {code: 'damaged', name: offline.name, slot: 'offline'}; }
        if (made.newer.length) no('newer');
        // An offline save that broke off between two records goes on with zeros and lacks places. BATCHQUE and DATALOGG never have one.
        const end = target.reduce((n, r) => n + r.header.length + r.body.length, 0);
        if (end < offline.data.length && made.dropped.some(name => ['BATCHQUE', 'DATALOGG'].indexOf(name) < 0)) throw {code: 'damaged', name: offline.name, slot: 'offline'};
        return {online: Object.assign({}, online, {career: Career.stats(source.records), salvaged: source.salvaged}), data: made.data};
    }
    function pack(data, cars) {
        return {name: cars == null ? 'GT7 offline save.zip' : `GT7 offline save, ${cars} ${cars === 1 ? 'car' : 'cars'}.zip`, blob: Zip.one(FILE.offline, data)};
    }
    return {read, join, pack};
})();
if (typeof module !== 'undefined') module.exports = Saves;
