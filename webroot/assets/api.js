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
function execute(command) {
  return new Promise((resolve, reject) => {
    const callback = '__memoryksu_' + (++sequence);
    const timer = setTimeout(() => {
      delete globalThis[callback];
      reject(new Error('Root command timed out. Refresh actual state before retrying a change.'));
    }, 10000);
    globalThis[callback] = (code, stdout, stderr) => {
      clearTimeout(timer);
      delete globalThis[callback];
      resolve({code, stdout: String(stdout ?? ''), stderr: String(stderr ?? '')});
    };
    try { ksu.exec(command, '{}', callback); }
    catch (error) { clearTimeout(timer); delete globalThis[callback]; reject(error); }
  });
}
function root(command) {
  const next = queue.then(() => execute(command));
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
