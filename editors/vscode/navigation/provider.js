'use strict';
const vscode = require('vscode');
const { createSources } = require('../sources');
const { parse } = require('./parser');
const { buildIndex, findImplementations } = require('./implementation');

function register(context) {
    const sources = createSources('.dorothy');
    let parsed = new Map();   // 変わっていないファイルは読み直さない

    async function provide(document, position, token) {
        const files = await sources.filesOf(document, { siblings: true });
        if (token.isCancellationRequested) return null;
        const folder = vscode.workspace.getWorkspaceFolder(document.uri);
        const previous = parsed;
        parsed = new Map();
        const index = buildIndex(files, folder && folder.uri.path, ({ path, text }) => {
            const old = previous.get(path);
            const entry = old && old.text === text ? old : { text, result: parse(text) };
            parsed.set(path, entry);
            return entry.result;
        });
        const found = findImplementations(index, document.uri.path, document.offsetAt(position));
        if (!found) return null;
        const origin = new vscode.Range(document.positionAt(found.ref.start), document.positionAt(found.ref.end));
        const links = await Promise.all(found.targets.map(async ({ path, decl }) => {
            const uri = document.uri.with({ path });
            let target;
            try { target = await vscode.workspace.openTextDocument(uri); }
            catch { return null; }   // 探しているあいだに消えたファイル
            const range = (start, end) => new vscode.Range(target.positionAt(start), target.positionAt(end));
            return {
                originSelectionRange: origin, targetUri: uri,
                targetRange: range(decl.start, decl.end), targetSelectionRange: range(decl.nameStart, decl.nameEnd),
            };
        }));
        return links.filter(Boolean);
    }

    const specs = { pattern: '**/*.spec.dorothy' };
    const watcher = vscode.workspace.createFileSystemWatcher('**/*.dorothy');
    context.subscriptions.push(
        watcher, watcher.onDidChange(sources.clear), watcher.onDidCreate(sources.clear), watcher.onDidDelete(sources.clear),
        vscode.languages.registerDefinitionProvider(specs, { provideDefinition: provide }),
        vscode.languages.registerImplementationProvider(specs, { provideImplementation: provide }));
}

module.exports = { register };
