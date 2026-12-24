// SPDX-License-Identifier: GPL-3.0-only
// Reads ZIP files with the browser's own unpacker and writes one with a single file. No passwords.
const Zip = (() => {
    const table = Array.from({length: 256}, (_, n) => {
        for (let i = 0; i < 8; i++) n = n & 1 ? n >>> 1 ^ 0xEDB88320 : n >>> 1;
        return n >>> 0;
    });
    function crc32(d) {
        let c = 0xFFFFFFFF;
        for (let i = 0; i < d.length; i++) c = table[(c ^ d[i]) & 255] ^ c >>> 8;
        return (c ^ 0xFFFFFFFF) >>> 0;
    }
    const bytes = async blob => new Uint8Array(await blob.arrayBuffer());
    const view = d => new DataView(d.buffer, d.byteOffset, d.byteLength);
    const isZip = d => d.length >= 4 && d[0] === 0x50 && d[1] === 0x4b && (d[2] === 3 && d[3] === 4 || d[2] === 5 && d[3] === 6);

    // The date in the archive as local time, or null: some tools leave it out.
    function when(date, time) {
        const day = date & 31, month = date >> 5 & 15;
        return day && month && date >> 9 ? new Date(1980 + (date >> 9), month - 1, day, time >> 11, time >> 5 & 63, (time & 31) * 2).getTime() : null;
    }

    // ZIP64: numbers that do not fit are all ones, and stand in the extra field with the id 1, in this order.
    const BIG = 0xFFFFFFFF, number = (v, at) => v.getUint32(at, true) + v.getUint32(at + 4, true) * 4294967296;
    function wide(v, numbers, at, end) {
        while (at + 4 <= end && v.getUint16(at, true) !== 1) at += 4 + v.getUint16(at + 2, true);
        at += 4;
        return numbers.map(n => n === BIG && at + 8 <= end ? number(v, (at += 8) - 8) : n);
    }

    // The files in a ZIP: {path, size, date, open()}. open gives the content and throws when it is not whole.
    async function list(blob) {
        const tail = await bytes(blob.slice(Math.max(0, blob.size - 65557))), t = view(tail);
        let end = tail.length - 22;
        while (end >= 0 && t.getUint32(end, true) !== 0x06054b50) end--;
        if (end < 0) throw Error('no end of the archive');
        let count = t.getUint16(end + 10, true), length = t.getUint32(end + 12, true), start = t.getUint32(end + 16, true);
        if (count === 0xFFFF || length === BIG || start === BIG) {
            // ZIP64: the real numbers are in a record of their own.
            const v = view(await bytes(blob.slice(number(t, end - 12), number(t, end - 12) + 56)));
            if (v.getUint32(0, true) !== 0x06064b50) throw Error('damaged end of the archive');
            [count, length, start] = [32, 40, 48].map(at => number(v, at));
        }
        if (start + length > blob.size) throw Error('damaged end of the archive');
        const dir = await bytes(blob.slice(start, start + length)), v = view(dir), files = [];
        for (let at = 0, i = 0; i < count; i++) {
            if (v.getUint32(at, true) !== 0x02014b50) throw Error('damaged list of files');
            const [flags, method, time, date] = [8, 10, 12, 14].map(o => v.getUint16(at + o, true)), crc = v.getUint32(at + 16, true);
            const name = v.getUint16(at + 28, true), next = at + 46 + name + v.getUint16(at + 30, true), [size, packed, offset] = wide(v, [24, 20, 42].map(o => v.getUint32(at + o, true)), at + 46 + name, next), path = new TextDecoder().decode(dir.subarray(at + 46, at + 46 + name)).replace(/\\/g, '/');
            if (!/\/$/.test(path)) files.push({path, size, date: when(date, time), open: () => open(blob, {flags, method, crc, packed, size, offset})});
            at = next + v.getUint16(at + 32, true);
        }
        return files;
    }
    async function open(blob, e) {
        if (e.flags & 1 || e.method !== 0 && e.method !== 8) throw Error('password or unknown method');
        const head = view(await bytes(blob.slice(e.offset, e.offset + 30)));
        if (head.getUint32(0, true) !== 0x04034b50) throw Error('damaged file header');
        const start = e.offset + 30 + head.getUint16(26, true) + head.getUint16(28, true), packed = blob.slice(start, start + e.packed), out = new Uint8Array(e.size);
        const reader = (e.method ? packed.stream().pipeThrough(new DecompressionStream('deflate-raw')) : packed.stream()).getReader();
        let at = 0;
        for (let part; !(part = await reader.read()).done; at += part.value.length) {
            if (at + part.value.length > e.size) throw Error('longer than it says');
            out.set(part.value, at);
        }
        if (at !== e.size || crc32(out) !== e.crc) throw Error('content is damaged');
        return out;
    }

    // A ZIP with one file in it, not packed.
    function one(name, data, date) {
        const n = new TextEncoder().encode(name), crc = crc32(data), d = date || new Date();
        const time = d.getHours() << 11 | d.getMinutes() << 5 | d.getSeconds() >> 1, day = d.getFullYear() - 1980 << 9 | d.getMonth() + 1 << 5 | d.getDate();
        const common = [[2, 20], [2, 0], [2, 0], [2, time], [2, day], [4, crc], [4, data.length], [4, data.length], [2, n.length], [2, 0]];
        const pack = fields => {
            const out = new Uint8Array(fields.reduce((sum, f) => sum + f[0], 0)), v = view(out);
            let at = 0;
            fields.forEach(([width, value]) => { if (width === 2) v.setUint16(at, value, true); else v.setUint32(at, value, true); at += width; });
            return out;
        };
        const local = pack([[4, 0x04034b50], ...common]), entry = pack([[4, 0x02014b50], [2, 20], ...common, [2, 0], [2, 0], [2, 0], [4, 0], [4, 0]]);
        const start = local.length + n.length + data.length;
        return new Blob([local, n, data, entry, n, pack([[4, 0x06054b50], [2, 0], [2, 0], [2, 1], [2, 1], [4, entry.length + n.length], [4, start], [2, 0]])], {type: 'application/zip'});
    }
    return {isZip, list, one};
})();
if (typeof module !== 'undefined') module.exports = Zip;
