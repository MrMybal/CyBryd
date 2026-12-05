import { readFile, mkdir, copyFile, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { spawnSync } from 'node:child_process';

const root = dirname(fileURLToPath(import.meta.url));
const mode = process.argv[2] || 'build';
if (!['build', 'check'].includes(mode)) throw new Error('Expected build or check');
const pkg = JSON.parse(await readFile(join(root, 'node_modules/cydoc/package.json'), 'utf8'));
if (pkg.version !== '0.2.0') throw new Error('CyBryd documentation requires CyDoc 0.2.0');
await mkdir(join(root, 'assets'), { recursive: true });
const result = spawnSync(process.execPath, [join(root, 'node_modules/cydoc/tools/cli.mjs'), mode, join(root, 'cydoc.config.json')], { cwd: root, stdio: 'inherit' });
if (result.error) throw result.error;
if (result.status !== 0) process.exit(result.status ?? 1);
const output = join(root, '../Documentation/DocData');
await mkdir(join(output, 'licenses'), { recursive: true });
for (const [name, license] of [['cydoc', 'LICENSE'], ['marked', 'LICENSE.md'], ['prismjs', 'LICENSE'], ['esbuild', 'LICENSE.md']]) {
  await copyFile(join(root, 'node_modules', name, license), join(output, 'licenses', `${name}.txt`));
}
await copyFile(join(root, '../LICENSE'), join(output, 'licenses/CyBryd.txt'));
await writeFile(join(output, 'generator.json'), JSON.stringify({
  name: 'CyDoc', version: pkg.version, source: 'https://github.com/MrMybal/CyDoc',
  ref: 'v0.2.0', commit: 'dd4e7dd2e0372871ae4540d6fb4d4508b0be5924'
}, null, 2) + '\n');
