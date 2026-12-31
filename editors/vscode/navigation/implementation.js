'use strict';
// spec に書いた名前から、その実装を探す。同じ名前の宣言が別のプログラムにもあるので、import のつながりで絞る。
const { posix } = require('path');
const { parse } = require('./parser');

// files: [{ path, text }]。root は、import を import 元のフォルダーから見つけられないときに探す場所
function buildIndex(files, root = null, parseFile = file => parse(file.text)) {
    const index = new Map(files.map(file => [file.path, { path: file.path, ...parseFile(file), importedBy: [] }]));
    for (const file of index.values()) {
        file.importing = file.imports.map(name => [posix.dirname(file.path), root].filter(Boolean)
            .map(base => index.get(posix.resolve(base, name))).find(Boolean)).filter(Boolean);
        for (const target of file.importing) target.importedBy.push(file);
    }
    return index;
}

function reach(from, edges) {
    const seen = new Set(from);
    for (const file of seen) for (const other of file[edges]) seen.add(other);
    return seen;
}

// 探す範囲を、近い順に返す: spec を直接 import するファイル、それらと同じプログラムのファイル
function scopes(index, file) {
    if (!file.importedBy.length) return [[file], [...index.values()]];   // まだどこからも import していない spec
    return [[file, ...file.importedBy], [...reach(reach([file], 'importedBy'), 'importing')]];
}

// 探す宣言の条件を、優先する順に返す。前のものが見つかれば、後のものは使わない
function wanted(ref) {
    const { name, type, trait } = ref;
    const method = d => d.kind === 'method' && d.name === name && d.trait === trait;
    const inTrait = d => d.kind === 'traitMethod' && d.name === name && d.trait === trait;
    switch (ref.kind) {
        case 'func': return [d => d.kind === 'func' && d.name === name && d.hasBody];
        case 'type': return [d => d.kind === 'impl' && d.type === name && !d.trait, d => d.kind === 'class' && d.name === name];
        case 'constructor': return [d => d.kind === 'constructor' && d.type === type, d => d.kind === 'class' && d.name === type];
        case 'property': return [d => d.kind === 'property' && d.name === name && d.type === type];
        case 'method': return [d => method(d) && d.type === type];
        case 'trait': return [d => d.kind === 'trait' && d.name === name];
        case 'traitMethod': return [d => method(d) || (inTrait(d) && d.hasBody), inTrait];
        case 'impl': return [d => d.kind === 'impl' && d.type === type && d.trait === trait];
        case 'implMethod': return [d => method(d) && d.type === type, d => inTrait(d) && d.hasBody];
    }
    return [];
}

// 返り値: { ref, targets: [{ path, decl }] }。offset が spec の名前の上でなければ null
function findImplementations(index, path, offset) {
    const file = index.get(path);
    const ref = file && file.refs.find(r => r.start <= offset && offset <= r.end);
    if (!ref) return null;
    // trait のメソッドは実装する型の数だけ実装があるので、近い範囲で打ち切らない
    const areas = ref.kind === 'traitMethod' ? scopes(index, file).slice(-1) : scopes(index, file);
    for (const matches of wanted(ref)) {
        for (const area of areas) {
            const targets = area.flatMap(f => f.decls.filter(matches).map(decl => ({ path: f.path, decl })));
            if (targets.length) return { ref, targets };
        }
    }
    return { ref, targets: [] };
}

module.exports = { buildIndex, findImplementations };
