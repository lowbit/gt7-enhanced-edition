/* SPDX-License-Identifier: GPL-3.0-only
 * The file cleaner with made-up files, and the shape of data/cleaner.json. */
'use strict';
const assert = require('assert');
const { createHash } = require('crypto');
const { classify, compareProgram, convertFile, handle, hashFile } = require('../web/cleaner-worker.js');
const manifest = require('../data/cleaner.json');
const program = require('../data/clean_blocks.json');

const sha = bytes => createHash('sha256').update(bytes).digest('hex');

/* A program with two loaded parts, plain or packed as the PS5 has it (a table in front, each part somewhere else). */
const PARTS = [{ address: 0, size: 5 * 1024 * 1024 + 77 }, { address: 0x510000, size: 3 * 65536 }];
function makeProgram(magic, shift = 0, flags = 0) {
    const elf = Buffer.alloc(64 + 56 * 4), at = [], table = magic ? 32 + 32 * 3 : 0;
    elf.writeUInt32BE(0x7f454c46, 0);
    elf.writeUInt32LE(64, 0x20);
    elf.writeUInt16LE(4, 0x38);
    let end = 0x4000 + shift;
    PARTS.forEach((p, i) => { at.push(end); end += p.size + 13; });
    // In the program: a part, a note that is not loaded, a part, one without data.
    [[1, 5, 0], [4, 4, 0], [1, 6, 1], [1, 6, -1]].forEach(([type, access, part], i) => {
        const h = 64 + 56 * i, p = PARTS[part];
        elf.writeUInt32LE(type, h);
        elf.writeUInt32LE(access, h + 4);
        if (p) { elf.writeUInt32LE(at[part], h + 8); elf.writeUInt32LE(p.address, h + 16); elf.writeUInt32LE(p.size, h + 32); }
    });
    const file = Buffer.alloc(end);
    if (magic) {
        file.writeUInt32BE(magic, 0);
        file.writeUInt16LE(3, 0x18);
        [[0x110004, 0x3000, 32], [0x2804 | flags, at[0], PARTS[0].size], [0x202804, at[1], PARTS[1].size]].forEach((e, i) => e.forEach((v, j) => file.writeUInt32LE(v, 32 + 32 * i + 8 * j)));
    }
    elf.copy(file, table);
    PARTS.forEach((p, n) => { for (let i = 0; i < p.size; i++) file[at[n] + i] = (i * 7 + (i >> 9) + n) & 255; });
    return { file, at };
}
async function testProgram() {
    const { crc32 } = require('zlib'), plain = makeProgram(0);
    const clean = { block: 65536, original: [0, 80, 82], segments: PARTS.map((p, i) => {
        const crc = Buffer.alloc(Math.ceil(p.size / 65536) * 4), data = plain.file.subarray(plain.at[i], plain.at[i] + p.size);
        for (let b = 0; b * 65536 < p.size; b++) crc.writeUInt32LE(crc32(data.subarray(b * 65536, (b + 1) * 65536)), b * 4);
        return { address: p.address, size: p.size, crc: crc.toString('base64') };
    }) };
    const look = buffer => compareProgram(new Blob([buffer]), clean), blocks = 81 + 3;
    for (const made of [plain, makeProgram(0x5414f5ee), makeProgram(0x4f153d1d, 48)]) {
        assert.deepEqual(await look(made.file), { blocks, differ: [] });
        // One byte in the last block of the first part, two in the second part.
        made.file[made.at[0] + PARTS[0].size - 1] ^= 1;
        made.file[made.at[1]] ^= 1;
        made.file[made.at[1] + 2 * 65536] ^= 1;
        const found = await look(made.file);
        assert.deepEqual(found.differ.map(d => d[0]), [80, 81, 83]);
        assert.equal(found.differ[1][1], crc32(made.file.subarray(made.at[1], made.at[1] + 65536)));
        assert.deepEqual(await look(made.file.subarray(0, made.file.length - 100)), { error: 'a part is missing' });
    }
    assert.deepEqual(await look(makeProgram(0x5414f5ee, 0, 2).file), { error: 'encrypted' });
    assert.deepEqual(await look(makeProgram(0x5414f5ee, 0, 8).file), { error: 'compressed' });
    assert.deepEqual(await look(Buffer.alloc(100000, 7)), { error: 'not a program file' });
    assert.deepEqual(await look(Buffer.alloc(3)), { error: 'cut off' });
    const other = { block: 65536, segments: [clean.segments[0], { ...clean.segments[1], size: 65536 }] };
    assert.deepEqual(await compareProgram(new Blob([plain.file]), other), { parts: PARTS.map(p => [p.address, p.size]) });

    /* What the page gets for the clean program in another wrapping, and for a file that is refused. */
    const wrapped = [], sent = [], file = Object.assign(new Blob([plain.file]), { name: 'eboot.bin' });
    await handle({ type: 'add', files: [Object.assign(new Blob([makeProgram(0x5414f5ee).file]), { name: 'eboot.bin' })], manifest: { ...manifest, program: clean } }, m => wrapped.push(m));
    assert.equal(wrapped.find(m => m.type === 'row').row.kind, 'clean');
    await handle({ type: 'add', files: [file], manifest: { ...manifest, program: clean } }, m => sent.push(m));
    const row = sent.find(m => m.type === 'row').row;
    assert.equal(row.kind, 'unsupported');
    assert.equal(row.size, plain.file.length);
    assert.equal(row.sha256, sha(plain.file));
    assert.equal(row.program.differ.length, 3);
    assert.equal(sent.find(m => m.type === 'scanned').ready, false);

    /* As it was sold: exactly the blocks where the clean copy is another one, or still encrypted. One block more or less is a changed file. */
    const kind = async buffer => {
        const said = [];
        await handle({ type: 'scan', files: [Object.assign(new Blob([buffer]), { name: 'eboot.bin' })], manifest: { ...manifest, program: clean } }, m => said.push(m));
        assert.equal(said.find(m => m.type === 'scanned').ready, false);
        return said.find(m => m.type === 'row' && m.row.path === 'eboot.bin').row.kind;
    };
    for (const [blocks, says] of [[[0, 80, 82], 'original'], [[0, 80], 'unsupported'], [[0, 80, 81, 82], 'unsupported'], [[0, 81, 82], 'unsupported'], [[], 'clean']]) {
        const { file, at } = makeProgram(0x5414f5ee);
        for (const b of blocks) file[(b < 81 ? at[0] : at[1]) + b % 81 * 65536 + 5] ^= 1;
        assert.equal(await kind(file), says, String(blocks));
    }
    assert.equal(await kind(makeProgram(0x5414f5ee, 0, 2).file), 'original');
    assert.equal(await kind(makeProgram(0x5414f5ee, 0, 8).file), 'unsupported');
    assert.deepEqual(program.original, [0x0, 0x83, 0x87, 0x88, 0x3f0, 1288 + 0x56]);

    assert.equal(program.segments.reduce((n, p) => n + Buffer.from(p.crc, 'base64').length / 4, 0), program.segments.reduce((n, p) => n + Math.ceil(p.size / program.block), 0));
}

