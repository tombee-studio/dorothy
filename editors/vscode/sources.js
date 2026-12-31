'use strict';
const vscode = require('vscode');

// 開いているフォルダーから、拡張子が extension のファイルを集める。フォルダーごとに覚えておき、clear で読み直す
function createSources(extension) {
    const cache = new Map();
    const matches = document => document.uri.path.endsWith(extension);

    async function read(uri) {
        try { return [uri.path, Buffer.from(await vscode.workspace.fs.readFile(uri)).toString('utf8')]; }
        catch { return [uri.path, '']; }   // 一覧を取ったあとに消えたファイル
    }
    async function readFolder(folder) {
        const uris = await vscode.workspace.findFiles(new vscode.RelativePattern(folder, `**/*${extension}`),
            new vscode.RelativePattern(folder, '{.claude,build,lib,node_modules}/**'));
        return Promise.all(uris.map(read));
    }
    // フォルダーを開いていないか、その対象から外れているときは、同じ場所にあるファイルを使う
    async function readSiblings(document) {
        const parent = vscode.Uri.joinPath(document.uri, '..');
        try {
            const entries = await vscode.workspace.fs.readDirectory(parent);
            return Promise.all(entries.filter(([name, type]) => (type & vscode.FileType.File) && name.endsWith(extension))
                .map(([name]) => read(vscode.Uri.joinPath(parent, name))));
        } catch { return []; }   // 保存していないファイル
    }
    async function filesOf(document, { siblings = false } = {}) {
        const folder = vscode.workspace.getWorkspaceFolder(document.uri);
        const files = new Map();
        if (folder) {
            const key = folder.uri.toString();
            if (!cache.has(key)) cache.set(key, readFolder(folder));
            for (const [path, text] of await cache.get(key)) files.set(path, text);
        }
        if (siblings && !files.has(document.uri.path)) {
            for (const [path, text] of await readSiblings(document)) files.set(path, text);
        }
        // 保存していない書きかけを優先する
        for (const open of vscode.workspace.textDocuments) {
            if (matches(open) && (open === document || files.has(open.uri.path))) files.set(open.uri.path, open.getText());
        }
        return [...files].map(([path, text]) => ({ path, text })).sort((a, b) => a.path < b.path ? -1 : 1);
    }
    return { filesOf, matches, clear: () => cache.clear() };
}

module.exports = { createSources };
