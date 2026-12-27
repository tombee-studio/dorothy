'use strict';
// シーケンスを SVG にする。

const THEMES = {
    dark: { back: '#1e2428', text: '#e6e9dd', dim: '#a3babb', line: '#5b6a70', box: '#2b363c', accent: '#f99c5b', wait: '#8fc7e8' },
    light: { back: '#ffffff', text: '#1f2a30', dim: '#5a6b72', line: '#a9b5ba', box: '#eef2f3', accent: '#b4530f', wait: '#1c6a99' },
};
const FONT = "-apple-system, 'Hiragino Sans', 'Yu Gothic UI', 'Segoe UI', sans-serif";
const ROW = 34, HEAD = 40, INSET = 8;

const escape = s => s.replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c])
    .replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f]/g, '');
const units = c => c.codePointAt(0) < 0x2000 ? 0.6 : 1;
const widthOf = (s, size) => [...s].reduce((sum, c) => sum + units(c) * size, 0);
function shorten(s, max) {
    let out = '', width = 0;
    for (const c of s) {
        width += units(c);
        if (width > max) return out + '…';
        out += c;
    }
    return out;
}

function renderSvg(sequence, themeName) {
    const t = THEMES[themeName] || THEMES.dark;
    const column = new Map(sequence.actors.map((a, i) => [a.id, i]));
    const heads = sequence.actors.map(a => ({
        label: shorten(a.label, 20), sub: shorten(a.sub, 24),
        half: Math.max(widthOf(a.label, 14.5), widthOf(a.sub, 10), 60) / 2 + 10,
    }));
    const rows = sequence.rows.map(r => ({ ...r, label: shorten(r.label || '', r.type === 'message' ? 26 : 50), a: column.get(r.from), b: column.get(r.to) }));
    let nest = 0, deepest = 0;
    for (const r of rows) {
        if (r.type === 'open') deepest = Math.max(deepest, ++nest);
        if (r.type === 'close') nest--;
    }

    // 文字が収まるように、左から順に列の位置を決める
    const x = [];
    const margin = 12 + deepest * INSET;
    heads.forEach((head, i) => {
        x[i] = i ? x[i - 1] + heads[i - 1].half + head.half + 16 : margin + head.half;
        for (const r of rows) {
            if (r.type !== 'message') continue;
            const need = widthOf(r.label, 12);
            if (r.a === r.b && r.a === i - 1) x[i] = Math.max(x[i], x[i - 1] + need + 44);
            if (r.a !== r.b && Math.max(r.a, r.b) === i) x[i] = Math.max(x[i], x[Math.min(r.a, r.b)] + need + 28);
        }
    });
    const last = heads.length - 1;
    const note = sequence.note ? '同じできごとで動くほかの流れ: ' + sequence.note : '';
    let width = Math.max(x[last] + heads[last].half + margin, widthOf(sequence.title, 14) + 24, widthOf(note, 11) + 24);
    for (const r of rows) {
        if (r.type === 'message' && r.a === r.b && r.a === last) width = Math.max(width, x[last] + widthOf(r.label, 12) + 40 + margin);
        if (r.type === 'open' || r.type === 'else') width = Math.max(width, widthOf(r.label, 11) + 70 + margin * 2);
    }
    width = Math.ceil(width);

    const text = (px, py, s, size, fill, extra = '') => `<text x="${px}" y="${py}" font-size="${size}" fill="${fill}" ${extra}>${escape(s)}</text>`;
    const line = (x1, y1, x2, y2, stroke, extra = '') => `<line x1="${x1}" y1="${y1}" x2="${x2}" y2="${y2}" stroke="${stroke}" ${extra}/>`;
    // 線と重なっても読めるように、文字を背景の色で縁取る
    const halo = `paint-order="stroke" stroke="${t.back}" stroke-width="4" stroke-linejoin="round"`;
    const top = 34;
    const frames = [], body = [], open = [];
    let y = top + HEAD + 12;
    for (const r of rows) {
        if (r.type === 'open') {
            open.push({ y, level: open.length, kind: r.kind });
            const left = 6 + (open.length - 1) * INSET;
            const tag = widthOf(r.kind, 11) + 12;
            body.push(`<rect x="${left}" y="${y}" width="${tag}" height="17" fill="${t.line}"/>`, text(left + 6, y + 12.5, r.kind, 11, t.back, 'font-weight="600"'),
                text(left + tag + 6, y + 12.5, '[' + r.label + ']', 11, t.dim, halo));
            y += 22;
        } else if (r.type === 'else') {
            const left = 6 + (open.length - 1) * INSET;
            y += 4;
            body.push(line(left, y, width - left, y, t.line, 'stroke-dasharray="5 4"'), text(left + 6, y + 13, '[' + r.label + ']', 11, t.dim, halo));
            y += 20;
        } else if (r.type === 'close') {
            const f = open.pop();
            const left = 6 + f.level * INSET;
            y += 6;
            frames.push(`<rect x="${left}" y="${f.y}" width="${width - left * 2}" height="${y - f.y}" fill="none" stroke="${t.line}"/>`);
            y += 8;
        } else {
            const color = r.style === 'wait' ? t.wait : r.style === 'async' ? t.accent : r.style === 'return' ? t.line : t.text;
            const dash = r.style === 'wait' || r.style === 'return' ? 'stroke-dasharray="4 3"' : '';
            const from = x[r.a], to = x[r.b];
            const at = y + (r.style === 'return' ? 10 : 22);
            // 続きを待たない矢印は、先を開いた形にする
            const tip = (px, dir, ty) => r.style === 'call' || r.style === 'set'
                ? `<path d="M${px} ${ty} l${-dir * 8} -4 v8 z" fill="${color}"/>`
                : `<path d="M${px - dir * 7} ${ty - 4} L${px} ${ty} l${-dir * 7} 4" fill="none" stroke="${color}"/>`;
            if (r.a === r.b) {
                body.push(`<path d="M${from} ${at - 10} h22 v12 h-22" fill="none" stroke="${color}" ${dash}/>`, tip(from, -1, at + 2),
                    text(from + 28, at, r.label, 12, color, halo));
            } else {
                const dir = Math.sign(to - from);
                body.push(line(from, at, to, at, color, dash), tip(to, dir, at),
                    text((from + to) / 2, at - 6, r.label, 12, color, 'text-anchor="middle" ' + halo));
            }
            y += r.style === 'return' ? 18 : ROW;
        }
    }
    const bottom = y + 6;
    const height = bottom + (note ? 26 : 8);
    const lifelines = x.map(px => line(px, top + HEAD, px, bottom, t.line, 'stroke-dasharray="2 4"'));
    const boxes = heads.map((h, i) => `<rect x="${x[i] - h.half}" y="${top}" width="${h.half * 2}" height="${HEAD}" rx="4" fill="${t.box}" stroke="${t.line}"/>`
        + text(x[i], top + 17, h.label, 13, t.text, 'text-anchor="middle" font-weight="600"') + text(x[i], top + 32, h.sub, 10, t.dim, 'text-anchor="middle"'));
    return `<svg xmlns="http://www.w3.org/2000/svg" width="${width}" height="${height}" viewBox="0 0 ${width} ${height}" font-family="${FONT}">`
        + `<rect width="100%" height="100%" fill="${t.back}"/>` + text(12, 22, sequence.title, 14, t.accent, 'font-weight="600"')
        + lifelines.join('') + frames.join('') + boxes.join('') + body.join('')
        + (note ? text(12, height - 10, note, 11, t.dim) : '') + '</svg>';
}

module.exports = { renderSvg };
