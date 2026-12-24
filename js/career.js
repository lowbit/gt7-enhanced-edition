// SPDX-License-Identifier: GPL-3.0-only
/* The two save files of GT7 and the merge, the same rules as src/career.c of GT7 Enhanced Edition.

   memory.dat (save "sce_sdmemory"): the online game's copy of the career, a list of {u32 size; char name[8]; u8 body[size]} that ends at a zero size.
   gt7save.bin (save "gt7offline"): a list of {u32 index; u32 kind; u32 flag; u32 size; u64 stamp; char name[32]; u8 body[size]}.
   Both hold the same bodies (4 bytes magic, big-endian u16 version), so a career moves over by putting each online body in the place of the offline one with the same name.
   A flag of 0xFFFFFFFF marks a record that the game keeps in a save of its own (driver file, liveries). */
const Career = (() => {
    const EXTERNAL = 0xFFFFFFFF, MAX_INDEX = 60, MAX_BODY = 0x1000000, OFFLINE_HEADER = 56, MEMORY_HEADER = 12, MAX_RECORDS = 128;
    // What no career is without, and what is not in a whole online save either.
    const NEEDED = ['GARAGE', 'PROGRESS', 'QUEST', 'GAMECTX', 'GMSTATS', 'EVTRECIV', 'STGDBK'], OFFLINE_ONLY = ['DATALOGGER', 'LRDTINV', 'LRTTINV', 'PPRECIV'];

    const le32 = (d, at) => (d[at] | d[at + 1] << 8 | d[at + 2] << 16 | d[at + 3] << 24) >>> 0;
    function be(d, at, bytes) {
        let v = 0;
        for (let i = 0; i < bytes; i++) v = v * 256 + d[at + i];
        return v;
    }
    const starts = (d, at, bytes) => bytes.every((b, i) => d[at + i] === b);
    const find = (records, name) => records.find(r => r.name === name);
    const version = r => r.body.length < 6 ? -1 : r.body[4] << 8 | r.body[5];

    // A record name: upper-case letters, digits and '_', then only zeros. Otherwise ''.
    function readName(d, at, length) {
        let name = '', i = 0;
        for (; i < length && d[at + i]; i++) {
            const c = String.fromCharCode(d[at + i]);
            if (!/[A-Z0-9_]/.test(c)) return '';
            name += c;
        }
        for (; i < length; i++) if (d[at + i]) return '';
        return name;
    }

    // The records of a gt7save.bin. Throws when it is damaged.
    function parseOffline(d) {
        const records = [];
        let at = 0;
        while (at + OFFLINE_HEADER <= d.length) {
            if (d.subarray(at, at + 25).every(b => !b)) break;
            const name = readName(d, at + 24, 32), size = le32(d, at + 12);
            if (!name) throw Error(`unreadable record name at offset ${at}`);
            if (size > d.length - at - OFFLINE_HEADER) throw Error(`record ${name} runs past the end of the file`);
            const body = at + OFFLINE_HEADER;
            records.push({name, index: le32(d, at), flag: le32(d, at + 8), header: d.subarray(at, body), body: d.subarray(body, body + size)});
            at = body + size;
        }
        for (let i = at; i < d.length; i++) if (d[i]) throw Error(`unexpected data after the last record (offset ${at})`);
        return records;
    }

    function memoryRecord(d, at) {
        if (at + MEMORY_HEADER > d.length) return null;
        const size = le32(d, at), body = at + MEMORY_HEADER;
        if (!size || size >= MAX_BODY || size > d.length - body) return null;
        const name = readName(d, at + 4, 8);
        return name ? {name, body: d.subarray(body, body + size)} : null;
    }
    /* The records of a memory.dat. A game that wrote the start of the file anew leaves the older records behind it: when the list holds no GARAGE and the records of an offline save are given,
       the rest of the file is searched for records that save has too (same name, same magic).
       cut: the list stops at something that is no record. salvaged: the records come from that search. */
    function parseMemory(d, pattern) {
        const records = [];
        let at = 0, r;
        while ((r = memoryRecord(d, at))) {
            records.push(r);
            at += MEMORY_HEADER + r.body.length;
        }
        const listed = {records, cut: at + 4 <= d.length && le32(d, at) !== 0, salvaged: false};
        if (find(records, 'GARAGE') || !pattern) return listed;
        const found = [];
        while (at + MEMORY_HEADER <= d.length) {
            // Names begin with a letter: most places are left behind here.
            r = d[at + 4] >= 0x30 ? memoryRecord(d, at) : null;
            const like = r && r.body.length >= 4 && find(pattern, r.name);
            if (like && like.flag !== EXTERNAL && like.body.length >= 4 && [0, 1, 2, 3].every(i => like.body[i] === r.body[i])) {
                found.push(r);
                at += MEMORY_HEADER + r.body.length;
            } else at++;
        }
        return find(found, 'GARAGE') ? {records: found, cut: false, salvaged: true} : listed;
    }

    // The number of cars, or null when it cannot be told.
    function cars(garage) {
        const d = garage.body;
        if (d.length < 0x62 || !starts(d, 0, [0xd0, 0x06, 0xb5, 0xd7]) || version(garage) !== 4) return null;
        const count = be(d, 0x60, 2);
        let at = 0x62 + count * 2, found = 0;
        if (at > d.length) return null;
        for (let i = 1; i < count; i++) if (be(d, 0x62 + i * 2, 2) <= be(d, 0x60 + i * 2, 2)) return null;
        for (; at + 6 <= d.length; at++) if (d[at] === 0xd0 && starts(d, at, [0xd0, 0x06, 0xb5, 0xd8, 0x00, 0x0c])) found++;
        return found === count ? count : null;
    }
    // What the page shows of a career. Only values whose place is known for that version of the record, otherwise null.
    function stats(records) {
        const garage = find(records, 'GARAGE'), s = find(records, 'GMSTATS'), out = {cars: garage ? cars(garage) : null, playSeconds: null, earned: null, drivenKm: null};
        if (!s || s.body.length < 0x62 || !starts(s.body, 0, [0x47, 0x4d, 0x53, 0x54]) || [13, 14].indexOf(version(s)) < 0) return out;
        const [played, earned, spent, metres] = [0x2e, 0x36, 0x3e, 0x5a].map(at => be(s.body, at, 8));
        return played < 1e9 && earned < 1e12 && spent < 1e12 && metres < 1e12 ? Object.assign(out, {playSeconds: played, earned, drivenKm: metres / 1000}) : out;
    }
    // Has anybody played it? Offline play could write a new career over an online save.
    function hasCareer(records) {
        const s = stats(records);
        return !!find(records, 'GARAGE') && (s.cars === null || !!s.cars || !!s.playSeconds || !!s.earned);
    }

    // The names of the records an online career lacks. A list that was cut or searched for has to hold everything the offline save has.
    function missing(online, offline) {
        const names = NEEDED.filter(name => !find(online.records, name));
        if (offline && (online.cut || online.salvaged))
            offline.forEach(r => { if (r.flag !== EXTERNAL && !find(online.records, r.name) && NEEDED.indexOf(r.name) < 0 && OFFLINE_ONLY.indexOf(r.name) < 0) names.push(r.name); });
        return names;
    }

    /* The new gt7save.bin: the offline records in their order, each with the online body when there is one.
       newer: records that the online save has in a newer version than the offline save. dropped: online records without a place in an offline save. */
    function merge(online, offline) {
        if (offline.length > MAX_RECORDS) throw Error(`the offline save has ${offline.length} records, more than expected`);
        const newer = [], parts = offline.map(r => {
            const from = r.flag === EXTERNAL ? null : find(online, r.name), body = (from || r).body;
            if (r.flag !== EXTERNAL && (r.index >= MAX_INDEX || body.length >= MAX_BODY)) throw Error(`record ${r.name} is outside the limits of the offline game`);
            if (from && version(r) >= 0 && version(from) > version(r)) newer.push(r.name);
            return {r, body};
        });
        const data = new Uint8Array(parts.reduce((n, p) => n + OFFLINE_HEADER + p.body.length, 0));
        let at = 0;
        parts.forEach(({r, body}) => {
            data.set(r.header, at);
            new DataView(data.buffer).setUint32(at + 12, body.length, true);
            data.set(body, at + OFFLINE_HEADER);
            at += OFFLINE_HEADER + body.length;
        });
        const again = parseOffline(data);
        if (again.length !== offline.length || again.some((r, i) => r.name !== offline[i].name || r.body.length !== parts[i].body.length)) throw Error('the new save does not read back');
        const dropped = online.map(r => r.name).filter((name, i, all) => all.indexOf(name) === i && !(find(offline, name) && find(offline, name).flag !== EXTERNAL));
        return {data, newer, dropped};
    }

    /* What a file is, by its content: 'offline', 'online', 'closed' (the console's save container), 'locked' (encrypted), 'empty' (an online save without records), 'damaged' or 'other'. */
    function kindOf(d, name) {
        const known = /^(memory.*\.dat|gt7save.*\.bin)$/i.test(name);
        if (isClosed(d)) return 'closed';
        if (d.length >= OFFLINE_HEADER && le32(d, 4) < 256 && readName(d, 24, 32)) return 'offline';
        if (d.length >= MEMORY_HEADER && le32(d, 0) && le32(d, 0) < MAX_BODY && readName(d, 4, 8) || hasGarage(d)) return 'online';
        if (looksRandom(d)) return 'locked';
        if (/^memory/i.test(name) && known && d.length && !le32(d, 0)) return 'empty';
        return known ? 'damaged' : 'other';
    }
    // The header of the file system in the console's save containers (sdimg_...).
    const isClosed = d => d.length >= 16 && starts(d, 8, [0x0b, 0x2a, 0x33, 0x01]);
    // A garage record anywhere in the file.
    function hasGarage(d) {
        const name = [0x47, 0x41, 0x52, 0x41, 0x47, 0x45, 0, 0, 0xd0, 0x06, 0xb5, 0xd7];
        for (let at = d.indexOf(0x47, 4); at >= 0 && at + 12 <= d.length; at = d.indexOf(0x47, at + 1)) if (starts(d, at, name) && memoryRecord(d, at - 4)) return true;
        return false;
    }
    // Encrypted data has all bytes about equally often. A save has not.
    function looksRandom(d) {
        const n = Math.min(d.length, 65536), count = new Array(256).fill(0);
        if (n < 4096) return false;
        for (let i = 0; i < n; i++) count[d[i]]++;
        return count.reduce((bits, c) => c ? bits - c / n * Math.log2(c / n) : bits, 0) > 7.8;
    }

    return {parseOffline, parseMemory, stats, hasCareer, missing, merge, kindOf, isClosed, hasGarage, find};
})();
if (typeof module !== 'undefined') module.exports = Career;
