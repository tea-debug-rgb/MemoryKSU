import {command, el, button, notify, showError, refreshScripts, getScripts} from '../assets/ui.js';
import {importScript, moduleDirectory} from '../assets/api.js';

import {capabilities} from '../assets/reviews.js';
let dialogSequence = 0;
function dialog(title, ...content) {
  const id = 'dialog-title-' + (++dialogSequence);
  const heading = el('h2', {id}, title);
  const node = el('dialog', {'aria-labelledby': id, className: 'modal'}, heading, ...content);
  document.body.append(node);
  node.addEventListener('close', () => node.remove(), {once: true});
  node.showModal();
  return node;
}
function choice(label, checked, disabled = false) {
  const input = el('input', {type: 'checkbox', checked, disabled});
  return {input, node: el('label', {className: 'check'}, input, el('span', {}, label))};
}
export async function permissions(name) {
  const script = await command(['show', name]);
  const packageInputs = [];
  const packageFields = el('fieldset', {className: 'permission-group'}, el('legend', {}, 'Package permissions'));
  if (!script.targets.length) packageFields.append(el('p', {className: 'muted'}, 'No memory targets requested.'));
  for (const target of script.targets) {
    const read = choice('Read RAM', (target.granted & 1) !== 0, (target.requested & 1) === 0);
    const write = choice('Write RAM', (target.granted & 2) !== 0, (target.requested & 2) === 0);
    packageInputs.push({name: target.package, read: read.input, write: write.input});
    packageFields.append(el('div', {className: 'permission-target'}, el('strong', {className: 'mono'}, target.package),
      el('div', {className: 'row'}, read.node, write.node)));
  }
  const capInputs = [];
  const capFields = el('fieldset', {className: 'permission-group'}, el('legend', {}, 'Capabilities'));
  for (const [bit, label, description] of capabilities) {
    if (!(script.capabilitiesRequested & bit)) continue;
    const item = choice(description, (script.capabilitiesGranted & bit) !== 0);
    item.input.setAttribute('aria-label', label);
    capInputs.push({bit, input: item.input}); capFields.append(item.node);
  }
  if (!capInputs.length) capFields.append(el('p', {className: 'muted'}, 'No extra capabilities requested.'));
  let modal;
  const save = button('Save permissions', async () => {
    let mask = 0;
    for (const item of capInputs) if (item.input.checked) mask |= item.bit;
    const packages = packageInputs.map(item => item.name + '=' + ((item.read.checked ? 1 : 0) | (item.write.checked ? 2 : 0)));
    await command(['approve', name, script.revision, String(mask), ...packages]);
    modal.close();
    await refreshScripts();
    notify('Permissions saved for ' + name + '. Unchecked requests remain denied.');
  }, 'primary');
  modal = dialog('Permissions · ' + name,
    el('p', {className: 'muted'}, script.description || 'Review each requested permission. Nothing is granted automatically.'),
    el('p', {className: 'small warning'}, 'Writes change a running app’s RAM. Approve only scripts and targets you trust.'),
    el('p', {}, 'Runtime budget: ' + script.runtimeSeconds + ' seconds. Only an explicitly granted time-unlimited capability removes this cap.'),
    packageFields, capFields, el('p', {className: 'muted small'}, 'Saving does not enable or start the script. Updated code requires fresh approval.'),
    el('div', {className: 'row dialog-actions'}, button('Cancel', () => modal.close()), save));
}
function confirmRemoval(script) {
  let modal;
  modal = dialog('Remove ' + script.name + '?', el('p', {}, 'This stops the script and deletes its installed code, approvals and sandbox files.'),
    el('div', {className: 'row dialog-actions'}, button('Cancel', () => modal.close()), button('Remove script', async () => {
      await command(['remove', script.name]); modal.close(); await refreshScripts(); notify('Removed ' + script.name);
    }, 'danger')));
}
function installDialog() {
  const manifestFile = el('input', {id: 'manifest-file', type: 'file', accept: '.conf,text/plain'});
  const sourceFile = el('input', {id: 'source-file', type: 'file', accept: '.lua,text/plain'});
  const manifest = el('textarea', {id: 'manifest-text', rows: 7, spellcheck: false, placeholder: 'name = my-script\ncapability = logs'});
  const source = el('textarea', {id: 'source-text', rows: 8, spellcheck: false, placeholder: 'log.i("demo", "Hello")'});
  const progress = el('p', {className: 'muted small', role: 'status'});
  for (const [input, text, limit] of [[manifestFile, manifest, 65536], [sourceFile, source, 1048576]]) {
    let generation = 0;
    input.addEventListener('change', async () => {
      const current = ++generation;
      try {
        const file = input.files[0];
        text.value = '';
        if (!file) return;
        if (file.size > limit) throw new Error('Selected file exceeds ' + (limit / 1024) + ' KiB.');
        const contents = new TextDecoder('utf-8', {fatal: true}).decode(await file.arrayBuffer());
        if (current === generation && !text.disabled) text.value = contents;
      } catch (error) { showError(error, input); }
    });
  }
  let modal;
  const cancel = button('Cancel', () => modal.close());
  const install = button('Install disabled', async () => {
    if (!manifest.value.trim() || !source.value.trim()) throw new Error('Choose or paste both a manifest and Lua source.');
    cancel.disabled = manifest.disabled = source.disabled = manifestFile.disabled = sourceFile.disabled = true;
    try {
      const record = await importScript(manifest.value, source.value, (done, total) => { progress.textContent = 'Uploading ' + done + ' / ' + total + ' bytes'; });
      modal.close(); await refreshScripts();
      notify('Installed ' + record.name + ' disabled, with no approvals. Review its permissions before enabling.');
    } finally { cancel.disabled = manifest.disabled = source.disabled = manifestFile.disabled = sourceFile.disabled = false; }
  }, 'primary');
  modal = dialog('Install script', el('p', {className: 'muted'}, 'Choose manifest.conf and script.lua, or paste UTF-8 text. Line endings are normalized to LF.'),
    el('label', {htmlFor: 'manifest-file'}, 'Manifest file'), manifestFile,
    el('label', {htmlFor: 'source-file'}, 'Lua file'), sourceFile,
    el('details', {open: true}, el('summary', {}, 'Review or paste source'), el('label', {htmlFor: 'manifest-text'}, 'Manifest text'), manifest,
      el('label', {htmlFor: 'source-text'}, 'Lua source'), source), progress,
    el('p', {className: 'warning small'}, 'Replacing a script revokes its previous approvals. No imported script runs automatically.'),
    el('div', {className: 'row dialog-actions'}, cancel, install));
  modal.addEventListener('cancel', event => { if (install.disabled) event.preventDefault(); });
}
export function mount(container) {
  const list = el('div', {className: 'stack script-list'});
  const sample = el('select', {id: 'sample-select', 'aria-label': 'Bundled sample'},
    el('option', {value: '01-hello'}, 'Hello · logs only'), el('option', {value: '02-regions'}, 'Regions · read-only'),
    el('option', {value: '03-watch-value'}, 'Watch value · read-only'),
    el('option', {value: '04-overlay'}, 'Overlay · messages + live console'),
    el('option', {value: '05-sandbox-io'}, 'Sandbox files · binary round-trip'));
  container.append(el('div', {className: 'section-title'}, el('div', {}, el('h2', {}, 'Scripts'), el('p', {className: 'muted'}, 'Install, review, then enable.')),
      button('Install from files', installDialog, 'primary')),
    el('article', {className: 'card'}, el('h3', {}, 'Reference scripts'), el('p', {className: 'muted small'}, 'Bundled sources are installed disabled. Select a sample to explore the API.'),
      el('div', {className: 'row'}, sample, button('Install sample', async () => {
        await command(['install', [moduleDirectory(), 'samples', sample.value].join('/')]);
        await refreshScripts(); notify('Sample installed disabled. Review permissions before enabling.');
      }))), list);
  let signature;
  function render(scripts) {
    const next = JSON.stringify(scripts);
    if (signature === next) return;
    signature = next;
    if (!scripts.length) { list.replaceChildren(el('div', {className: 'card empty'}, 'No installed scripts. Add files or a bundled sample.')); return; }
    list.replaceChildren(...scripts.map(script => {
      const enabled = button(script.enabled ? 'Enabled' : 'Disabled', async () => {
        await command([script.enabled ? 'disable' : 'enable', script.name]); await refreshScripts();
      }, script.enabled ? 'switch active' : 'switch');
      enabled.setAttribute('role', 'switch'); enabled.setAttribute('aria-checked', String(script.enabled));
      enabled.setAttribute('aria-label', 'Enable ' + script.name);
      const run = button(script.running ? 'Stop' : 'Run', async () => {
        await command([script.running ? 'stop' : 'run', script.name]); await refreshScripts();
        notify(script.running ? 'Stopped ' + script.name : 'Started ' + script.name + '. Open Console for live output.');
      }, 'primary');
      run.disabled = !script.enabled && !script.running;
      const badges = script.targets.map(target => el('div', {className: 'row target-badges'}, el('span', {className: 'mono small'}, target.package),
        el('span', {className: 'badge ' + ((target.granted & 1) ? 'success' : 'muted')}, (target.granted & 1) ? 'Read approved' : 'Read denied'),
        (target.requested & 2) ? el('span', {className: 'badge ' + ((target.granted & 2) ? 'warning' : 'muted')}, (target.granted & 2) ? 'Write approved' : 'Write denied') : null));
      const caps = capabilities.filter(([bit]) => script.capabilitiesRequested & bit).map(([bit, name]) =>
        el('span', {className: 'badge ' + ((script.capabilitiesGranted & bit) ? 'success' : 'muted')}, name + ((script.capabilitiesGranted & bit) ? ' approved' : ' denied')));
      return el('article', {className: 'card script-card', 'data-script': script.name},
        el('div', {className: 'row spread'}, el('h3', {className: 'mono'}, script.name),
          script.unlimited === true ? el('span', {className: 'badge unlimited'}, '∞ Unlimited · granted') : el('span', {className: 'badge'}, script.runtimeSeconds + 's budget'),
          el('span', {className: script.running ? 'badge success' : 'badge'}, script.running ? 'Running' : 'Idle')),
        el('p', {className: 'muted'}, script.description || 'No description'),
        script.version ? el('p', {className: 'small muted'}, 'Version ' + script.version) : null,
        el('div', {className: 'stack tight'}, ...badges), el('div', {className: 'row badges'}, ...caps),
        script.error ? el('p', {className: 'error mono small'}, script.error) : null,
        el('div', {className: 'row script-actions'}, enabled, run, button('Permissions', () => permissions(script.name)), button('Remove', () => confirmRemoval(script), 'quiet')));
    }));
  }
  return {activate() { render(getScripts()); }, deactivate() {}, changed: render};
}
