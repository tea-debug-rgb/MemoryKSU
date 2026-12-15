// Development-only host server: real WebUI -> real daemon through ADB. Never packaged.
// Local authenticated endpoint; fixed MemoryKSU administration and companion lifecycle only.
import http from 'node:http';
import {readFile} from 'node:fs/promises';
import {execFile} from 'node:child_process';
import {promisify} from 'node:util';
import {randomBytes} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import path from 'node:path';
const execute = promisify(execFile);
const [adb, serial, portText = '8765'] = process.argv.slice(2);
if (!adb || !serial) throw new Error('usage: node tools/webui_test_server.mjs <adb> <serial> [port]');
const port = Number(portText);
const origin = 'http://127.0.0.1:' + port;
const token = randomBytes(24).toString('hex');
const root = fileURLToPath(new URL('../webroot/', import.meta.url));
const daemon = '/data/adb/modules/memoryksu/bin/memk-sud';
function shellQuote(text) { return "'" + text.replaceAll("'", "'\"'\"'") + "'"; }
function parseQuoted(text) {
  const args = [];
  let value = '', quote = '', started = false;
  for (const char of text) {
    if (quote) { if (char === quote) quote = ''; else value += char; }
    else if (char === "'" || char === '"') { quote = char; started = true; }
    else if (char === ' ') { if (started) { args.push(value); value = ''; started = false; } }
    else throw new Error('Only quoted arguments are accepted');
  }
  if (quote) throw new Error('Unclosed quote');
  if (started) args.push(value);
  return args;
}
function permitted(command) {
  if (command === 'getprop ro.boot.verifiedbootstate') return command;
  if (command === 'am get-current-user') return command;
  const apk = "'/data/adb/modules/memoryksu/companion/companion.apk'";
  if (command === 'cat ' + apk + ' | pm install -r --user 0 -S "$(wc -c < ' + apk + ')"') return command;
  const args = parseQuoted(command);
  if (JSON.stringify(args) === JSON.stringify(['pm','path','--user','0','com.memoryksu.companion']) ||
      JSON.stringify(args) === JSON.stringify(['am','start','--user','0','-n','com.memoryksu.companion/.MainActivity'])) return args.map(shellQuote).join(' ');
  if (args[0] !== daemon || args.length > 34 || args.some(word => word.includes('\0'))) throw new Error('Invalid test command');
  if (args[1] === 'script') return args.map(shellQuote).join(' ');
  if (JSON.stringify(args.slice(1)) === JSON.stringify(['start','--module-dir','/data/adb/modules/memoryksu'])) return args.map(shellQuote).join(' ');
  throw new Error('Test transport only permits MemoryKSU administration');
}
http.createServer(async (req, res) => {
  try {
    if (req.headers.host !== '127.0.0.1:' + port) throw new Error('Invalid host');
    const url = new URL(req.url, origin);
    if (url.pathname === '/test-bridge.js' && req.method === 'GET') {
      res.setHeader('content-type', 'text/javascript'); res.setHeader('cache-control', 'no-store');
      res.end(`globalThis.ksu = {
        moduleInfo() { return JSON.stringify({id:'memoryksu',moduleDir:'/data/adb/modules/memoryksu'}); },
        exec(command, options, callback) {
          fetch('/exec', {method:'POST',headers:{'Content-Type':'application/json','X-MemoryKSU-Test':${JSON.stringify(token)}},body:JSON.stringify({command})})
            .then(r=>r.json()).then(r=>globalThis[callback]?.(r.code,r.stdout,r.stderr))
            .catch(error=>globalThis[callback]?.(1,'',error.message));
        }
      };`);
      return;
    }
    if (url.pathname === '/exec' && req.method === 'POST') {
      if (req.headers.origin !== origin || req.headers['x-memoryksu-test'] !== token) throw new Error('Unauthorized test request');
      let body = '';
      for await (const chunk of req) { body += chunk; if (body.length > 65536) throw new Error('Request too large'); }
      const {command} = JSON.parse(body);
      const safeCommand = permitted(command);
      let result;
      try {
        const job = execute(adb, ['-s',serial,'shell','-T','su','-c','sh'], {timeout: 60000,maxBuffer: 3 << 20,encoding:'utf8'});
        job.child.stdin.end(safeCommand + '\n');
        const output = await job;
        result = {code:0,stdout:output.stdout,stderr:output.stderr};
      } catch (error) { result = {code:Number.isInteger(error.code) ? error.code : 1,stdout:error.stdout || '',stderr:error.stderr ?? error.message}; }
      res.setHeader('content-type','application/json'); res.end(JSON.stringify(result)); return;
    }
    if (req.method !== 'GET') throw new Error('Method not allowed');
    const target = path.resolve(root, '.' + decodeURIComponent(url.pathname === '/' ? '/index.html' : url.pathname));
    if (!target.startsWith(root) || !['.html','.js','.css'].includes(path.extname(target))) throw new Error('Invalid asset path');
    const types = {'.html':'text/html','.js':'text/javascript','.css':'text/css'};
    res.setHeader('content-type',types[path.extname(target)]); res.setHeader('cache-control','no-store');
    const data = await readFile(target);
    // Test transport only: the production index.html is never changed or supplied a fallback.
    res.end(path.extname(target) === '.html' ? data.toString('utf8').replace('<script type="module"', '<script src="/test-bridge.js"></script><script type="module"') : data);
  } catch (error) { res.statusCode = 400; res.end(error.message); }
}).listen(port,'127.0.0.1',()=>console.log('WebUI device test server ready: ' + origin));
