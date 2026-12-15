// KernelSU v3.3.2: WebViewInterface.kt exec(cmd, optionsJSON, callbackName).
// https://github.com/tiann/KernelSU/blob/v3.3.2/js/index.js
let sequence = 0;
let queue = Promise.resolve();
let directory;

export function shellQuote(value) {
  if (typeof value !== 'string' || value.includes('\0')) throw new Error('Invalid command argument');
  return "'" + value.replaceAll("'", "'\"'\"'") + "'";
}
export function moduleDirectory() {
  if (directory) return directory;
  if (!globalThis.ksu || typeof ksu.exec !== 'function' || typeof ksu.moduleInfo !== 'function') {
    throw new Error('Open MemoryKSU from the KernelSU manager. No root bridge is available here.');
  }
  const info = JSON.parse(ksu.moduleInfo());
  if (info.id !== 'memoryksu' || info.moduleDir !== '/data/adb/modules/memoryksu') {
    throw new Error('KernelSU returned an unexpected module identity or directory.');
  }
  directory = info.moduleDir;
  return directory;
}
function execute(command, timeout = 10000) {
  return new Promise((resolve, reject) => {
    const callback = '__memoryksu_' + (++sequence);
    const timer = setTimeout(() => {
      delete globalThis[callback];
      reject(new Error('Root command timed out. Refresh actual state before retrying a change.'));
    }, timeout);
    globalThis[callback] = (code, stdout, stderr) => {
      clearTimeout(timer);
      delete globalThis[callback];
      resolve({code, stdout: String(stdout ?? ''), stderr: String(stderr ?? '')});
    };
    try { ksu.exec(command, '{}', callback); }
    catch (error) { clearTimeout(timer); delete globalThis[callback]; reject(error); }
  });
}
function root(command, timeout) {
  const next = queue.then(() => execute(command, timeout));
  queue = next.catch(() => {}); // Keep the queue usable; the caller still receives failure.
  return next;
}
export async function command(args) {
  const path = [moduleDirectory(), 'bin', 'memk-sud'].join('/');
  if (!Array.isArray(args) || args.length > 32) throw new Error('Invalid daemon request');
  const result = await root([path, 'script', ...args].map(shellQuote).join(' '));
  let reply;
  try { reply = JSON.parse(result.stdout); }
  catch { throw new Error(result.stderr.trim() || 'Daemon unavailable. Use Home to start it.'); }
  if (result.code !== 0 || !reply.ok) throw new Error(reply.error || result.stderr || 'Daemon rejected request');
  return reply.data;
}
export async function startDaemon() {
  const base = moduleDirectory();
  const result = await root([[base, 'bin', 'memk-sud'].join('/'), 'start', '--module-dir', base].map(shellQuote).join(' '));
  if (result.code !== 0) throw new Error(result.stderr || result.stdout || 'Could not start daemon');
}
const companionPackage = 'com.memoryksu.companion';
export async function companionInstalled() {
  moduleDirectory();
  const result = await root(['pm', 'path', '--user', '0', companionPackage].map(shellQuote).join(' '));
  if (result.code !== 0 && result.stderr.trim()) throw new Error(result.stderr.trim());
  return result.stdout.trim().startsWith('package:');
}
async function primaryUser() {
  const result = await root('am get-current-user');
  if (result.code !== 0 || result.stdout.trim() !== '0') throw new Error('The companion supports the primary Android user only. Switch to user 0 first.');
}
export async function installCompanion() {
  const apk = shellQuote([moduleDirectory(), 'companion', 'companion.apk'].join('/'));
  await primaryUser();
  // Stream to Package Manager: system_server cannot read the root-only module directory.
  // No positional path means stdin; some OEM option parsers reject an explicit "-".
  const result = await root('cat ' + apk + ' | pm install -r --user 0 -S "$(wc -c < ' + apk + ')"', 60000);
  if (result.code !== 0 || result.stdout.trim() !== 'Success') {
    throw new Error(result.stderr.trim() || result.stdout.trim() || 'Companion installation failed. Updates require the original signing key.');
  }
}
export async function openCompanion() {
  moduleDirectory();
  await primaryUser();
  const result = await root(['am', 'start', '--user', '0', '-n', [companionPackage, '.MainActivity'].join('/')].map(shellQuote).join(' '));
  if (result.code !== 0 || /\bError\b|\bException\b/.test(result.stdout + result.stderr)) {
    throw new Error(result.stderr.trim() || result.stdout.trim() || 'Could not open companion');
  }
}
export async function reportedBootState() {
  moduleDirectory();
  const result = await root('getprop ro.boot.verifiedbootstate'); // Read only; never change boot properties.
  if (result.code !== 0) throw new Error('Unable to read reported boot state');
  return result.stdout.trim();
}
export async function importScript(manifest, source, progress = () => {}) {
  const encoder = new TextEncoder();
  const manifestBytes = encoder.encode(manifest.replace(/\r\n?/g, '\n'));
  const sourceBytes = encoder.encode(source.replace(/\r\n?/g, '\n'));
  if (manifestBytes.length === 0 || manifestBytes.length > 65536 || sourceBytes.length > 1048576) {
    throw new Error('Manifest must be 1..64 KiB; script source at most 1 MiB.');
  }
  const header = encoder.encode(String(manifestBytes.length) + '\n');
  const bundle = new Uint8Array(header.length + manifestBytes.length + sourceBytes.length);
  bundle.set(header); bundle.set(manifestBytes, header.length); bundle.set(sourceBytes, header.length + manifestBytes.length);
  const {token} = await command(['import-begin', String(bundle.length)]);
  try {
    for (let offset = 0; offset < bundle.length; offset += 16384) {
      const part = bundle.subarray(offset, Math.min(offset + 16384, bundle.length));
      const hex = Array.from(part, b => b.toString(16).padStart(2, '0')).join('');
      await command(['import-chunk', token, String(offset), hex]);
      progress(Math.min(offset + part.length, bundle.length), bundle.length);
    }
    return await command(['import-finish', token]);
  } catch (error) {
    try { await command(['import-cancel', token]); } catch { /* Original failure is more useful. */ }
    throw error;
  }
}