async function main() {
    await testProgram();
    const clean = Buffer.alloc(9 * 1024 * 1024);
    for (let i = 0; i < clean.length; i++) clean[i] = (i * 7 + (i >> 9)) & 255;
    /* Changed places: the start, across a 4 MiB chunk, the end. */
    const places = [[0, 60], [4 * 1024 * 1024 - 5, 12], [clean.length - 3, 3]];
    const records = places.map(([at, n]) => [at, clean.subarray(at, at + n).toString('hex')]);
    const same = Buffer.from(clean);
    for (const [at, n] of places) same.fill(0xee, at, at + n);
    const shorter = Buffer.from(same.subarray(48));
    const spec = {
        path: 'eboot.bin', size: clean.length, sha256: sha(clean),
        inputs: [{ size: shorter.length, sha256: sha(shorter), shift: 48, records }, { size: same.length, sha256: sha(same), shift: 0 }],
    };
    assert.equal(classify(spec, clean.length, sha(clean)).kind, 'clean');
    for (const input of [shorter, same]) {
        const file = new Blob([input]), found = classify(spec, input.length, await hashFile(file));
        assert.equal(found.kind, 'old');
        const out = await convertFile(file, spec, found.recipe);
        assert(Buffer.from(await out.blob.arrayBuffer()).equals(clean));
    }
    /* Taken out of a package: the PS5's mark in front, nothing else. The corrections start with the mark, so the result is the same. */
    const marked = Buffer.from(clean), before = Buffer.from(clean);
    Buffer.from('4f153d1d', 'hex').copy(before);
    const fixes = places.map(([at, n]) => [at, before.subarray(at, at + n).toString('hex')]);
    for (const [at, n] of places) marked.fill(0xee, at, at + n);
    Buffer.from('4f153d1d', 'hex').copy(marked);
    const packed = { path: 'eboot.bin', size: before.length, sha256: sha(before), required: true, inputs: [{ size: marked.length, sha256: sha(marked), shift: 0, records: fixes }] };
    for (const [bytes, kind] of [[marked, 'old'], [before, 'clean']]) {
        const file = Buffer.from(bytes), sent = [];
        Buffer.from('5414f5ee', 'hex').copy(file);
        await handle({ type: 'scan', files: [Object.assign(new Blob([file]), { name: 'eboot.bin' })], manifest: { files: [packed] } }, m => sent.push(m));
        const row = sent.find(m => m.type === 'row').row;
        assert.equal(row.kind, kind);
        assert.equal(row.sha256, sha(file));
        if (kind !== 'old') continue;
        await handle({ type: 'convert' }, m => sent.push(m));
        const zip = Buffer.from(await sent.find(m => m.type === 'complete').blob.arrayBuffer());
        assert(zip.subarray(30 + 'eboot.bin'.length, 30 + 'eboot.bin'.length + before.length).equals(before));
    }
    /* Another copy: as long as the clean file, with the PS5's mark and places of its own. Its corrections are used then, not those of the first one. */
    const second = Buffer.from(before), own = [[0, 4], [4 * 1024 * 1024 - 9, 15], [before.length - 16, 15]];
    for (const [at, n] of own) second.fill(0xdd, at, at + n);
    Buffer.from('5414f5ee', 'hex').copy(second);
    const both = { ...packed, inputs: [...packed.inputs, { size: second.length, sha256: sha(second), shift: 0, records: own.map(([at, n]) => [at, before.subarray(at, at + n).toString('hex')]) }] };
    for (const [mark, spoil] of [['5414f5ee', 0], ['4f153d1d', 0], ['5414f5ee', 1]]) {
        const file = Buffer.from(second), sent = [];
        Buffer.from(mark, 'hex').copy(file);
        file[1000] ^= spoil;
        await handle({ type: 'scan', files: [Object.assign(new Blob([file]), { name: 'eboot.bin' })], manifest: { files: [both] } }, m => sent.push(m));
        assert.equal(sent.find(m => m.type === 'row').row.kind, spoil ? 'unsupported' : 'old');
        assert.equal(sent.find(m => m.type === 'scanned').ready, !spoil);
        if (spoil) { await assert.rejects(handle({ type: 'convert' }, m => sent.push(m))); continue; }
        await handle({ type: 'convert' }, m => sent.push(m));
        const zip = Buffer.from(await sent.find(m => m.type === 'complete').blob.arrayBuffer());
        assert(zip.subarray(30 + 'eboot.bin'.length, 30 + 'eboot.bin'.length + before.length).equals(before));
    }
    /* A file that is known beside one that is not: nothing is made, not even the first one. */
    {
        const name = (bytes, path) => Object.assign(new Blob([bytes]), { name: path }), sent = [], other = { path: 'logiWheel.prx', size: 5, sha256: sha('clean'), required: true, inputs: [] };
        await handle({ type: 'scan', files: [name(second, 'eboot.bin'), name('other', 'logiWheel.prx')], manifest: { files: [both, other] } }, m => sent.push(m));
        assert.deepEqual(sent.filter(m => m.type === 'row').map(m => m.row.kind), ['old', 'unsupported']);
        assert.equal(sent.find(m => m.type === 'scanned').ready, false);
        await assert.rejects(handle({ type: 'convert' }, m => sent.push(m)));
    }
    /* One more changed byte: not known, and never converted into something else. */
    same[1000] ^= 1;
    assert.equal(classify(spec, same.length, sha(same)).kind, 'unsupported');
    await assert.rejects(convertFile(new Blob([same]), spec, { shift: 0, records }), /verification failed/);

    /* The copy of issue 7: every file of it, each with corrections of its own. */
    const issue7 = { 'eboot.bin': 'e7b9baae', 'libSieRdNNabla.prx': '57eee026', 'logiWheel.prx': '2bb24e17', 'sce_module/libSceNpCppWebApi.prx': 'b05d59de', 'sce_module/libScePfs.prx': '12f96b79', 'sce_module/libc.prx': 'dd16c0ed' };
    for (const [path, start] of Object.entries(issue7)) {
        const file = manifest.files.find(f => f.path === path), input = file.inputs.find(i => i.sha256.startsWith(start));
        assert(input && input.size === file.size && input.shift === 0 && input.records, path);
    }
    for (const file of manifest.files) for (const input of file.inputs ?? []) {
        const found = classify(file, input.size, input.sha256), recipe = found.recipe;
        if (input.packer) {
            assert.deepEqual(found, { kind: 'clean', label: 'From the package builder, nothing to do' });
            assert(!input.records && file.path === 'sce_sys/about/right.sprx' && input.size === 12752, file.path);
            continue;
        }
        assert(recipe.records.length && Number.isInteger(recipe.shift), file.path);
        assert(recipe.records[0][0] === 0 && recipe.records[0][1].startsWith('4f153d1d'), file.path);
        assert(recipe.records.every(([at, hex]) => at + hex.length / 2 <= file.size), file.path);
        /* Corrections, never a copy of the game's file. */
        assert(recipe.records.reduce((n, [, hex]) => n + hex.length / 2, 0) < file.size / 10, file.path);
    }
    console.log('cleaner: ok');
}
main().catch(error => { console.error(error); process.exit(1) });
