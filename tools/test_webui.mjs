import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {spawnSync} from 'node:child_process';
const source = await readFile(new URL('../webroot/assets/api.js', import.meta.url), 'utf8');
let generation = 0;
async function fresh(bridge) {
  globalThis.ksu = bridge;
  return import('data:text/javascript;base64,' + Buffer.from(source + '\n//' + (++generation)).toString('base64'));
}
function bridge(handle) {
  return {moduleInfo: () => JSON.stringify({id: 'memoryksu', moduleDir: '/data/adb/modules/memoryksu'}),
    exec(command, options, callback) {
      assert.equal(options, '{}'); assert.match(callback, /^__memoryksu_\d+$/);
      try { globalThis[callback](0, JSON.stringify({ok: true, data: handle(command)}), ''); }
      catch (error) { globalThis[callback](1, JSON.stringify({ok: false, error: error.message}), ''); }
    }};
}
// Payload protocol words contain only ASCII identifiers, counts and hex, all single-quoted.
function words(command) { return [...command.matchAll(/'([^']*)'/g)].map(match => match[1]); }

test('no bridge or mismatched module identity fails closed', async () => {
  let api = await fresh(undefined);
  assert.throws(() => api.moduleDirectory(), /No root bridge/);
  api = await fresh({exec() {}, moduleInfo: () => JSON.stringify({id: 'other', moduleDir: '/data/adb/modules/other'})});
  assert.throws(() => api.moduleDirectory(), /unexpected module/);
});
test('shell arguments round-trip without command substitution or quote injection', async () => {
  const api = await fresh(undefined);
  const input = ["quote'and\"double", '$(printf INJECTED)', '; printf INJECTED; #', 'line\nnext', '', 'space here'];
  const result = spawnSync('bash', ['-c', 'set -- ' + input.map(api.shellQuote).join(' ') + '; printf "%s\\0" "$@"'], {encoding: 'utf8'});
  assert.equal(result.status, 0, result.stderr);
  assert.deepEqual(result.stdout.split('\0').slice(0, -1), input);
  assert.throws(() => api.shellQuote('a\0b'), /Invalid/);
});
test('daemon refusal is surfaced and callback functions are removed', async () => {
  const api = await fresh(bridge(() => { throw new Error('permission denied'); }));
  await assert.rejects(api.command(['run', 'demo']), /permission denied/);
  assert.equal(Object.keys(globalThis).filter(key => key.startsWith('__memoryksu_')).length, 0);
});
test('companion installation is explicit, streams only the fixed APK, and opens only user 0', async () => {
  const requests = [];
  const api = await fresh({
    moduleInfo: () => JSON.stringify({id: 'memoryksu', moduleDir: '/data/adb/modules/memoryksu'}),
    exec(command, options, callback) {
      requests.push(command);
      const stdout = command === 'am get-current-user' ? '0\n'
        : command.startsWith('cat ') ? 'Success\n'
        : command.startsWith("'pm'") ? 'package:/data/app/example/base.apk\n'
        : 'Starting: Intent\n';
      globalThis[callback](0, stdout, '');
    }
  });
  assert.deepEqual(requests, []);
  assert.equal(await api.companionInstalled(), true);
  await api.installCompanion();
  await api.openCompanion();
  assert.ok(requests.includes('cat \'/data/adb/modules/memoryksu/companion/companion.apk\' | pm install -r --user 0 -S "$(wc -c < \'/data/adb/modules/memoryksu/companion/companion.apk\')"'));
  assert.ok(requests.includes("'am' 'start' '--user' '0' '-n' 'com.memoryksu.companion/.MainActivity'"));
});
test('companion refuses secondary users and surfaces package installation failure', async () => {
  let user = '11', installs = 0;
  const api = await fresh({
    moduleInfo: () => JSON.stringify({id: 'memoryksu', moduleDir: '/data/adb/modules/memoryksu'}),
    exec(command, options, callback) {
      if (command === 'am get-current-user') globalThis[callback](0, user, '');
      else { ++installs; globalThis[callback](1, 'Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE]', ''); }
    }
  });
  await assert.rejects(api.installCompanion(), /primary Android user/);
  await assert.rejects(api.openCompanion(), /primary Android user/);
  assert.equal(installs, 0);
  user = '0';
  await assert.rejects(api.installCompanion(), /UPDATE_INCOMPATIBLE/);
  assert.equal(installs, 1);
});
test('UTF-8 import preserves text, normalizes CRLF and uses bounded ordered chunks', async () => {
  const manifest = 'name = unicode\r\ncapability = logs\r\n';
  const script = '-- ' + 'x'.repeat(20000) + '\r\nlog.i("demo", "UTF-8: λ")\r\n';
  const chunks = [];
  let done = 0;
  let declared;
  const api = await fresh(bridge(command => {
    const argv = words(command); assert.equal(argv[1], 'script');
    if (argv[2] === 'import-begin') { declared = Number(argv[3]); return {token: 'test-token'}; }
    if (argv[2] === 'import-chunk') {
      assert.equal(argv[3], 'test-token'); assert.equal(Number(argv[4]), done); assert.ok(argv[5].length <= 32768);
      const bytes = Buffer.from(argv[5], 'hex'); chunks.push(bytes); done += bytes.length; return {received: done};
    }
    assert.equal(argv[2], 'import-finish'); return {name: 'unicode'};
  }));
  assert.deepEqual(await api.importScript(manifest, script), {name: 'unicode'});
  assert.ok(chunks.length > 1); assert.equal(done, declared);
  const bundle = Buffer.concat(chunks);
  const header = bundle.indexOf(10);
  const length = Number(bundle.subarray(0, header));
  assert.equal(bundle.subarray(header + 1, header + 1 + length).toString(), manifest.replaceAll('\r\n', '\n'));
  assert.equal(bundle.subarray(header + 1 + length).toString(), script.replaceAll('\r\n', '\n'));
});
test('failed upload cancels its token; oversize input never begins', async () => {
  const requests = [];
  const api = await fresh(bridge(command => {
    const argv = words(command); requests.push(argv[2]);
    if (argv[2] === 'import-begin') return {token: 'test-token'};
    if (argv[2] === 'import-chunk') throw new Error('chunk refused');
    assert.equal(argv[2], 'import-cancel'); return null;
  }));
  await assert.rejects(api.importScript('name = demo\n', 'return'), /chunk refused/);
  assert.deepEqual(requests, ['import-begin', 'import-chunk', 'import-cancel']);
  requests.length = 0;
  await assert.rejects(api.importScript('name = demo\n', 'x'.repeat(1048577)), /at most 1 MiB/);
  assert.deepEqual(requests, []);
});
